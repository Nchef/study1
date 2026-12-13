"""串口帧协议：组帧 / 解帧 / CRC8 校验。

帧格式（串口直连路径 AA55 二进制帧协议，设计预留；当前感知层固件直连云、尚未实现本协议发送端；云端汇聚展示路径 community_cloud.py 不走本协议）：
    [0xAA][0x55] | LEN | SRC | TYPE | PLEN | PAYLOAD... | CRC8
  - 帧头  : 固定 0xAA 0x55
  - LEN   : 后面 body 的总字节数 (= 3 + len(payload))
  - SRC   : 来源 1=ESP32, 2=STM32
  - TYPE  : 消息类型（见 protocol_doc.md）
  - PLEN  : payload 长度
  - PAYLOAD: 业务数据
  - CRC8  : 对 body 做 CRC8 校验
"""
from config import FRAME_HEADER


def crc8(data: bytes) -> int:
    crc = 0x00
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 0x80:
                crc = ((crc << 1) ^ 0x07) & 0xFF
            else:
                crc = (crc << 1) & 0xFF
    return crc


def build_frame(src: int, type_: int, payload: bytes) -> bytes:
    body = bytes([src, type_, len(payload)]) + payload
    return FRAME_HEADER + bytes([len(body)]) + body + bytes([crc8(body)])


def parse_frame(raw: bytes):
    """解析完整一帧；非法（帧头错 / 长度错 / CRC 错）返回 None。"""
    if len(raw) < 4:
        return None
    if raw[0:2] != FRAME_HEADER:
        return None
    length = raw[2]
    if len(raw) != 4 + length:
        return None
    body = raw[3:3 + length]
    crc_recv = raw[3 + length]
    if crc8(body) != crc_recv:
        return None
    src = body[0]
    type_ = body[1]
    plen = body[2]
    payload = body[3:3 + plen]
    return {"src": src, "type": type_, "payload": payload, "raw": raw}
