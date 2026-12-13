# 树莓派边缘网关 - 配置
# 串口（社区版预留；当前感知层固件直连云、STM32 只接 ESP32，尚未实现 AA55 帧发送端）
# Pi 400 上接 ESP32 的 USB-TTL 通常映射到 /dev/ttyUSB0
SERIAL = {
    "esp32": {"port": "/dev/ttyUSB0", "baud": 115200},
    # "stm32": 预留位：当前架构 STM32 不直连树莓派（家庭版中 STM32 只接 ESP32）
}

# 帧格式常量
FRAME_HEADER = b"\xAA\x55"   # 帧头
DB_PATH = "gateway.db"       # SQLite 文件（天然离线缓存）
WEB_HOST = "0.0.0.0"
WEB_PORT = 5000
