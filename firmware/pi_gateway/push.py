"""推送层：把本地事件上报到云平台（家属/村管小程序后台）。

设计要点（对应申报书"上报-存储-展示-推送"闭环 + 网络容灾）：
- 事件先落本地 SQLite（store 层，离线缓存≥72h），本模块负责"把未推送的发出去"。
- 离线队列 = events 表里 pushed=0 的记录；断网时持续堆积，网络恢复后自动补传。
- 推送成功才置 pushed=1；任一条失败则暂停本轮，下一周期重试 —— 即"断网重传"。
- 推送目标由 config.CLOUD_URL 指定（队友的云平台/云函数地址）。
"""
import json
import time
import urllib.request
import urllib.error

from config import CLOUD_URL, GATEWAY_ID, CLOUD_API_KEY, PUSH_MODE
from store import get_unpushed, mark_pushed
import push_tcb


def format_event(row):
    """把 store 的一行 (id,ts,src,type,payload,level) 转成云上 JSON 字典。"""
    _id, ts, src, _type, payload_hex, level = row
    return {
        "gateway_id": GATEWAY_ID,   # 哪台网关上报（多设备区分）
        "event_id": _id,           # 本地事件ID
        "ts": ts,                  # 事件时间戳（秒）
        "src": src,                # 1=ESP32 2=STM32
        "type": _type,             # 1=人体状态 2=环境告警 3=问询 4=按键
        "payload_hex": payload_hex, # 原始载荷（十六进制）
        "level": level,            # info/warning/critical
    }


def post_to_cloud(event: dict, url: str = None, timeout: int = 5):
    """把单条事件 POST 到云平台。失败抛异常，由调用方决定重试。"""
    url = url or CLOUD_URL
    data = json.dumps(event).encode("utf-8")
    headers = {"Content-Type": "application/json"}
    if CLOUD_API_KEY:
        headers["X-Api-Key"] = CLOUD_API_KEY
    req = urllib.request.Request(url, data=data, headers=headers, method="POST")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status


def format_for_mode(row):
    """按当前推送模式生成事件负载。"""
    if PUSH_MODE == "tcb":
        return push_tcb.format_event_tcb(row)
    return format_event(row)


def send_one(event: dict, url: str = None):
    """按当前推送模式发出单条事件。"""
    if PUSH_MODE == "tcb":
        push_tcb.add_event(event)
    else:
        post_to_cloud(event, url)


def flush_once(url: str = None, limit: int = 200):
    """把当前所有未推送事件发出去。返回 (成功数, 推送后剩余待推送数)。

    任一条失败则停止本轮（保留后续队列），下一周期再试 —— 实现断网重传。
    """
    unpushed = get_unpushed(limit)
    sent = 0
    for row in unpushed:
        ev = format_for_mode(row)
        try:
            send_one(ev, url)
            mark_pushed(row[0])
            sent += 1
        except Exception as e:
            print(f"[推送] 上报失败，暂停本轮：{e}")
            break
    return sent, len(unpushed) - sent


class CloudPusher:
    """后台推送器：定时把未推送事件 flush 出去（放在后台线程里运行）。"""

    def __init__(self, interval: float = None, url: str = None):
        from config import PUSH_INTERVAL
        self.interval = interval if interval is not None else PUSH_INTERVAL
        self.url = url
        self._stop = False

    def run(self):
        """阻塞运行循环（应在后台线程中调用）。"""
        while not self._stop:
            try:
                sent, remaining = flush_once(self.url)
                if sent:
                    print(f"[推送] 本次上报 {sent} 条，剩余待推送 {remaining}")
            except Exception as e:
                print(f"[推送] 周期异常：{e}")
            # 分段睡眠，便于及时退出
            for _ in range(int(self.interval)):
                if self._stop:
                    break
                time.sleep(1)

    def stop(self):
        self._stop = True
