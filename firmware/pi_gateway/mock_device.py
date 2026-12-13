"""模拟设备：在没有 ESP32/STM32 实物时，随机产生合法串口帧。

里程碑1 用来自验整条链路（串口读取 -> 解析 -> 存储 -> 看板）。
接上真硬件后，把这个模块换成 RealSerialSource 即可。
"""
import random

from protocol import build_frame

# 人体状态枚举（ESP32, TYPE=0x01）
HUMAN = {0x00: "无人", 0x01: "有人", 0x02: "静止", 0x03: "活动", 0x04: "危险区闯入"}
# 环境告警枚举（TYPE=0x02 的 payload 第1字节，对齐 STM32 实际传感器：烟雾/燃气/高温/温湿度）
ENV = {0x01: "烟雾", 0x02: "燃气", 0x03: "高温", 0x04: "温湿度"}


def gen_frame() -> bytes:
    """随机生成一帧，模拟某个终端上报。"""
    if random.random() < 0.6:
        src, type_ = 1, 0x01
        payload = bytes([random.choice([0x00, 0x01, 0x02, 0x03, 0x04])])
    else:
        src, type_ = 2, 0x02
        payload = bytes([random.choice([0x01, 0x02, 0x03, 0x04]), random.randint(0, 100)])
    return build_frame(src, type_, payload)
