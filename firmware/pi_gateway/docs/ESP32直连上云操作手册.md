# ESP32 直连上云 · 保姆级操作手册

> 这份文档是给**完全没弄过 ESP32 的人**写的：从装软件开始，每一步点哪里、抄哪段代码都写清楚。
> 目标：让 ESP32 用自带 WiFi 把数据发到你的微信小程序（不经过树莓派）。
> 日期：2026-11-16。字段协议三方共用，改动要同步。

---

## 第 0 部分：30 秒搞懂你要干什么

```
STM32（环境）─串口─▶ ESP32（人体+转发）─WiFi─▶ 云函数 ─▶ 云数据库 ─▶ 你的小程序
```

ESP32 就干一件事：**把数据包装成一段固定格式的 JSON，用 WiFi 发到一个网址（云函数地址）**。发过去之后，云函数自动存进数据库，小程序就能读到。

你要做的只有 4 件事：
1. 装软件（Arduino IDE）
2. 抄一段代码进去，改 3 个地方（WiFi名、WiFi密码、云函数地址）
3. 点"上传"把代码烧进 ESP32
4. 打开串口监视器看有没有成功

> ⚠️ 前提：云函数地址（`CLOUD_URL`）要先把云函数部署好才有。如果还没有，先照这份把软件装好、代码烧好、WiFi 连通，地址那步留空，等地址拿到填上再传一次就行。

---

## 第 1 部分：准备东西

| 要准备 | 说明 |
|---|---|
| ESP32 开发板 | 最常见的 "ESP32 Dev Module"（30 针那种），淘宝/京东几十块 |
| USB 线 | 能传数据的（不是只能充电的）。ESP32 板子上一般是 Micro-USB 或 Type-C |
| 一台电脑 | Windows，能上网 |
| STM32 板子 | 第 4 部分才用得上，先跑通第 3 部分可以不要 |

---

## 第 2 部分：装软件（照着点）

### 2.1 装 Arduino IDE（写代码的软件）

1. 浏览器打开：`https://www.arduino.cc/en/software`
2. 找到 **Windows** 那一栏，点下载（会让你捐助，点 "JUST DOWNLOAD" 也行）
3. 下载完双击安装，一路 "Next" → "Install" → "Finish"

### 2.2 让 IDE 认识 ESP32（装开发板支持包）

Arduino IDE 默认只认 Arduino 板，要让认 ESP32：

1. 打开 Arduino IDE
2. 顶部菜单点 **文件 → 首选项**（File → Preferences）
3. 找到 **"附加开发板管理器网址"** 那个输入框，把下面这行粘进去：
   ```
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
   （如果框里已经有别的网址，用逗号隔开，别删原来的）
4. 点 **OK**
5. 顶部菜单点 **工具 → 开发板 → 开发板管理器**（Tools → Board → Boards Manager）
6. 在搜索框搜 `esp32`，找到 **"esp32 by Espressif Systems"**
7. 点 **安装**（Install），要下载几百 MB，**等几分钟**（可能要翻墙，慢的话多等等）
8. 装完关掉开发板管理器

> ✅ 到这步，软件环境就好了。**WiFi、发 HTTP 的库都是 ESP32 自带的，不用额外装库**。

---

## 第 3 部分：版本 A —— 先让 ESP32 发一条假数据（最容易成功）

> 这一版**不用接 STM32**，ESP32 上电后自动发一条"危险区闯入"告警。先把这条链路跑通，你就能在小程序看到数据，建立信心。

### 3.1 新建文件，抄代码

1. Arduino IDE 里点 **文件 → 新建**（会出来一个空窗口）
2. 把窗口里原有的内容 **全选删掉**（Ctrl+A 然后 Delete）
3. 把下面这段**完整复制**进去：

```cpp
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// ============ 只改这 3 处 ============
const char* WIFI_SSID = "你的WiFi名";       // 比如 "CMCC-1234"
const char* WIFI_PASS = "你的WiFi密码";     // WiFi 密码
const char* CLOUD_URL = "https://替换成云函数地址";  // 等部署云函数后填
// =====================================

WiFiClientSecure client;   // 发 HTTPS 用

void setup() {
  Serial.begin(115200);    // 打开串口，用来看日志
  client.setInsecure();    // 演示用：跳过证书校验（正式部署建议烧证书）

  // 连接 WiFi
  Serial.print("正在连接 WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi 连接成功！IP = " + WiFi.localIP().toString());

  // 连上后立刻发一条测试告警：危险区闯入
  sendEvent(1, 1, "04", "critical");
}

void loop() {
  // 每 10 秒发一条，方便你观察数据不断进来
  delay(10000);
  sendEvent(1, 1, "03", "info");   // 03 = 活动
}

// 发送一条事件到云函数
void sendEvent(int src, int type, const char* payloadHex, const char* level) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi 断了，本次跳过");
    return;
  }

  HTTPClient http;
  http.begin(client, CLOUD_URL);
  http.addHeader("Content-Type", "application/json");

  // 拼 JSON —— 字段必须和树莓派 push.py 一致
  String body = "{";
  body += "\"gateway_id\":\"GW-SEN-001\",";
  body += "\"event_id\":\"ESP32_" + String(millis()) + "\",";
  body += "\"ts\":0,";
  body += "\"src\":" + String(src) + ",";
  body += "\"type\":" + String(type) + ",";
  body += "\"payload_hex\":\"" + String(payloadHex) + "\",";
  body += "\"level\":\"" + String(level) + "\"";
  body += "}";

  Serial.println("发送内容: " + body);
  int code = http.POST(body);                 // 关键：这一行把数据发出去
  Serial.println("返回码(200=成功): " + String(code));
  Serial.println("服务器返回: " + http.getString());
  http.end();
}
```

### 3.2 改 3 个地方

在代码最上面，把引号里的内容换成你的：

- `WIFI_SSID` → 你的 WiFi 名字（**注意 ESP32 只连 2.4G WiFi**，连不了 5G）
- `WIFI_PASS` → 你的 WiFi 密码
- `CLOUD_URL` → 云函数地址（现在还没有就先留着占位，但**不填真实地址发不出去**）

### 3.3 选板子、选端口、上传（小白最容易卡住的地方）

**第一步：把 ESP32 用 USB 线插到电脑上。**

**第二步：选开发板型号** —— 顶部菜单：
`工具 → 开发板 → ESP32 Arduino → ESP32 Dev Module`
（如果你装的是老版本，路径可能是 `工具 → 开发板 → ESP32 Dev Module`）

**第三步：选串口（端口）** —— 顶部菜单：
`工具 → 端口（Port）` → 会看到一个或多个 `COMx`，**选那个新出现的**（插线前后对比一下就知道是哪个）。

> ❓ **看不到 COM 口？** 说明电脑没装 USB 转串口驱动。去搜 "CH340 驱动" 或 "CP2102 驱动" 装一个（看 ESP32 板子上那颗小芯片写的字），装完重启 IDE 再看。

**第四步：点上传** —— 点左上角那个 **→（右箭头）** 按钮。
- IDE 会先编译（下面滚动一堆字），然后显示 `Connecting......`
- 如果一直卡在 Connecting 不动：**按住 ESP32 板子上的 `BOOT` 键**（标着 IO0 / BOOT 的小按钮），看到开始上传再松手
- 出现 `Hard resetting via RTS pin...` 或 `Upload complete` = 烧录成功 ✅

### 3.4 打开串口监视器看结果

点右上角 **放大镜图标（串口监视器）**，或菜单 `工具 → 串口监视器`：
- 右下角波特率选 **115200**
- 应该看到：
  ```
  正在连接 WiFi......
  WiFi 连接成功！IP = 192.168.x.x
  发送内容: {"gateway_id":"GW-SEN-001",...,"level":"critical"}
  返回码(200=成功): 200
  服务器返回: {"ok":true,"id":"..."}
  ```
- 看到 `返回码 200` 和 `{"ok":true...}` = 数据成功进云端了 🎉

### 3.5 去小程序验证

云开发控制台 → 数据库 → `events` 集合，应该多了一条记录。小程序下拉刷新，能看到"危险区闯入"。

**走到这里，家庭版链路就通了！**

---

## 第 4 部分：版本 B —— 接上 STM32 的真实数据

> 版本 A 跑通后，把假数据换成 STM32 串口发来的真实数据。

### 4.1 接线

| STM32 引脚 | 接到 ESP32 |
|---|---|
| TX（发送） | GPIO16（RX2） |
| RX（接收） | GPIO17（TX2） |
| GND | GND（必须共地！） |

> ESP32 用 `Serial2`（UART2）接 STM32，`Serial` 留给电脑看日志。

### 4.2 完整代码（替换版本 A 的代码）

```cpp
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// ============ 只改这 3 处 ============
const char* WIFI_SSID = "你的WiFi名";
const char* WIFI_PASS = "你的WiFi密码";
const char* CLOUD_URL = "https://替换成云函数地址";
// =====================================

WiFiClientSecure client;
int eventSeq = 0;

// ---- 串口收帧用 ----
uint8_t frame[64];
int frameLen = 0;
bool inFrame = false;

// CRC8 校验（多项式 0x07，初始 0x00）
uint8_t crc8(uint8_t *data, int len) {
  uint8_t crc = 0x00;
  for (int i = 0; i < len; i++) {
    crc ^= data[i];
    for (int j = 0; j < 8; j++) {
      if (crc & 0x80) crc = (crc << 1) ^ 0x07;
      else crc <<= 1;
    }
  }
  return crc;
}

// 字节数组转十六进制字符串，如 {0x01,0x50} -> "0150"
String bytesToHex(uint8_t *data, int len) {
  String s = "";
  const char* hex = "0123456789ABCDEF";
  for (int i = 0; i < len; i++) {
    s += hex[(data[i] >> 4) & 0x0F];
    s += hex[data[i] & 0x0F];
  }
  return s;
}

void sendEvent(int src, int type, String payloadHex, String level) {
  if (WiFi.status() != WL_CONNECTED) return;

  HTTPClient http;
  http.begin(client, CLOUD_URL);
  http.addHeader("Content-Type", "application/json");

  eventSeq++;
  String body = "{";
  body += "\"gateway_id\":\"GW-SEN-001\",";
  body += "\"event_id\":\"ESP32_" + String(eventSeq) + "\",";
  body += "\"ts\":0,";
  body += "\"src\":" + String(src) + ",";
  body += "\"type\":" + String(type) + ",";
  body += "\"payload_hex\":\"" + payloadHex + "\",";
  body += "\"level\":\"" + level + "\"";
  body += "}";

  Serial.println("发送: " + body);
  int code = http.POST(body);
  Serial.println("返回码: " + String(code) + " / " + http.getString());
  http.end();
}

// 解析一帧：[AA][55][LEN][SRC][TYPE][PLEN][PAYLOAD...][CRC]
void parseFrame(uint8_t *f) {
  int len = f[2];               // LEN = 3 + PLEN
  uint8_t *body = &f[3];        // body 从 SRC 开始
  uint8_t gotCrc = f[3 + len];
  if (crc8(body, len) != gotCrc) {
    Serial.println("CRC 校验失败，丢弃");
    return;
  }
  int src  = body[0];
  int type = body[1];
  int plen = body[2];
  uint8_t *payload = &body[3];
  String hex = bytesToHex(payload, plen);

  // 根据内容判定等级
  String level = "info";
  if (type == 1 && plen >= 1 && payload[0] == 4) level = "critical";  // 危险区闯入
  if (type == 2 && plen >= 1 && payload[0] != 4) level = "warning";    // 环境告警(非温湿度)

  Serial.print("收到STM32帧 src="); Serial.print(src);
  Serial.print(" type="); Serial.print(type);
  Serial.print(" payload="); Serial.println(hex);
  sendEvent(src, type, hex, level);
}

void setup() {
  Serial.begin(115200);   // 电脑看日志
  Serial2.begin(115200);  // 接 STM32（8N1）
  client.setInsecure();

  Serial.print("正在连接 WiFi");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi 连接成功！IP = " + WiFi.localIP().toString());
  Serial.println("等待 STM32 数据...");
}

void loop() {
  while (Serial2.available()) {
    uint8_t b = Serial2.read();
    if (!inFrame) {
      if (b == 0xAA) { frame[0] = b; frameLen = 1; inFrame = true; }
      continue;
    }
    frame[frameLen++] = b;
    if (frameLen == 2 && frame[1] != 0x55) { inFrame = false; frameLen = 0; continue; }
    if (frameLen >= 3) {
      int total = 4 + frame[2];        // 2帧头 + 1LEN + LEN + 1CRC
      if (frameLen >= total) {
        parseFrame(frame);
        inFrame = false;
        frameLen = 0;
      }
    }
  }
}
```

### 4.3 上传验证

同样点上传，打开串口监视器。STM32 发一帧（比如"危险区闯入"），串口应显示：
```
收到STM32帧 src=1 type=1 payload=04
发送: {"gateway_id":"GW-SEN-001",...,"payload_hex":"04","level":"critical"}
返回码: 200 / {"ok":true,"id":"..."}
```
去小程序看，出现"危险区闯入 / 紧急" = 真实链路打通 ✅

---

## 第 5 部分：常见报错怎么办

| 现象 | 原因 | 解决 |
|---|---|---|
| 编译报错 `WiFiClientSecure not found` | 板子型号选错 | 工具→开发板→选 **ESP32 Dev Module** |
| 看不到 COM 口 | 没装串口驱动 | 装 CH340 或 CP2102 驱动，重启 IDE |
| 一直 `Connecting......` 传不进去 | ESP32 没进烧录模式 | 上传时**按住 BOOT 键**，看到开始传再松 |
| WiFi 一直连不上 | 连了 5G WiFi / 密码错 | ESP32 只支持 **2.4G** WiFi；核对密码 |
| 返回码 400/403 | JSON 格式错 / 云函数地址不对 | 看串口打印的 JSON，对照第 6 部分字段表 |
| 返回码 -1 / 连接失败 | 云函数地址没填或错 | 先确认云函数已部署、有 HTTP 触发地址 |
| `WiFi 连接成功`但发不出去 | `CLOUD_URL` 还是占位符 | 填入真实云函数 HTTPS 地址，重新上传 |

---

## 第 6 部分：字段速查表（发出去的 JSON 必须长这样）

```json
{"gateway_id":"GW-SEN-001","event_id":"ESP32_123","ts":0,"src":1,"type":1,"payload_hex":"04","level":"critical"}
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `gateway_id` | 字符串 | 固定 `GW-SEN-001`（跟小程序绑定页一致）|
| `event_id` | 字符串 | 事件编号，`ESP32_`+序号，随便生成 |
| `ts` | 数字 | 发 `0` 即可（小程序显示用的是云函数生成的 createTime）|
| `src` | 数字 | **1=ESP32人体，2=STM32环境**（转发STM32数据时写2，别写成1）|
| `type` | 数字 | 1=人体状态 2=环境告警 3=问询 4=按键 |
| `payload_hex` | 字符串 | 十六进制**不带 0x**，如 `04`、`0150` |
| `level` | 字符串 | `info` / `warning` / `critical` |

**payload 对照：**

| 场景 | type | payload_hex | level |
|---|---|---|---|
| 无人/有人/静止/活动 | 1 | `00`/`01`/`02`/`03` | info |
| 危险区闯入 | 1 | `04` | **critical** |
| 烟雾/燃气/高温 | 2 | `01`/`02`/`03` + 数值 | warning |
| 温湿度 | 2 | `04` + 数值 | info |

---

## 第 7 部分：答辩话术

> 社区版（三层）：ESP32/STM32 → 串口 → 树莓派汇聚 → push.py 上云 → 小程序。
> 家庭版（两层）：STM32 → 串口 → ESP32 汇聚 → 直连上云 → 小程序。
> 两版**共用同一个云函数和同一套 JSON 协议**，差别只在"谁做汇聚上云"。树莓派适合多户/需要本地后台的场景，ESP32 直连适合单户低成本部署。
