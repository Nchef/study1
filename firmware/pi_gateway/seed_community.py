"""演示用：往云数据库写入【多户】模拟事件，让村委大屏显示多户汇聚效果。

⚠️ 仅用于答辩演示！会往真实云数据库 events 集合写入带不同 gateway_id 的假数据。
   正式使用时删掉这些演示户即可（在云开发控制台按 gateway_id 删除）。

用法：
    python3 seed_community.py          # 写入预设的多户演示数据
    python3 seed_community.py --clear  # （需手动在控制台删，见说明）

每户发 3 条：一条最新人体状态 + 一条最新环境状态 + 若干历史，
让大屏能看到「独居老人/留守儿童」等不同户，以及紧急/警告/正常三种级别。
"""
import time
from push_tcb import add_event

# (gateway_id, 人体payload, 人体level, 环境payload, 环境level)
# payload 对照：人体 00无人 01有人 02静止 03活动 04危险区闯入
#              环境 01烟雾 02燃气 03湿度 04温湿（第2字节=数值）
DEMO_HOUSEHOLDS = [
    ("GW-001", "04", "critical", "0102", "warning"),   # 独居老人：闯入+烟雾 → 紧急
    ("GW-002", "03", "info",     "0000", "info"),      # 留守儿童：活动，环境正常
    ("GW-003", "02", "info",     "0305", "warning"),   # 老人：静止+湿度 → 警告
    ("GW-004", "01", "info",     "0000", "info"),      # 有人，正常
]

# add_event 的 gateway_id 来自 config 固定值，这里直接拼 query 覆盖它
from config import CLOUD_ENV_ID, CLOUD_COLLECTION
from push_tcb import get_access_token, build_query
import json
import urllib.request


def add_event_for(gateway_id, src, type_, payload_hex, level):
    """与 push_tcb.add_event 相同，但可指定 gateway_id（演示多户用）。"""
    token = get_access_token()
    event = {
        "gateway_id": gateway_id,
        "src": src, "type": type_,
        "payload_hex": payload_hex, "level": level,
    }
    body = json.dumps(
        {"env": CLOUD_ENV_ID, "query": build_query(event)},
        ensure_ascii=False,
    ).encode("utf-8")
    req = urllib.request.Request(
        f"https://api.weixin.qq.com/tcb/databaseadd?access_token={token}",
        data=body, headers={"Content-Type": "application/json"}, method="POST",
    )
    with urllib.request.urlopen(req, timeout=15) as resp:
        result = json.loads(resp.read().decode("utf-8"))
    if result.get("errcode") != 0:
        raise RuntimeError(f"写入失败 {gateway_id}: {result}")
    return result


def main():
    print("=" * 56)
    print("写入多户演示数据（仅答辩演示用）")
    print("=" * 56)
    count = 0
    for gid, human, hlevel, env, elevel in DEMO_HOUSEHOLDS:
        # 环境（先写，时间稍早）
        add_event_for(gid, 2, 0x02, env, elevel)
        count += 1
        time.sleep(0.2)
        # 人体（后写，成为最新状态）
        add_event_for(gid, 1, 0x01, human, hlevel)
        count += 1
        print(f"  ✅ {gid}: 人体={human}({hlevel}) 环境={env}({elevel})")
        time.sleep(0.2)
    print(f"\n共写入 {count} 条。现在刷新村委大屏即可看到多户。")


if __name__ == "__main__":
    main()
