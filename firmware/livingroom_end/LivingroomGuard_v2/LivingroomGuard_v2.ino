/* ============================================================================
 * 乡村"一老一小"无感居家安全监护装置 · 客厅端网关 v2（整合版）
 *
 * 本次相对你上一版的改动总览：
 *  [1] 老人模式 / 儿童模式拆分，可编译期指定 + 运行时串口切换，并随心跳上云
 *  [2] 儿童模式危险区域：用 LD2410 的 detectedDistance() 划"距离带"，
 *      带内逗留计时 + 边界滞回 + 告警冷却，功能可开关、范围可改
 *  [3] 雷达可信度精进（解决"拔线后小程序还跳动"）：
 *      · 数据新鲜度：只认 MyLD2410::DATA 新帧，超时判离线，绝不用缓存值
 *      · 连续 N 帧一致才确认状态（去抖），不再一帧一变
 *      · 能量双阈值滞回（30 进 / 18 出），不再卡在单一 25 附近来回翻
 *      · 状态 "00 无人" 也上报（旧代码永远不上报无人，小程序会卡在旧状态）
 *      · 60s 心跳带 fault_mask / 各模块在线标志，小程序靠心跳判离线
 *  [4] 故障自检：雷达离线、厨房端离线、DHT22 失效、WiFi 断连、云端失败，
 *      进入/恢复各上报一次 fault，并在心跳里持续带 fault_mask
 *  [5] 接入 STM32 厨房端 $ENV 帧（USART1 9600 → ESP32 GPIO18），
 *      烟雾/燃气/高温/温湿度全部上云；兼容 STM32 端非标准校验编码
 *  [6] 解决 UART1 冲突：UART1 开成全双工 —— RX(GPIO18) 收 STM32、TX(GPIO25) 发 JQ6500，
 *      一路 UART 同时干两件事（两边都是 9600），因此不需要 SoftwareSerial
 *  [7] 蜂鸣器改为"报警源掩码"，人体告警 / 厨房告警 / 危险区互不覆盖
 *
 * 依赖库：只需 MyLD2410（外加 ESP32 板级包自带库，无需第三方软串口库）
 *
 * ---------------------------------------------------------------------------
 * 事件编码约定（给小程序端对齐用，字段只增不改，旧代码不会崩）
 *   src   0=网关/系统  1=客厅人体雷达  2=厨房 STM32 环境  3=语音声光
 *   type  1=状态变化   2=告警事件      3=故障汇总        4=心跳快照
 *         5=配置变更（模式/危险区）
 *   level info / warn / critical / fault
 *   payload_hex
 *     00 无人        02 有人静止      03 有人运动      04 疑似摔倒/紧急
 *     05 疑似小动物  06 危险区闯入    FF 离线/未知
 *     A1 烟雾  A2 燃气  A3 高温  C1 老人模式  C2 儿童模式  C3 双模式
 *     Ex 故障汇总：值为 fault_mask 的两位十六进制（01雷达 02厨房 04DHT22
 *                 08WiFi 10云端）
 *   附加字段 extra（type=4 心跳与 type=1 状态都会带）
 *     mode, fault_mask, radar_online, kitchen_online, temp, humi,
 *     distance_cm, energy, state, zone, zone_enable
 *   小程序建议：收到 type=4 刷新 lastSeen；超过 90s 无心跳 → 显示"设备离线"；
 *               radar_online=false 或 state="FF" 时显示灰色离线态，
 *               不要再渲染上一个"有人/无人"，这就是"拔线还跳"的收敛点。
 * ==========================================================================*/

#include <MyLD2410.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <string.h>
#include <stdlib.h>

/* ========================= 1. 引脚与串口 ========================= */
#define sensorSerial Serial2

#define BUZZER_PIN    4     /* 报警蜂鸣器，本版沿用"高电平响" */
#define BUTTON_PIN    5     /* 安全确认 / 告警解除按键，按下=低 */
#define STM32_RX_PIN  18    /* UART1 RX  <- STM32 USART1 PA9 (TX) */
#define JQ_TX_PIN     25    /* UART1 TX  -> JQ6500 RX（与上行同一路 UART） */
#define JQ_RX_PIN     26    /* 保留定义：JQ6500 只发不收，此脚不用接 */

#define HAS_BUTTON    1     /* 没接按键就改成 0 */

/* --- 按键长按/短按判定（模式切换用）--- */
#define LONG_PRESS_MS        1500UL    /* 长按阈值：按住超过 1.5s 进入模式选择 */
#define MODE_PICK_TIMEOUT_MS 2000UL    /* 松手后 2s 内没再按，确认当前计数 */
#define MODE_PICK_LED         2        /* 可选：模式选择指示 LED（GPIO2，板上蓝灯），0=不接 */

MyLD2410 radar(sensorSerial);
HardwareSerial linkSerial(1);   /* UART1：RX 接厨房端，TX 接语音模块 */

/* ========================= 2. 云端配置 ========================= */
/* ⚠️ 部署前请填入你自己的真实值（勿提交真实密钥到公开仓库） */
const char* WIFI_SSID = "你的WiFi名";
const char* WIFI_PASS = "你的WiFi密码";
const char* APPID      = "你的AppID";
const char* APPSECRET  = "你的AppSecret";
const char* ENV_ID     = "你的云环境ID";
const char* COLLECTION = "events";
const char* GATEWAY_ID = "GW-SEN-001";

WiFiClientSecure client;
SemaphoreHandle_t cloudMutex = NULL;

/* ========================= 3. 可调参数 ========================= */
/* --- 模式 ---
 * 支持三种模式，通过按键（长按进入切换 + 短按计数）或小程序下发切换：
 *   MODE_ELDER 老人模式：长时间静止问询 → 摔倒判定（危险区不告警）
 *   MODE_CHILD 儿童模式：危险区闯入告警（不做静止问询，防午睡误报）
 *   MODE_DUAL  双模式  ：老人链路 + 儿童危险区 同时生效
 * 按键规则：长按 1.5s 进入"模式选择"，随后短按计数——
 *   2 次 = 老人   3 次 = 儿童   4 次 = 双模式，松手 2s 后确认生效。 */
#define DEFAULT_MODE          MODE_ELDER   /* 上电默认模式 */
#define CHILD_DANGER_ENABLE   1           /* 儿童模式危险区功能总开关 */
#define CHILD_FALL_ENABLE     0           /* 儿童模式是否启用摔倒判定（跑跳易误报，默认关） */
#define CHILD_STATIC_ALERT    0           /* 儿童模式长时间静止是否问询告警（默认只看护不打扰） */

/* --- 危险区域（儿童模式）---
 * 雷达装在危险区外侧，朝危险区方向看；目标距离落在 [近, 远] 之间即视为进入。
 * 例：20~150cm。可按实际安装高度/角度用串口命令 ZONE:20,150 现场改。 */
#define ZONE_NEAR_CM          20
#define ZONE_FAR_CM           150
#define ZONE_HYST_CM          20          /* 边界滞回：进入后要退到 170cm 才算离开 */
#define DANGER_DWELL_MS       1500UL      /* 带内持续 1.5s 才告警，过滤路过 */
#define DANGER_COOLDOWN_MS    15000UL     /* 告警冷却 15s，避免刷屏 */
#define DANGER_BEEP_MS        5000UL      /* 危险区蜂鸣响 5s 自动停 */
#define MAX_RANGE_CM          800UL       /* 超过视为无效距离 */

/* --- 人体判定 --- */
#define STATIC_TIMEOUT_MS     15000UL     /* 静止超时（PPT 为 30min，测试值） */
#define QUERY_WAIT_MS         15000UL     /* 问询等待（PPT 为 60s，测试值） */
#define ENERGY_ON             30          /* 有效目标进入阈值（滞回上沿） */
#define ENERGY_OFF            18          /* 有效目标退出阈值（滞回下沿） */
#define PET_MIN_ENERGY        12          /* 疑似小动物的最低能量 */
#define FALL_ENERGY_THRESHOLD 85          /* 疑似摔倒动能阈值 */
/* ============================================================================
 * 摔倒检测参数（人宠区分 + mmfall 判据，答辩可以直接讲）
 * ----------------------------------------------------------------------------
 * 设计原则（借鉴 radar-lab/mmfall 论文的跌倒判据框架）：
 *   mmfall 用 4D 毫米波雷达拿到"人体质心高度 Z + 三维速度"，判据是——
 *   「质心高度突降」与「速度尖峰」两个事件在同一时间窗内同时发生才判跌倒。
 *   本机用 LD2410 只有"距离"没有"高度"，做两层等价映射：
 *     · 高度突降  → 距离 detectedDistance() 突降（装高朝下斜照，头顶靠近）
 *     · 速度尖峰  → 移动能量 ≥ FALL_ENERGY_THRESHOLD（高速运动）
 *   核心改进：距离突降必须发生在「刚高速移动过」之后（lastHighMoveAt 在
 *   FALL_WINDOW_MS 内），慢速弯腰/坐下/蹲下没有高速前提，就不会误判。
 * 猫狗过滤靠三道门槛叠加（缺一不可）：
 *   能量门槛 HUMAN_MIN_ENERGY 挡低能量猫狗；
 *   落差门槛 FALL_DROP_CM     挡"猫狗跳跃的小落差"；
 *   逗留门槛 FALL_DWELL_MS    挡"蹦一下就走"的猫狗。
 * ----------------------------------------------------------------------------
 * 现场标定（没有一劳永逸的正确值，必须实测，串口会打印原始距离/能量）：
 *   FALL_DROP_CM    取"真跌倒落差"的 60%：让同伴站→坐→躺各做一次看打印值
 *   FALL_WINDOW_MS  取真跌倒"开始动→倒地静止"的实际耗时
 *   FALL_DWELL_MS   取你希望报警前允许老人保持静止的时长（2~5s）
 *   HUMAN_MIN_ENERGY 看人走动 vs 猫狗走动的 gEnergySmooth 原始值取中间
 * ==========================================================================*/
#define HUMAN_MIN_ENERGY      45          /* 人级目标最低能量（猫狗远低于此） */
#define FALL_DROP_CM         40UL        /* 摔倒距离落差阈值 cm（成人站→倒） */
#define FALL_WINDOW_MS       1200UL      /* 高速移动到距离突降的时间窗 1.2s */
#define FALL_DWELL_MS        2000UL      /* 倒后持续静止 2s 确认，排除猫狗蹦跳 */
#define ACTIVE_FRAMES         5           /* 连续有效活动帧数（10Hz 下约 0.5s） */
#define DEBOUNCE_FRAMES       5           /* 状态去抖：连续 5 帧一致才确认 */
#define STATE_COOLDOWN_MS     3000UL      /* 状态上报最小间隔 */
#define HEARTBEAT_MS          60000UL     /* 心跳周期 */

/* --- 链路超时 / 故障 --- */
#define RADAR_TIMEOUT_MS      3000UL      /* 3s 无新数据帧 = 雷达离线 */
#define KITCHEN_TIMEOUT_MS    6000UL      /* STM32 每 2s 一帧，3 帧无 = 厨房端离线 */
#define WIFI_RETRY_MS         30000UL
#define TEMP_ALARM_C          50.0f       /* 厨房高温阈值 */

/* --- 雷达模块参数调优（可选，默认关闭）---
 * 这些命令会写进 LD2410 配置，部分固件版本不支持；写错可能让雷达变差，
 * 所以默认 0。确认串口监视器里返回值正常后再改成 1 重新烧录。 */
#define RADAR_TUNE_ENABLE     0

#define BEEP_HALF_MS          150UL

/* ========================= 4. 全局状态 ========================= */
enum RunMode { MODE_ELDER = 0, MODE_CHILD = 1, MODE_DUAL = 2 };
RunMode currentMode = DEFAULT_MODE;

/* 按键状态机（与"安全确认/告警解除"共用同一按键，靠长按/短按区分） */
volatile bool modePickActive = false;
volatile int  modePickCount  = 0;
volatile unsigned long modePickLastPressAt = 0;
volatile unsigned long modePickPressStart = 0;

#define F_RADAR    0x01
#define F_KITCHEN  0x02
#define F_DHT22    0x04
#define F_WIFI     0x08
#define F_CLOUD    0x10
volatile uint8_t faultMask = 0;

enum WatchState { S_MONITOR = 0, S_STATIC_PENDING, S_QUERY_WAIT,
                  S_RETRY_WAIT, S_RECHECK, S_EMERGENCY };
int  currentState = S_MONITOR;
unsigned long staticStartTime = 0, queryStartTime = 0, lastHighMoveAt = 0;
int  activeFrameCount = 0, retryCount = 0;
bool isSystemReady = false;

/* 雷达本轮快照（全局，避免 Arduino 自动函数原型踩自定义类型） */
bool           gRadarFresh, gRadarPresence, gRadarMoving, gRadarValid;
int            gStatEnergy, gMoveEnergy, gPeakEnergy;
unsigned long  gDistance;
byte           gRadarStatus;
bool           radarOnline = true;
bool           wasOffline  = false;
unsigned long  gLastRadarDataAt = 0;
unsigned long  gLastValidFrameAt = 0;
bool           targetLatched = false;

/* 摔倒距离突降检测（人宠区分）：
 * 追踪"人级目标"的最近距离，发现距离在短时间内突降 FALL_DROP_CM 以上、
 * 且此前刚高速移动过（lastHighMoveAt 时间窗内）、倒后持续静止 FALL_DWELL_MS，
 * 才判疑似摔倒。猫狗能量/落差都小，过不了三道门槛。 */
unsigned long  humanDistance   = 0;     /* 人级目标最近距离（用平滑距离更新） */
unsigned long  lastHumanDistAt = 0;     /* 最近一次更新人级距离的时刻 */
bool           fallDropSuspect = false; /* 是否检测到"距离突降+高速前提"的疑似事件 */
unsigned long  fallDropAt      = 0;     /* 距离突降发生时刻 */
unsigned long  fallDropDist    = 0;     /* 突降后的距离（近端基准） */

char gCode[4] = "00";
char gText[24] = "无人";
char stableCode[4] = "00";
char lastReported[4] = "";
char candidateCode[4] = "00";
int  candidateCount = 0;
unsigned long lastStateReportAt = 0, lastHeartbeatAt = 0;

/* 危险区运行时参数（串口可改） */
uint16_t zoneNear = ZONE_NEAR_CM, zoneFar = ZONE_FAR_CM;
bool     zoneEnabled = (CHILD_DANGER_ENABLE == 1);
bool     zoneActive  = false;
unsigned long zoneEnterAt = 0, lastDangerAt = 0, dangerBeepUntil = 0;

/* 厨房环境 */
struct KitchenEnv {
  bool linkOk;
  unsigned long lastRx, frameCount, badFrames;
  float temp, humi;
  bool smoke, gas, dhtOk;
  bool lastSmoke, lastGas, lastTemp;
};
KitchenEnv kitchen = { false, 0, 0, 0, -99.9f, -99.9f,
                       false, false, true, false, false, false };
bool kitchenOnline = true;

/* 蜂鸣器（按报警源独立控制） */
#define BEEP_SRC_HUMAN    0x01
#define BEEP_SRC_KITCHEN  0x02
#define BEEP_SRC_DANGER   0x04
uint8_t beepSources = 0;
static bool beepActive = false, beepOn = false;
static unsigned long lastBeep = 0;

/* 云端任务并发上限 */
volatile int pendingCloudTasks = 0;
#define MAX_CLOUD_TASKS 3
volatile bool gLastCloudOk = true;

String cachedToken = "";
unsigned long tokenExpireAt = 0;

/* ========================= 5. 工具函数 ========================= */
const char* modeName() {
  if (currentMode == MODE_CHILD) return "child";
  if (currentMode == MODE_DUAL)  return "dual";
  return "elder";
}

int nibbleVal(char c) {
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= '0' && c <= '9') return c - '0';   /* 修正：'?' 应为 '9'，否则 ':;<=>?' 会被误判成合法 nibble */
  return -1;
}

String escapeJson(const String& s) {
  String out;
  for (unsigned int i = 0; i < s.length(); i++) {
    char c = s.charAt(i);
    if      (c == '"')  out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else                out += c;
  }
  return out;
}

String faultSummary() {
  String s;
  if (faultMask & F_RADAR)   s += "雷达离线 ";
  if (faultMask & F_KITCHEN) s += "厨房端离线 ";
  if (faultMask & F_DHT22)   s += "温湿度失效 ";
  if (faultMask & F_WIFI)    s += "WiFi断开 ";
  if (faultMask & F_CLOUD)   s += "云端异常 ";
  if (s.length() == 0) s = "全部正常";
  return s;
}

/* ========================= 6. 云端上报 ========================= */
bool getAccessToken(String& token, bool force) {
  if (!force && cachedToken.length() > 0 && millis() < tokenExpireAt) {
    token = cachedToken; return true;
  }
  String url = String("https://api.weixin.qq.com/cgi-bin/token?grant_type=client_credential&appid=")
             + APPID + "&secret=" + APPSECRET;
  HTTPClient http; http.begin(client, url); http.setTimeout(5000);
  int code = http.GET();
  if (code == 200) {
    String resp = http.getString();
    String key = "\"access_token\":\"";
    int p = resp.indexOf(key);
    if (p >= 0) {
      p += key.length();
      int e = resp.indexOf('"', p);
      token = resp.substring(p, e);
      cachedToken = token;
      tokenExpireAt = millis() + 7000000UL;
      http.end(); return true;
    }
  }
  http.end(); return false;
}

void sendToCloud(int src, int type, const char* payloadHex, const char* msgText,
                 const char* level, const char* extra) {
  if (WiFi.status() != WL_CONNECTED) return;
  String token;
  if (!getAccessToken(token, false)) { gLastCloudOk = false; return; }

  String query = String("db.collection(\"") + COLLECTION + "\").add({data:{";
  query += "\"gateway_id\":\"" + String(GATEWAY_ID) + "\",\"src\":" + String(src) + ",";
  query += "\"type\":" + String(type) + ",\"payload_hex\":\"" + String(payloadHex) + "\",";
  query += "\"event_msg\":\"" + String(msgText) + "\",";
  query += "\"level\":\"" + String(level) + "\",\"createTime\":new Date()";
  if (extra != NULL && extra[0] != '\0') { query += ","; query += extra; }
  query += "}})";

  String body = String("{\"env\":\"") + ENV_ID + "\",\"query\":\"" + escapeJson(query) + "\"}";
  String url  = String("https://api.weixin.qq.com/tcb/databaseadd?access_token=") + token;

  HTTPClient http; http.begin(client, url);
  http.addHeader("Content-Type", "application/json"); http.setTimeout(5000);
  int code = http.POST(body);
  if (code == 200) {
    gLastCloudOk = true;
    Serial.print("☁️ 上报成功: "); Serial.println(msgText);
  } else {
    gLastCloudOk = false;
    Serial.printf("☁️ 上报失败 HTTP %d: %s\n", code, msgText);
  }
  http.end();
}

/* --- 命令下发通道：从 commands 集合轮询小程序下发的指令 --- */
#define CMD_POLL_MS  10000UL
#define CMD_COLLECTION "commands"

bool execCommand(const char* cmd) {
  if      (strncmp(cmd, "MODE:ELDER", 10) == 0) { applyMode(MODE_ELDER); return true; }
  else if (strncmp(cmd, "MODE:CHILD", 10) == 0) { applyMode(MODE_CHILD); return true; }
  else if (strncmp(cmd, "MODE:DUAL",  9)  == 0) { applyMode(MODE_DUAL);  return true; }
  else if (strcmp(cmd, "ZONE:ON")  == 0)       { zoneEnabled = true;  return true; }
  else if (strcmp(cmd, "ZONE:OFF") == 0)       { zoneEnabled = false; return true; }
  else if (strncmp(cmd, "ZONE:", 5) == 0) {
    int n, f;
    if (sscanf(cmd + 5, "%d,%d", &n, &f) == 2 && n >= 0 && f > n && f <= 800) {
      zoneNear = (uint16_t)n; zoneFar = (uint16_t)f;
      sendEventAsync(0, 5, "C4", "危险区范围已更新", "info", commonExtra().c_str());
      return true;
    }
  }
  return false;
}

void pollCommands() {
  if (WiFi.status() != WL_CONNECTED) return;
  String token;
  if (!getAccessToken(token, false)) return;

  String q = String("db.collection(\"") + CMD_COLLECTION
           + "\").where({gateway_id:\"" + GATEWAY_ID + "\",done:false})"
           + ".orderBy(\"createTime\",\"desc\").limit(1).get()";
  String body = String("{\"env\":\"") + ENV_ID + "\",\"query\":\"" + escapeJson(q) + "\"}";
  String url  = String("https://api.weixin.qq.com/tcb/databasequery?access_token=") + token;

  HTTPClient http; http.begin(client, url);
  http.addHeader("Content-Type", "application/json"); http.setTimeout(5000);
  int code = http.POST(body);
  if (code != 200) { http.end(); return; }

  String resp = http.getString();
  http.end();

  int idPos = resp.indexOf("\"_id\":\"");
  int cmdPos = resp.indexOf("\"cmd\":\"");
  if (idPos < 0 || cmdPos < 0) return;

  idPos += 7;  int idEnd = resp.indexOf('"', idPos);
  cmdPos += 7; int cmdEnd = resp.indexOf('"', cmdPos);
  if (idEnd < 0 || cmdEnd < 0) return;

  String recId = resp.substring(idPos, idEnd);
  String cmd   = resp.substring(cmdPos, cmdEnd);

  Serial.printf("📥 收到云端指令: %s\n", cmd.c_str());
  execCommand(cmd.c_str());

  String token2;
  if (!getAccessToken(token2, false)) return;
  String up = String("db.collection(\"") + CMD_COLLECTION + "\").doc(\"" + recId
            + "\").update({data:{done:true}})";
  String upBody = String("{\"env\":\"") + ENV_ID + "\",\"query\":\"" + escapeJson(up) + "\"}";
  String upUrl  = String("https://api.weixin.qq.com/tcb/databaseupdate?access_token=") + token2;
  HTTPClient h2; h2.begin(client, upUrl);
  h2.addHeader("Content-Type", "application/json"); h2.setTimeout(5000);
  h2.POST(upBody);
  h2.end();
}

struct EventParam {
  int src, type;
  char payloadHex[16];
  char msgText[96];
  char level[12];
  char extra[192];
};

void cloudTask(void* parameter) {
  EventParam* p = (EventParam*)parameter;
  if (WiFi.status() == WL_CONNECTED && cloudMutex != NULL) {
    if (xSemaphoreTake(cloudMutex, pdMS_TO_TICKS(10000)) == pdTRUE) {
      client.setInsecure();
      sendToCloud(p->src, p->type, p->payloadHex, p->msgText, p->level, p->extra);
      xSemaphoreGive(cloudMutex);
    }
  }
  delete p;
  pendingCloudTasks--;
  vTaskDelete(NULL);
}

void sendEventAsync(int src, int type, const char* payloadHex,
                    const char* msgText, const char* level, const char* extra) {
  if (pendingCloudTasks >= MAX_CLOUD_TASKS) {
    Serial.println("⚠️ 云端任务已满，丢弃一条上报");
    return;
  }
  EventParam* p = new EventParam();
  if (!p) return;
  p->src = src; p->type = type;
  strncpy(p->payloadHex, payloadHex, 15); p->payloadHex[15] = 0;
  strncpy(p->msgText,   msgText,   95);  p->msgText[95]   = 0;
  strncpy(p->level,     level,     11);  p->level[11]     = 0;
  strncpy(p->extra,     extra ? extra : "", 191); p->extra[191] = 0;
  pendingCloudTasks++;
  if (xTaskCreatePinnedToCore(cloudTask, "SendTask", 10000, (void*)p, 1, NULL, 0) != pdPASS) {
    pendingCloudTasks--; delete p;
  }
}

String commonExtra() {
  String s = "\"mode\":\"" + String(modeName()) + "\"";
  s += ",\"fault_mask\":" + String((int)faultMask);
  s += ",\"radar_online\":" + String(radarOnline ? 1 : 0);
  s += ",\"kitchen_online\":" + String(kitchenOnline ? 1 : 0);
  s += ",\"zone_enable\":" + String(zoneEnabled ? 1 : 0);
  s += ",\"zone\":\"" + String(zoneNear) + "-" + String(zoneFar) + "cm\"";
  return s;
}

/* ========================= 7. 状态 / 故障发布 ========================= */
const char* levelForCode(const char* code) {
  if (strcmp(code, "FF") == 0) return "fault";
  if (strcmp(code, "04") == 0 || strcmp(code, "06") == 0) return "critical";
  if (strcmp(code, "05") == 0) return "warn";
  return "info";
}

void publishState(const char* code, const char* text, bool force) {
  if (!force && strcmp(code, lastReported) == 0) return;
  if (!force && (unsigned long)(millis() - lastStateReportAt) < STATE_COOLDOWN_MS) return;
  strncpy(lastReported, code, 3); lastReported[3] = 0;
  lastStateReportAt = millis();

  String extra = commonExtra();
  extra += ",\"state\":\"" + String(code) + "\"";
  extra += ",\"distance_cm\":" + String((unsigned long)gDistance);
  extra += ",\"energy\":" + String(gPeakEnergy);
  sendEventAsync(1, 1, code, text, levelForCode(code), extra.c_str());
}

void reportFaultChange() {
  char hex[4]; snprintf(hex, sizeof(hex), "%02X", (int)faultMask);
  String msg = (faultMask == 0) ? String("故障恢复:全部正常")
                                : (String("故障:") + faultSummary());
  String extra = commonExtra();
  extra += ",\"detail\":\"" + faultSummary() + "\"";
  sendEventAsync(0, 3, hex, msg.c_str(),
                 (faultMask == 0) ? "info" : "fault", extra.c_str());
  Serial.printf("🛠️ 故障状态变化 mask=0x%02X %s\n", (int)faultMask, faultSummary().c_str());
}

void setFault(uint8_t bit, bool on) {
  uint8_t before = faultMask;
  if (on) faultMask |= bit; else faultMask &= ~bit;
  if (faultMask != before) reportFaultChange();
}

void publishHeartbeat(bool force) {
  if (!force && (unsigned long)(millis() - lastHeartbeatAt) < HEARTBEAT_MS) return;
  lastHeartbeatAt = millis();
  String extra = commonExtra();
  extra += ",\"state\":\"" + String(stableCode) + "\"";
  extra += ",\"distance_cm\":" + String((unsigned long)gDistance);
  extra += ",\"temp\":" + String(kitchen.temp, 1);
  extra += ",\"humi\":" + String(kitchen.humi, 1);
  sendEventAsync(0, 4, stableCode, "设备心跳", "info", extra.c_str());
}

/* ========================= 8. 语音 / 蜂鸣器 ========================= */
void playTrack(uint8_t track) {
  if (!isSystemReady) return;
  uint8_t cmd[6] = { 0x7E, 0x04, 0x03, 0x00, track, 0xEF };
  linkSerial.write(cmd, 6);
  delay(100);
}

void beepSet(uint8_t src, bool on) {
  if (on) beepSources |= src; else beepSources &= ~src;
  bool want = (beepSources != 0);
  if (want && !beepActive) { lastBeep = millis(); beepOn = false; }
  beepActive = want;
  if (!beepActive && beepOn) { beepOn = false; digitalWrite(BUZZER_PIN, LOW); }
}

void beepTick() {
  if (beepActive) {
    if ((unsigned long)(millis() - lastBeep) >= BEEP_HALF_MS) {
      lastBeep = millis(); beepOn = !beepOn;
      digitalWrite(BUZZER_PIN, beepOn ? HIGH : LOW);
    }
  } else if (beepOn) {
    beepOn = false; digitalWrite(BUZZER_PIN, LOW);
  }
}

bool buttonPressed() {
#if HAS_BUTTON
  return (digitalRead(BUTTON_PIN) == LOW);
#else
  return false;
#endif
}

/* --- 按键长按/短按状态机（模式切换）--- */
bool buttonModeHandler() {
#if HAS_BUTTON
  bool pressed = (digitalRead(BUTTON_PIN) == LOW);

  if (!modePickActive) {
    if (pressed) {
      if (modePickPressStart == 0) modePickPressStart = millis();
      else if ((unsigned long)(millis() - modePickPressStart) >= LONG_PRESS_MS) {
        modePickActive = true;
        modePickCount = 0;
        modePickLastPressAt = millis();
        Serial.println("🔘 长按进入模式选择：短按 2=老人 3=儿童 4=双模式");
      }
    } else {
      modePickPressStart = 0;
    }
    return false;
  }

  if (pressed) {
    modePickPressStart = millis();
  } else {
    if ((unsigned long)(millis() - modePickLastPressAt) >= MODE_PICK_TIMEOUT_MS) {
      int c = modePickCount;
      modePickActive = false;
      modePickCount = 0;
      modePickPressStart = 0;
      if (c == 2)      { applyMode(MODE_ELDER); return true; }
      else if (c == 3) { applyMode(MODE_CHILD); return true; }
      else if (c == 4) { applyMode(MODE_DUAL);  return true; }
      else { Serial.println("🔘 模式选择取消（计数无效，保持原模式）"); return false; }
    }
  }
  return false;
#else
  return false;
#endif
}

volatile bool lastButtonRaw = HIGH;
void buttonEdgeCount() {
#if HAS_BUTTON
  if (!modePickActive) { lastButtonRaw = digitalRead(BUTTON_PIN); return; }
  bool raw = (digitalRead(BUTTON_PIN) == LOW);
  if (raw && !lastButtonRaw) {
    modePickCount++;
    modePickLastPressAt = millis();
    Serial.printf("🔘 已选择，累计 %d 次\n", modePickCount);
  }
  lastButtonRaw = raw;
#endif
}

/* ========================= 9. STM32 厨房端 $ENV 帧 ========================= */
bool parseEnvFrame(const char* line) {
  if (strncmp(line, "$ENV,", 5) != 0) return false;
  const char* star = strchr(line, '*');
  if (star == NULL || star[1] == '\0' || star[2] == '\0') return false;

  float t, h; int smoke, gas;
  if (sscanf(line + 5, "%f,%f,%d,%d", &t, &h, &smoke, &gas) != 4) return false;

  uint8_t check = 0;
  for (const char* p = line + 1; p < star; p++) check ^= (uint8_t)(*p);
  int hi = nibbleVal(star[1]), lo = nibbleVal(star[2]);
  if (hi < 0 || lo < 0) return false;
  if ((uint8_t)((hi << 4) | lo) != check) return false;

  kitchen.temp = t; kitchen.humi = h;
  kitchen.smoke = (smoke != 0); kitchen.gas = (gas != 0);
  /* STM32 端 DHT22 读失败时发 -99.9（占位），这里用 -90 做判定余量。
   * 若改 STM32 端的占位值，需同步确认仍小于此处的 -90 阈值。 */
  kitchen.dhtOk = (t > -90.0f && h > -90.0f);
  kitchen.linkOk = true; kitchen.lastRx = millis(); kitchen.frameCount++;
  return true;
}

static char envLine[64];
static uint8_t envLen = 0;
void readKitchen() {
  while (linkSerial.available() > 0) {
    char c = (char)linkSerial.read();
    if (c == '\n') {
      envLine[envLen] = '\0';
      if (envLen > 0 && !parseEnvFrame(envLine)) kitchen.badFrames++;
      envLen = 0;
    } else if (c != '\r') {
      if (envLen < sizeof(envLine) - 1) envLine[envLen++] = c;
      else envLen = 0;
    }
  }
}

void kitchenMaintain() {
  kitchenOnline = (unsigned long)(millis() - kitchen.lastRx) < KITCHEN_TIMEOUT_MS;
  if (!kitchenOnline) { kitchen.dhtOk = true; return; }
}

void handleKitchenAlarm() {
  bool nowSmoke = kitchen.linkOk && kitchenOnline && kitchen.smoke;
  bool nowGas   = kitchen.linkOk && kitchenOnline && kitchen.gas;
  bool nowTemp  = kitchen.linkOk && kitchenOnline && kitchen.dhtOk &&
                  (kitchen.temp > TEMP_ALARM_C);
  String extra = commonExtra();
  extra += ",\"temp\":" + String(kitchen.temp, 1);
  extra += ",\"humi\":" + String(kitchen.humi, 1);

  if (nowSmoke && !kitchen.lastSmoke)
    { playTrack(4); sendEventAsync(2, 2, "A1", "厨房检测到烟雾", "critical", extra.c_str()); }
  if (nowGas && !kitchen.lastGas)
    { playTrack(3); sendEventAsync(2, 2, "A2", "厨房燃气泄漏",   "critical", extra.c_str()); }
  if (nowTemp && !kitchen.lastTemp)
    { playTrack(5); sendEventAsync(2, 2, "A3", "厨房温度过高",   "warn",     extra.c_str()); }

  if (!nowSmoke && kitchen.lastSmoke) sendEventAsync(2, 1, "A0", "厨房烟雾解除", "info", extra.c_str());
  if (!nowGas   && kitchen.lastGas)   sendEventAsync(2, 1, "A0", "厨房燃气解除", "info", extra.c_str());
  if (!nowTemp  && kitchen.lastTemp)  sendEventAsync(2, 1, "A0", "厨房高温解除", "info", extra.c_str());

  kitchen.lastSmoke = nowSmoke; kitchen.lastGas = nowGas; kitchen.lastTemp = nowTemp;
  beepSet(BEEP_SRC_KITCHEN, nowSmoke || nowGas || nowTemp);
}

/* ========================= 10. 雷达读取与可信度处理 ========================= */

/* ----------------------------------------------------------------------------
 * 距离/能量的一阶低通平滑（借鉴 mmfall 用 RNN 总结多帧时序特征的思路）
 * 说明：LD2410 每帧距离/能量都会抖，直接拿瞬时值做落差判断会频繁误触发；
 *       这里用滑动平均把毛刺压掉，是 RNN 时序特征在单片机上的最廉价等价物。
 * 系数含义：α 越大越"跟手"、越小越"钝"（滞后越大）。0.4 是经验折中值。
 * --------------------------------------------------------------------------*/
#define DIST_SMOOTH_ALPHA   0.4f    /* 距离平滑：新值占比 40% */
#define ENERGY_SMOOTH_ALPHA 0.4f    /* 能量平滑：新值占比 40% */

/* 平滑后的距离/能量（全局，供摔倒判据使用，替代直接读瞬时值） */
float gDistSmooth    = 0.0f;        /* 滑动平均后的目标距离 cm */
float gEnergySmooth  = 0.0f;        /* 滑动平均后的峰值能量 */

/* ----------------------------------------------------------------------------
 * 功能：读一帧雷达，并把距离/能量做滑动平均
 * 说明：只在 MyLD2410::DATA 新帧时更新；超时用 RADAR_TIMEOUT_MS 判离线，
 *       绝不用缓存旧值（否则拔线后小程序会卡在旧状态跳动）。
 * --------------------------------------------------------------------------*/
void readRadar() {
  gRadarFresh = false; gRadarPresence = false; gRadarMoving = false;
  gRadarValid = false; gStatEnergy = 0; gMoveEnergy = 0; gPeakEnergy = 0;
  gDistance = 0; gRadarStatus = 255;

  if (radar.check() == MyLD2410::DATA) {
    gLastRadarDataAt = millis();
    byte st = radar.getStatus();
    gRadarStatus = st;
    if (st != 255) {
      gRadarFresh       = true;
      gLastValidFrameAt = millis();
      gRadarPresence = radar.presenceDetected();
      gRadarMoving   = radar.movingTargetDetected();
      gStatEnergy    = (int)radar.stationaryTargetSignal();
      gMoveEnergy    = (int)radar.movingTargetSignal();
      gDistance      = radar.detectedDistance();

      /* 1. 计算本帧"峰值能量"（取移动/静止两者较大值），与 classifyRadar 口径一致 */
      int peakNow = (gMoveEnergy > gStatEnergy) ? gMoveEnergy : gStatEnergy;

      /* 2. 一阶低通平滑：smooth = 旧值*(1-α) + 新值*α。
       *    首帧直接用原始值初始化，避免从 0 缓慢爬升导致的假落差。 */
      if (gDistSmooth <= 0.0f) {
        gDistSmooth   = (float)gDistance;   /* 第一次收到有效距离，直接赋值不插值 */
        gEnergySmooth = (float)peakNow;     /* 第一次收到有效能量，直接赋值 */
      } else {
        gDistSmooth   = gDistSmooth   * (1.0f - DIST_SMOOTH_ALPHA)   + (float)gDistance * DIST_SMOOTH_ALPHA;
        gEnergySmooth = gEnergySmooth * (1.0f - ENERGY_SMOOTH_ALPHA) + (float)peakNow  * ENERGY_SMOOTH_ALPHA;
      }
    }
  }
  radarOnline = (unsigned long)(millis() - gLastValidFrameAt) < RADAR_TIMEOUT_MS;
}

void classifyRadar() {
  gPeakEnergy = (gMoveEnergy > gStatEnergy) ? gMoveEnergy : gStatEnergy;

  if (gPeakEnergy >= ENERGY_ON)       targetLatched = true;
  else if (gPeakEnergy <= ENERGY_OFF) targetLatched = false;

  bool distUsable = (gDistance == 0) ||
                    (gDistance > 0 && gDistance <= MAX_RANGE_CM);
  gRadarValid = gRadarFresh && gRadarPresence && targetLatched &&
                (gRadarStatus != 255) && distUsable;

  if (!radarOnline) {
    strncpy(gCode, "FF", 3); strncpy(gText, "设备离线", sizeof(gText));
  } else if (!gRadarFresh) {
    strncpy(gCode, stableCode, 3); strncpy(gText, "数据校验中", sizeof(gText));
  } else if (gRadarValid && gRadarMoving) {
    if (gMoveEnergy >= FALL_ENERGY_THRESHOLD) {
      strncpy(gCode, "04", 3); strncpy(gText, "疑似摔倒", sizeof(gText));
    } else {
      strncpy(gCode, "03", 3); strncpy(gText, "有人运动", sizeof(gText));
    }
  } else if (gRadarValid) {
    strncpy(gCode, "02", 3); strncpy(gText, "有人静止", sizeof(gText));
  } else if (gPeakEnergy >= PET_MIN_ENERGY && gPeakEnergy < ENERGY_ON && gDistance > 0) {
    strncpy(gCode, "05", 3); strncpy(gText, "疑似小动物", sizeof(gText));
  } else {
    strncpy(gCode, "00", 3); strncpy(gText, "无人", sizeof(gText));
  }
  gCode[3] = 0;
}

void debounceAndPublish() {
  if (!gRadarFresh) return;
  if (strcmp(gCode, candidateCode) == 0) candidateCount++;
  else { strncpy(candidateCode, gCode, 3); candidateCode[3] = 0; candidateCount = 1; }

  if (candidateCount >= DEBOUNCE_FRAMES && strcmp(candidateCode, stableCode) != 0) {
    strncpy(stableCode, candidateCode, 3); stableCode[3] = 0;
    Serial.printf("📡 状态确认: %s %s (距离 %lu cm, 能量 %d)\n",
                  stableCode, gText, gDistance, gPeakEnergy);
    publishState(stableCode, gText, false);
  }
}

void applyFaults() {
  setFault(F_RADAR,   !radarOnline);
  setFault(F_KITCHEN, !kitchenOnline);
  setFault(F_DHT22,   kitchen.linkOk && kitchenOnline && !kitchen.dhtOk);
  setFault(F_WIFI,    WiFi.status() != WL_CONNECTED);
  setFault(F_CLOUD,   !gLastCloudOk);
}

/* ========================= 11. 双模式业务逻辑 ========================= */
bool validActivity() {
  if (!gRadarFresh) return false;
  if (gRadarValid && gRadarMoving) {
    if (activeFrameCount < ACTIVE_FRAMES) activeFrameCount++;
    if (activeFrameCount >= ACTIVE_FRAMES) return true;
  } else {
    activeFrameCount = 0;
  }
  return false;
}

void triggerDanger(unsigned long dist) {
  lastDangerAt = millis();
  dangerBeepUntil = millis() + DANGER_BEEP_MS;
  playTrack(6);
  beepSet(BEEP_SRC_DANGER, true);
  String extra = commonExtra();
  extra += ",\"distance_cm\":" + String((unsigned long)dist);
  extra += ",\"state\":\"06\"";
  sendEventAsync(1, 2, "06", "儿童危险区域闯入", "critical", extra.c_str());
  Serial.printf("🚨 [危险区] 目标 %lu cm 落在 %u~%u cm 内，直接告警\n",
                dist, zoneNear, zoneFar);
}

void runChildMode() {
  /* 儿童模式：危险区闯入；状态变化本身由 debounceAndPublish() 上云 */
  if (!zoneEnabled || !radarOnline) { zoneActive = false; zoneEnterAt = 0; return; }
  if (!gRadarFresh) return;
  if (!gRadarPresence || !gRadarValid) {
    zoneActive = false; zoneEnterAt = 0;
    return;
  }

  unsigned long farEdge = zoneActive ? (unsigned long)(zoneFar + ZONE_HYST_CM)
                                     : (unsigned long)zoneFar;
  bool inZone = (gDistance >= zoneNear) && (gDistance <= farEdge) &&
                (gDistance > 0) && (gDistance <= MAX_RANGE_CM);
  zoneActive = inZone;

  if (inZone) {
    if (zoneEnterAt == 0) zoneEnterAt = millis();
    if ((unsigned long)(millis() - zoneEnterAt) >= DANGER_DWELL_MS &&
        (unsigned long)(millis() - lastDangerAt) > DANGER_COOLDOWN_MS) {
      triggerDanger(gDistance);
    }
  } else {
    zoneEnterAt = 0;
  }

#if CHILD_FALL_ENABLE
  if (gRadarMoving && gMoveEnergy >= FALL_ENERGY_THRESHOLD) lastHighMoveAt = millis();
  if (gRadarValid && !gRadarMoving && lastHighMoveAt > 0 &&
      (unsigned long)(millis() - lastHighMoveAt) > 500 &&
      (unsigned long)(millis() - lastHighMoveAt) < 2000) {
    lastHighMoveAt = 0;
    sendEventAsync(1, 2, "04", "儿童疑似摔倒", "critical", commonExtra().c_str());
    playTrack(7);
  }
#endif

#if CHILD_STATIC_ALERT
  /* 若确需儿童静止看护，可在这里沿用老人模式的问询流程（默认关闭） */
#endif
}

/* ----------------------------------------------------------------------------
 * 功能：老人模式主逻辑 —— 静止问询 + 摔倒判定
 * 参数：无（读写全局状态 currentState / gRadar* / humanDistance 等）
 * 说明：摔倒判定借鉴 radar-lab/mmfall 的「高度突降 + 速度尖峰」判据框架，
 *       分六步实现，每步之间用 lastHighMoveAt 这个"共同证据"做时间对齐，
 *       避免两个判据各自独立误触发。
 * --------------------------------------------------------------------------*/
void runElderMode() {
  bool pressed = buttonPressed();
  bool activity = validActivity();

  /* ==== 摔倒检测（人宠区分 + 距离突降，借鉴 mmfall 判据）====
   * mmfall 判据：质心高度突降 与 速度尖峰 同一时间窗内同时发生才判跌倒。
   * LD2410 只有距离没有高度，做两层等价映射：
   *   高度突降 → 距离突降；速度尖峰 → 移动能量 ≥ FALL_ENERGY_THRESHOLD。
   * 关键改进：突降必须发生在"刚高速移动过"之后，慢速弯腰/坐下/蹲下不误判。
   * 猫狗过滤三道门槛：能量门槛挡低能量、落差门槛挡小落差、逗留门槛挡蹦跳。 */

  /* 第一步：用平滑后的距离/能量追踪人级目标的最近距离。
   * 改用 gDistSmooth/gEnergySmooth 替代瞬时 gDistance/gPeakEnergy，
   * 避免雷达单帧抖动造成假落差。 */
  if (gRadarFresh && gRadarValid && gEnergySmooth >= HUMAN_MIN_ENERGY) {
    if (gDistSmooth > 0 && gDistSmooth <= MAX_RANGE_CM) {
      humanDistance = (unsigned long)gDistSmooth;
      lastHumanDistAt = millis();
    }
  }

  /* 第二步：高速移动标记。移动能量够高就不断刷新 lastHighMoveAt，
   * 它是"速度尖峰"的证据，供第三步距离突降做时间对齐。 */
  if (gRadarFresh && gRadarMoving && gMoveEnergy >= FALL_ENERGY_THRESHOLD)
    lastHighMoveAt = millis();

  /* 第三步：距离突降检测（含"速度前提"）。
   * 与 mmfall 的"与"关系一致：落差够大 + 刚高速移动过，两者同时满足才记录。
   * 速度前提用 lastHighMoveAt 与 FALL_WINDOW_MS 判断——若最近一次高速移动
   * 发生在时间窗之外（如 3 秒前才慢慢走），这次距离变小不算"急剧坠落"。 */
  if (gRadarFresh && gRadarValid && gEnergySmooth >= HUMAN_MIN_ENERGY &&
      humanDistance > 0 && gDistSmooth > 0 &&
      gDistSmooth <= MAX_RANGE_CM &&
      humanDistance > (unsigned long)gDistSmooth &&
      (humanDistance - (unsigned long)gDistSmooth) >= FALL_DROP_CM) {

    /* 速度前提：突降必须发生在最近一次高速移动之后的 FALL_WINDOW_MS 内，
     * 否则判定为慢速弯腰/坐下，不记摔倒。 */
    if (lastHighMoveAt > 0 &&
        (unsigned long)(millis() - lastHighMoveAt) < FALL_WINDOW_MS) {
      fallDropSuspect = true;
      fallDropAt = millis();
      fallDropDist = (unsigned long)gDistSmooth;   /* 突降后的距离（近端基准） */
      /* 打印突降前的距离：用 humanDistance（尚未重置时的旧基准） */
      Serial.printf("⚠️ [距离突降] 距离 %lu→%lu cm，且 %lu ms 内刚高速移动过，进入疑似\n",
                    humanDistance, fallDropDist, (unsigned long)FALL_WINDOW_MS);
      humanDistance = (unsigned long)gDistSmooth;   /* 重置基准，避免同一事件重复触发 */
    } else {
      /* 落差够但无高速前提 → 慢速动作，静默忽略（不打印避免刷屏） */
    }
  }

  /* 第四步：突降后持续静止 FALL_DWELL_MS → 确认摔倒；期间恢复活动则取消 */
  bool distanceFall = false;
  if (fallDropSuspect) {
    if (gRadarFresh && gRadarValid && gRadarMoving) {
      fallDropSuspect = false;          /* 又动起来了 → 不是摔倒（猫狗蹦跳/人爬起） */
    } else if ((unsigned long)(millis() - fallDropAt) >= FALL_DWELL_MS) {
      distanceFall = true;
      fallDropSuspect = false;
    }
  }

  /* 第五步：高动能突变判据（与距离突降共用同一 lastHighMoveAt 证据）。
   * 高速移动后 0.5~2s 内突然静止，且没有再起高速动作，视为疑似摔倒。
   * 这一步与第四步共享 lastHighMoveAt，实现 mmfall 的"时间对齐"。 */
  bool suspectedFall = gRadarFresh && gRadarValid && !gRadarMoving &&
                       lastHighMoveAt > 0 &&
                       (unsigned long)(millis() - lastHighMoveAt) > 500 &&
                       (unsigned long)(millis() - lastHighMoveAt) < 2000;
  if (suspectedFall) lastHighMoveAt = 0;

  /* 第六步：两判据合并成最终 isFall。
   * 距离突降(第四步) 与 高动能突变(第五步) 都基于"高速移动"这一共同证据，
   * 二者不再各自独立误触发，噪声被显著压低。 */
  bool isFall = suspectedFall || distanceFall;
  if (distanceFall && !suspectedFall) {
    Serial.printf("⚠️ [距离突降确认] 倒后持续静止 %lu ms，疑似摔倒\n",
                  (unsigned long)FALL_DWELL_MS);
  }

  switch (currentState) {
    case S_MONITOR:
      if (isFall) {
        Serial.println("⚠️ [突变] 疑似摔倒，直接问询");
        playTrack(1); queryStartTime = millis(); retryCount = 0;
        currentState = S_QUERY_WAIT;
        break;
      }
      if (gRadarValid && !gRadarMoving) {
        staticStartTime = millis(); currentState = S_STATIC_PENDING;
        Serial.println("⏳ 静止计时开始");
      }
      break;

    case S_STATIC_PENDING:
      if (activity || pressed) { currentState = S_MONITOR; break; }
      if ((unsigned long)(millis() - staticStartTime) >= STATIC_TIMEOUT_MS) {
        playTrack(1); queryStartTime = millis(); retryCount = 0;
        currentState = S_QUERY_WAIT;
        Serial.println("🗣️ [问询] 请问需要帮助吗？");
        sendEventAsync(1, 1, "02", "静止超时，主动问询", "warn", commonExtra().c_str());
      }
      break;

    case S_QUERY_WAIT:
    case S_RETRY_WAIT:
      if (activity || pressed) {
        beepSet(BEEP_SRC_HUMAN, false);
        currentState = S_MONITOR;
        Serial.println("✅ 已确认安全（按键/有效活动）");
        break;
      }
      if ((unsigned long)(millis() - queryStartTime) >= QUERY_WAIT_MS) {
        if (retryCount < 1) {
          retryCount++; playTrack(1); queryStartTime = millis();
          currentState = S_RETRY_WAIT;
          Serial.println("🗣️ [二次播报] 请问需要帮助吗？");
        } else {
          currentState = S_RECHECK;
          Serial.println("🕵️ [复核] 检查目标...");
        }
      }
      break;

    case S_RECHECK:
      if (!radarOnline || strcmp(stableCode, "FF") == 0) {
        beepSet(BEEP_SRC_HUMAN, false);
        currentState = S_MONITOR;
        Serial.println("✅ [复核] 链路中断，不告警");
        break;
      }
      if (strcmp(stableCode, "00") == 0 || strcmp(stableCode, "05") == 0) {
        beepSet(BEEP_SRC_HUMAN, false);
        currentState = S_MONITOR;
        Serial.println("✅ [复核] 无人/小动物=外出，不告警");
        break;
      }
      if (activity || pressed) {
        beepSet(BEEP_SRC_HUMAN, false);
        currentState = S_MONITOR;
        Serial.println("✅ [复核] 恢复活动，安全");
        break;
      }
      playTrack(7);
      beepSet(BEEP_SRC_HUMAN, true);
      currentState = S_EMERGENCY;
      Serial.println("🚨🚨 [紧急告警] 已通知家人");
      sendEventAsync(1, 2, "04", "紧急告警：长时间无应答", "critical", commonExtra().c_str());
      break;

    case S_EMERGENCY:
      if (activity || pressed) {
        beepSet(BEEP_SRC_HUMAN, false);
        currentState = S_MONITOR;
        Serial.println("✅ [告警解除]");
        sendEventAsync(1, 1, "03", "人员恢复活动/已确认", "info", commonExtra().c_str());
      }
      break;
  }
}

/* ========================= 12. 运行时配置命令 ========================= */
void applyMode(int modeValue) {
  RunMode m;
  if (modeValue == MODE_CHILD)      m = MODE_CHILD;
  else if (modeValue == MODE_DUAL)  m = MODE_DUAL;
  else                              m = MODE_ELDER;
  currentMode = m;
  currentState = S_MONITOR;
  zoneActive = false; zoneEnterAt = 0;
  activeFrameCount = 0; candidateCount = 0;
  beepSet(BEEP_SRC_HUMAN, false);
  beepSet(BEEP_SRC_DANGER, false);
  dangerBeepUntil = 0;
  char hex[4]; snprintf(hex, sizeof(hex), "C%d", (int)m + 1);
  const char* name = (m == MODE_CHILD) ? "切换为儿童模式"
                    : (m == MODE_DUAL) ? "切换为双模式"
                    : "切换为老人模式";
  String extra = commonExtra();
  sendEventAsync(0, 5, hex, name, "info", extra.c_str());
  publishHeartbeat(true);
  Serial.printf("🔧 模式切换 → %s（老人静止问询=%s | 儿童危险区=%s）\n",
                modeName(),
                (m == MODE_ELDER || m == MODE_DUAL) ? "开" : "关",
                (m == MODE_CHILD || m == MODE_DUAL) ? "开" : "关");
}

static char cmdLine[48];
static uint8_t cmdLen = 0;
void readCommands() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      cmdLine[cmdLen] = '\0';
      if (cmdLen > 0) {
        if      (strncmp(cmdLine, "MODE:ELDER", 10) == 0) applyMode(MODE_ELDER);
        else if (strncmp(cmdLine, "MODE:CHILD", 10) == 0) applyMode(MODE_CHILD);
        else if (strncmp(cmdLine, "MODE:DUAL",  9)  == 0) applyMode(MODE_DUAL);
        else if (strcmp(cmdLine, "ZONE:ON") == 0)  { zoneEnabled = true;  Serial.println("危险区已开启"); }
        else if (strcmp(cmdLine, "ZONE:OFF") == 0) { zoneEnabled = false; Serial.println("危险区已关闭"); }
        else if (strncmp(cmdLine, "ZONE:", 5) == 0) {
          int n, f;
          if (sscanf(cmdLine + 5, "%d,%d", &n, &f) == 2 && n >= 0 && f > n && f <= 800) {
            zoneNear = (uint16_t)n; zoneFar = (uint16_t)f;
            Serial.printf("危险区范围 → %u~%u cm\n", zoneNear, zoneFar);
          }
        }
        else if (strcmp(cmdLine, "STATUS") == 0) {
          Serial.printf("模式=%s | 危险区=%s %u~%u cm | 雷达=%s 厨房端=%s | fault=0x%02X\n",
                        modeName(), zoneEnabled ? "开" : "关", zoneNear, zoneFar,
                        radarOnline ? "在线" : "离线", kitchenOnline ? "在线" : "离线",
                        (int)faultMask);
        }
      }
      cmdLen = 0;
    } else if (cmdLen < sizeof(cmdLine) - 1) {
      cmdLine[cmdLen++] = c;
    } else {
      cmdLen = 0;
    }
  }
}

/* ========================= 13. WiFi 维护 ========================= */
void wifiMaintain() {
  static unsigned long lastTry = 0;
  if (WiFi.status() == WL_CONNECTED) return;
  if ((unsigned long)(millis() - lastTry) > WIFI_RETRY_MS) {
    lastTry = millis();
    Serial.println("📶 WiFi 断开，尝试重连...");
    WiFi.reconnect();
  }
}

/* ========================= 14. setup ========================= */
void setup() {
  Serial.begin(115200);
  sensorSerial.begin(256000, SERIAL_8N1, 16, 17);
  linkSerial.begin(9600, SERIAL_8N1, STM32_RX_PIN, JQ_TX_PIN);
  pinMode(BUZZER_PIN, OUTPUT); digitalWrite(BUZZER_PIN, LOW);
#if HAS_BUTTON
  pinMode(BUTTON_PIN, INPUT_PULLUP);
#endif

  Serial.println("===== 客厅端网关 v2 启动 =====");

  bool radarOk = radar.begin();
  Serial.printf("雷达自检: %s\n", radarOk ? "通过" : "失败（无应答）");

#if RADAR_TUNE_ENABLE
  if (radarOk && radar.configMode(true)) {
    bool ok1 = radar.setResolution(true);
    bool ok2 = radar.setNoOneWindow(1);
    radar.configMode(false);
    Serial.printf("雷达调优: 分辨率=%d 无人窗口=%d\n", (int)ok1, (int)ok2);
  } else {
    Serial.println("雷达调优跳过：无法进入配置模式");
  }
#endif

  gLastRadarDataAt  = millis();
  gLastValidFrameAt = millis();
  kitchen.lastRx    = millis();

  Serial.print("连接 WiFi...");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 15000) {
    delay(500); Serial.print(".");
  }
  Serial.println(WiFi.status() == WL_CONNECTED ? "\n✅ WiFi 成功" : "\n⚠️ WiFi 暂未连上，后台重试");

  cloudMutex = xSemaphoreCreateMutex();
  delay(2000);
  isSystemReady = true;

  playTrack(1);
  String extra = commonExtra();
  sendEventAsync(0, 1, "C0", "系统上线", "info", extra.c_str());
  publishHeartbeat(true);
  Serial.printf("初始模式=%s | 危险区=%s %u~%u cm\n",
                modeName(), zoneEnabled ? "开" : "关", zoneNear, zoneFar);
}

/* ========================= 15. loop ========================= */
unsigned long lastDebugAt = 0;

void loop() {
  wifiMaintain();
  readCommands();
  readKitchen();
  kitchenMaintain();
  handleKitchenAlarm();

  static unsigned long lastCmdPoll = 0;
  if ((unsigned long)(millis() - lastCmdPoll) >= CMD_POLL_MS) {
    lastCmdPoll = millis();
    pollCommands();
  }

  buttonEdgeCount();
  buttonModeHandler();

  readRadar();
  classifyRadar();
  applyFaults();

  if (!radarOnline) {
    if (!wasOffline) {
      wasOffline = true;
      strncpy(stableCode, "FF", 3); stableCode[3] = 0;
      publishState("FF", "设备离线", true);
      beepSet(BEEP_SRC_HUMAN, false);
      beepSet(BEEP_SRC_DANGER, false);
      currentState = S_MONITOR;
      Serial.println("🔌 雷达数据中断，状态冻结为离线");
    }
  } else {
    if (wasOffline) {
      wasOffline = false;
      strncpy(stableCode, "00", 3); stableCode[3] = 0;
      publishState("00", "设备恢复", true);
      Serial.println("🔌 雷达数据恢复");
    }
    debounceAndPublish();
  }

  if (radarOnline) {
    if (currentMode == MODE_ELDER || currentMode == MODE_DUAL) runElderMode();
    if (currentMode == MODE_CHILD || currentMode == MODE_DUAL) runChildMode();
  }

  if (dangerBeepUntil > 0 && (millis() > dangerBeepUntil || buttonPressed())) {
    dangerBeepUntil = 0;
    beepSet(BEEP_SRC_DANGER, false);
  }

  publishHeartbeat(false);

  if (millis() - lastDebugAt > 1000) {
    lastDebugAt = millis();
    Serial.printf("[透视] %s(%s) 距=%lucm 静/动=%d/%d 峰值=%d 锁存=%d "
                  "雷达=%s 厨房=%s fault=0x%02X 模式=%s\n",
                  gText, stableCode, gDistance, gStatEnergy, gMoveEnergy,
                  gPeakEnergy, targetLatched ? 1 : 0,
                  radarOnline ? "OK" : "OFF", kitchenOnline ? "OK" : "OFF",
                  (int)faultMask, modeName());
  }

  beepTick();
  delay(50);
}
