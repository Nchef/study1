"""里程碑1 自测：不依赖 Flask/pyserial，纯标准库验证核心链路。

验证点：
  1) 整帧直喂 -> 解析 -> 落库
  2) 半包/粘包：把一帧拆成随机碎片也能重组
  3) CRC 篡改的帧必须被丢弃
"""
import random

from protocol import build_frame, parse_frame
from serial_io import StreamDecoder
from store import init_db, insert_event, get_recent
from decision import decide
from mock_device import gen_frame

print("=== 里程碑1 自测 ===")
init_db()
dec = StreamDecoder()

# 1) 整帧直喂 + 存储
print("-- 整帧解析 + 存储 --")
for _ in range(6):
    for ev in dec.feed(gen_frame()):
        insert_event(ev["src"], ev["type"], ev["payload"], decide(ev))

# 2) 半包 / 粘包容错
print("-- 半包/粘包容错 --")
frame = gen_frame()
chunks, i = [], 0
while i < len(frame):
    step = random.randint(1, 3)
    chunks.append(frame[i:i + step])
    i += step
recovered = []
for c in chunks:
    recovered += dec.feed(c)
assert len(recovered) == 1, f"粘包拆分失败: {recovered}"
assert parse_frame(recovered[0]["raw"]) is not None
print("半包重组成功，恢复帧:", recovered[0])

# 3) CRC 校验失败应被丢弃
bad = bytearray(gen_frame())
bad[-1] ^= 0xFF
assert parse_frame(bytes(bad)) is None, "CRC 校验未生效"
print("CRC 校验生效（篡改帧被拒）")

print("-- 最近记录 --")
for r in get_recent(8):
    print(r)
print("ALL OK")
