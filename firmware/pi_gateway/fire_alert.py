"""答辩演示：一键触发紧急告警 / 恢复正常状态。

原理：往云数据库 events 写一条最新的【1号户】人体事件，
      村委大屏每 5 秒从云端读回，检测到新的 critical 就会红闪 + 蜂鸣。

用法：
    python3 fire_alert.py alert     # 触发紧急（危险区闯入）
    python3 fire_alert.py normal    # 恢复正常（有人、环境正常）
"""
import sys
import time
from seed_community import add_event_for

GW = "GW-001"  # 1号户 · 张奶奶家


def trigger_alert():
    """写一条『危险区闯入』紧急事件。"""
    add_event_for(GW, 1, 0x01, "04", "critical")
    print(f"  已触发：{GW} 危险区闯入（紧急）")
    print("  请看村委大屏，最多等 5 秒会自动刷新")
    print("  提示：要先点过大屏右上角『开启声音』按钮，蜂鸣才会响")


def restore():
    """写一条正常事件覆盖，让该户恢复 info。"""
    add_event_for(GW, 1, 0x01, "01", "info")      # 人体：有人
    time.sleep(0.2)
    add_event_for(GW, 2, 0x02, "0000", "info")    # 环境：全正常
    print(f"  已恢复：{GW} 有人 / 环境正常")


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "alert":
        trigger_alert()
    elif cmd == "normal":
        restore()
    else:
        print("用法：python3 fire_alert.py alert | normal")
