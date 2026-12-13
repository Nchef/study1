# 乡村"一老一小"无感居家安全监护装置 · 客厅端网关 v2

> 本文件夹是**客厅端 ESP32 网关**的规范工程目录，与厨房端 `KitchenGuard`（STM32）并列。
> 主代码为单文件 `LivingroomGuard_v2/LivingroomGuard_v2.ino`，Arduino IDE 直接打开即可编译上传。

---

## 一、这是什么

客厅端是整个装置的"大脑"，负责三件事：

1. **毫米波雷达人体监测**：用 HLK-LD2410 检测有人/无人/移动/静止，识别疑似摔倒。
2. **厨房环境接入**：收 STM32 厨房端发来的 `$ENV` 帧，烟雾/燃气/高温/温湿度一起上云。
3. **语音 + 蜂鸣器报警 + 数据上云**：JQ6500 语音播报、蜂鸣器节拍报警、微信小程序联动。

## 二、平台与依赖

| 项 | 内容 |
|---|---|
| 主控 | ESP32-WROOM-32（Arduino 环境） |
| 雷达 | HLK-LD2410（毫米波，串口） |
| 语音 | JQ6500 模块（串口指令播放） |
| 依赖库 | 只需 `MyLD2410`；其余为 ESP32 板级包自带，无需第三方软串口库 |
| 板级包 | ESP32（arduino-esp32） |

## 三、文件结构

```
LivingroomGuard_v2/
├── LivingroomGuard_v2/
│   └── LivingroomGuard_v2.ino   ← 主代码（单文件，Arduino 直接打开）
├── README.md                    ← 本文件：工程总览
├── 引脚接线表.md                 ← 客厅端全部引脚分配与接线
└── 现场标定说明.md               ← 摔倒阈值等现场参数的实测标定方法
```

## 四、引脚速查（详见「引脚接线表.md」）

| 引脚 | 功能 |
|---|---|
| GPIO4 | 蜂鸣器（高电平响） |
| GPIO5 | 安全确认/告警解除按键（按下=低） |
| GPIO16/17 | 雷达 LD2410（RX=16 / TX=17） |
| GPIO18 | 收 STM32 厨房端 $ENV 帧（UART1 RX） |
| GPIO25 | 发 JQ6500 指令（UART1 TX，与上行同路 UART） |
| GPIO26 | 保留（JQ6500 只发不收，此脚不接） |

## 五、云端配置（需按你的环境改）

代码第 2 区块「云端配置」里，这几项改成你自己的：

```cpp
const char* WIFI_SSID   = "你的WiFi名";       // WiFi 名
const char* WIFI_PASS   = "你的WiFi密码";   // WiFi 密码
const char* APPID       = "...";        // 微信云开发 AppID
const char* APPSECRET   = "...";        // AppSecret
const char* ENV_ID      = "...";        // 云开发环境 ID
const char* GATEWAY_ID  = "GW-SEN-001"; // 设备唯一 ID
```

## 六、事件编码约定（给小程序端对齐）

代码头部有完整的事件编码说明，小程序端照着对齐即可：

- `payload_hex`：`00` 无人、`02` 有人静止、`03` 有人运动、`04` 疑似摔倒、`05` 疑似小动物、`06` 危险区闯入、`FF` 离线
- `type=4` 心跳：小程序收到后刷新 `lastSeen`，超过 90s 无心跳 → 显示"设备离线"
- 字段只增不改，旧代码不会崩

## 七、快速上手

1. Arduino IDE 打开 `LivingroomGuard_v2/LivingroomGuard_v2.ino`
2. 改云端配置（WiFi / AppID / AppSecret / ENV_ID）
3. 选好板型 `ESP32 Dev Module`，串口选对，上传
4. 串口监视器 115200 波特率看日志
5. 首次部署前，先按「现场标定说明.md」标定摔倒阈值

## 八、版本历史

- **v2.1**（本版）：修复厨房端联调协议 bug —— STM32 校验和十六进制转换（`'0'+n` 会把 A~F 错发成 `:;<=>?`，导致 ESP32 判帧无效丢弃）+ ESP32 端 `nibbleVal` 字符边界（`'?'`→`'9'`）
- **v2**：老人/儿童双模式 + 危险区 + 雷达可信度精进 + 故障自检 + 厨房端接入 + UART1 复用 + 摔倒判据优化（借鉴 mmfall 判据框架，加距离突降速度前提 + 滑动平均去抖）
- **v1**（旧版 `LivingroomGuard`）：单模式基础看护 + 厨房端串联
