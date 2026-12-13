"""串口接入层：把字节流切成完整帧（StreamDecoder），并提供两种数据源。

- MockSource     : 无硬件时模拟 ESP32/STM32 输出
- RealSerialSource: 接真硬件，打开两个 USB-TTL 串口逐块读字节
"""
import time
import random

from config import FRAME_HEADER
from protocol import build_frame, parse_frame
from mock_device import gen_frame


class StreamDecoder:
    """把字节流切成完整帧（按帧头 0xAA55 切分，兼容半包/粘包）。"""

    def __init__(self):
        self.buf = b""

    def feed(self, data: bytes):
        self.buf += data
        frames = []
        while True:
            idx = self.buf.find(FRAME_HEADER)
            if idx == -1:
                # 没找到帧头：保留末尾 (len-1) 字节，防止帧头被拆在两块之间
                keep = len(FRAME_HEADER) - 1
                self.buf = self.buf[-keep:] if len(self.buf) >= keep else self.buf
                break
            if idx > 0:
                self.buf = self.buf[idx:]  # 丢弃帧头前的垃圾字节
            if len(self.buf) < 4:
                break  # 还没拿到长度字节
            length = self.buf[2]
            total = 4 + length
            if len(self.buf) < total:
                break  # 半包，等更多数据
            frame = self.buf[:total]
            self.buf = self.buf[total:]
            parsed = parse_frame(frame)
            if parsed:
                frames.append(parsed)
            # 解析失败（CRC 错等）已跳过，继续找下一帧
        return frames


class MockSource:
    """无硬件时模拟 ESP32/STM32 串口输出，用于跑通里程碑1。"""

    def __iter__(self):
        while True:
            yield gen_frame()
            time.sleep(random.uniform(1.0, 3.0))


class RealSerialSource:
    """接真实硬件：打开两个串口，逐块读字节交给解码器。"""

    def __init__(self, ports: dict):
        import serial  # 仅在真实硬件模式下才需要 pyserial
        self.sers = {}
        for name, cfg in ports.items():
            self.sers[name] = serial.Serial(cfg["port"], cfg["baud"], timeout=1)
            print(f"[serial] 已打开 {name} -> {cfg['port']} @ {cfg['baud']}")

    def __iter__(self):
        while True:
            for s in self.sers.values():
                data = s.read(64)
                if data:
                    yield data
