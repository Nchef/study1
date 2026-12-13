# -*- coding: utf-8 -*-
"""配置模板 —— 复制为 config.py 后填入自己的值。

⚠️ 切勿把填好真实密钥的 config.py 提交到公开仓库！
   建议改为把私人配置放 config_local.py（已在 .gitignore 中）。
"""
import os  # 可选：也可以从环境变量读密钥，更安全的做法

# ============ 串口（串口直连路径预留，接真实硬件时用）============
# Pi 上接 ESP32 的 USB-TTL 通常映射为 ttyUSB0
# 注意：此路径需先在 ESP32 固件实现 AA55 帧发送端（当前尚未实现）；
#       STM32 在家庭版中不直连树莓派，故此处只保留 esp32。
#       云端汇聚展示路径（community_cloud.py）不走串口，无需此配置。
SERIAL = {
    "esp32": {"port": "/dev/ttyUSB0", "baud": 115200},
}

# ============ 帧协议与本地存储 ============
FRAME_HEADER = b"\xAA\x55"   # 帧头（与队友约定，勿随便改）
DB_PATH = "gateway.db"       # SQLite 离线缓存文件

# ============ Web 看板 ============
WEB_HOST = "0.0.0.0"
WEB_PORT = 5000
COMMUNITY_PORT = 5001        # 村委大屏端口

# ============ 网关身份 ============
GATEWAY_ID = "GW-001"        # 本网关编号，多设备区分

# ============ 云推送（push.py / push_tcb.py 需要）============
# 推送模式："tcb" = 微信云开发服务端直写（推荐）；"http" = POST 到自建云函数
PUSH_MODE = "tcb"
PUSH_INTERVAL = 10           # 推送轮询周期（秒）

# HTTP 模式专用
CLOUD_URL = "https://你的云函数地址/api/events"
CLOUD_API_KEY = "你的API密钥"

# 微信云开发直写专用（AppSecret 相当于密码，务必妥善保管）
WX_APPID = "你的AppID"
WX_APPSECRET = "你的AppSecret"
CLOUD_ENV_ID = "你的云环境ID"
CLOUD_COLLECTION = "events"  # 云数据库集合名
