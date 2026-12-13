# 树莓派边缘网关 - 配置
# 串口（接队友实物板时用；Pi 400 上两个 USB-TTL 通常映射到 /dev/ttyUSB0 / /dev/ttyUSB1）
SERIAL = {
    "esp32": {"port": "/dev/ttyUSB0", "baud": 115200},
    "stm32": {"port": "/dev/ttyUSB1", "baud": 115200},
}

# 帧格式常量
FRAME_HEADER = b"\xAA\x55"   # 帧头
DB_PATH = "gateway.db"       # SQLite 文件（天然离线缓存）
WEB_HOST = "0.0.0.0"
WEB_PORT = 5000
