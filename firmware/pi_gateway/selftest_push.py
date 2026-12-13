"""推送层自测：不依赖 Flask/pyserial/真实云，纯标准库验证推送闭环。

验证点：
  1) 启动本地模拟云 -> 写入事件 -> flush_once -> 模拟云应收到
  2) 模拟"断网"（云不可达）-> 事件保留在本地队列（离线缓存）
  3) 网络恢复 -> 再 flush -> 自动补传成功
"""
import sys
import os
import time
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import config
config.DB_PATH = tempfile.mktemp(suffix=".db")
config.CLOUD_URL = "http://127.0.0.1:9100/api/events"
config.GATEWAY_ID = "GW-TEST-001"

import store
from mock_cloud import start_mock, RECEIVED
import push

print("=== 推送层自测 ===")
store.init_db()
start_mock(9100)
time.sleep(0.3)

# 1) 正常推送
print("-- 正常推送 --")
store.insert_event(1, 1, b"\x04", "critical")
store.insert_event(2, 2, b"\x02\x46", "warning")
store.insert_event(1, 1, b"\x01", "info")
sent, total = push.flush_once()
print(f"  第1次 flush: sent={sent}, 待推送={total}, 云收到={len(RECEIVED)}")
assert sent == 3 and total == 0 and len(RECEIVED) == 3, "正常推送应 3 条全成功"
print("  PASS: 正常推送 3 条到云")

# 2) 模拟断网：直接让上报函数抛异常（与真实网络拒绝等价，且确定可靠）
print("-- 断网（云不可达）--")
_orig_post = push.post_to_cloud


def _fail_post(*a, **k):
    raise ConnectionError("simulated offline")


push.post_to_cloud = _fail_post
store.insert_event(1, 1, b"\x03", "info")  # 新事件应堆积
sent2, total2 = push.flush_once()
push.post_to_cloud = _orig_post
print(f"  断网 flush: sent={sent2}, 待推送={total2}")
assert sent2 == 0 and total2 >= 1, "断网时应为 0 成功且保留队列"
print("  PASS: 断网时事件留在本地队列（离线缓存）")

# 3) 网络恢复：换回真实模拟云
print("-- 恢复（云重新可达）--")
sent3, total3 = push.flush_once()
print(f"  恢复 flush: sent={sent3}, 待推送={total3}, 云收到={len(RECEIVED)}")
assert sent3 >= 1 and total3 == 0 and len(RECEIVED) == 4, "恢复后应自动补传成功"
print("  PASS: 网络恢复后自动补传")

os.remove(config.DB_PATH)
print("\nALL PUSH OK")
