"""自测脚本：验证「树莓派 → 微信云数据库 → 小程序」整条链路。

运行：python3 selftest_tcb.py
会真实写入一条测试数据到 events 集合，然后你去小程序刷新即可看到。
"""
import json
import time
from config import GATEWAY_ID
import push_tcb


def main():
    print("=" * 56)
    print("微信云开发服务端 API 直写自测")
    print("=" * 56)

    print("\n[1/3] 换取 access_token ...")
    try:
        token = push_tcb.get_access_token(force=True)
        print(f"      ✅ 成功（token 前 12 位：{token[:12]}...）")
    except Exception as e:
        print(f"      ❌ 失败：{e}")
        print("      请检查 config.py 里 WX_APPID / WX_APPSECRET 是否填对")
        return

    print("\n[2/3] 写入一条测试事件到云数据库 events ...")
    event = {
        "gateway_id": GATEWAY_ID,
        "src": 1,
        "type": 1,
        "payload_hex": "04",   # 04 = 危险区闯入
        "level": "critical",
    }
    print(f"      数据：{json.dumps(event, ensure_ascii=False)}")
    try:
        result = push_tcb.add_event(event)
        print(f"      ✅ 成功：{json.dumps(result, ensure_ascii=False)}")
    except Exception as e:
        print(f"      ❌ 失败：{e}")
        return

    print("\n[3/3] 完成！")
    print("      现在打开微信小程序 → 实时状态页 → 下拉刷新")
    print("      应看到「危险区闯入 / 紧急」，时间就是刚刚。")
    print("=" * 56)


if __name__ == "__main__":
    main()
