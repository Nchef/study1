"""村委社区大屏 - 云数据库查询层。

作用：树莓派从微信云数据库读回【所有户】的数据，聚合出每户最新状态，
      供村委监控大屏集中展示。断网时用本地 SQLite 缓存兜底。

数据流：
    各户 ESP32 → 各自 WiFi → 云数据库 events（按 gateway_id 分户）
    村委树莓派 → 本模块读云端 → 按户聚合 → 大屏显示 → 值班人员上门救援

关键点：树莓派只需要能上网，不需要和各户在同一个局域网 —— 各户 WiFi 不同完全无碍。

只用 Python 标准库，树莓派无需 pip 安装任何依赖。
"""
import json
import time
import urllib.request

from config import CLOUD_ENV_ID, CLOUD_COLLECTION, GATEWAY_ID
from push_tcb import get_access_token
from decision import HUMAN_STATUS, ENV_ALARM
import store

# 户名备注表：gateway_id → 显示名（可在 config 或这里按实际改）
GATEWAY_NAMES = {
    "GW-SEN-001": "示例户 · 独居老人",
    "GW-001": "1号户 · 张奶奶家",
    "GW-002": "2号户 · 李爷爷家",
    "GW-003": "3号户 · 留守儿童家",
    "GW-004": "4号户 · 王大爷家",
}

# 级别权重：用于判断每户当前最严重的状态
# 新固件(客厅端v2)用 warn / fault，旧固件用 warning —— 这里都认，避免告警显示成"正常"
LEVEL_WEIGHT = {"info": 0, "warning": 1, "warn": 1, "fault": 1, "critical": 2}


def normalize_level(lvl):
    """把新固件的 warn / fault 归一到前端认识的三档。fault 归警告（大屏无故障色）。"""
    return {"warn": "warning", "fault": "warning"}.get(lvl, lvl)


# 新固件(客厅端v2)人体码表：04 是摔倒、06 才是危险区、05 小动物、FF 离线
# 旧固件码表在 decision.HUMAN_STATUS（04=危险区闯入），靠有没有 event_msg 区分新旧
HUMAN_STATUS_V2 = {
    0x00: "无人", 0x02: "静止", 0x03: "活动", 0x04: "疑似摔倒",
    0x05: "小动物", 0x06: "危险区闯入", 0xFF: "离线",
}
ENV_ALARM_V2 = {0xA0: "环境解除", 0xA1: "烟雾", 0xA2: "燃气", 0xA3: "高温"}

# 本地缓存文件（断网兜底）：保存最近一次成功拉取的云端聚合结果
CACHE_FILE = "community_cache.json"

# ===== 单户演示开关 =====
# True  = 大屏只显示真 ESP 那一户（当前答辩用这个，只有一块板子）
# False = 大屏显示全部户（多户汇聚版，以后有多块板子时改回 False 即可）
ONLY_MY_HOUSEHOLD = True


def _query_cloud(limit=200):
    """调微信 tcb/databasequery 拉取最近的 event 记录，返回原始事件 dict 列表。

    失败抛异常，由上层决定是否用缓存兜底。
    """
    token = get_access_token()
    query = (
        f'db.collection("{CLOUD_COLLECTION}")'
        f'.orderBy("createTime", "desc").limit({limit}).get()'
    )
    body = json.dumps(
        {"env": CLOUD_ENV_ID, "query": query}, ensure_ascii=False
    ).encode("utf-8")
    req = urllib.request.Request(
        f"https://api.weixin.qq.com/tcb/databasequery?access_token={token}",
        data=body,
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=15) as resp:
        result = json.loads(resp.read().decode("utf-8"))

    errcode = result.get("errcode")
    if errcode == 0:
        events = []
        for item in result.get("data", []):
            try:
                d = json.loads(item) if isinstance(item, str) else item
            except Exception:
                continue
            # createTime 云端返回 {"$date": 毫秒时间戳}
            ct = d.get("createTime")
            if isinstance(ct, dict) and "$date" in ct:
                d["ts_ms"] = ct["$date"]
            elif isinstance(ct, (int, float)):
                d["ts_ms"] = ct
            else:
                # 无时间戳的脏数据给 0，绝不能用"当前时间"——否则旧脏数据会冒充最新
                d["ts_ms"] = 0
            # 过滤未来时间戳的脏数据（比当前时间晚 5 分钟以上不可能是真上报）
            if d["ts_ms"] > int(time.time() * 1000) + 5 * 60 * 1000:
                continue
            events.append(d)
        return events

    # token 过期 → 强制刷新重试一次
    if errcode in (40014, 42001):
        get_access_token(force=True)
        return _query_cloud(limit=limit)
    raise RuntimeError(
        f"查询云数据库失败：errcode={errcode} errmsg={result.get('errmsg')}"
    )


def decode_payload(type_, hexstr, event_msg=None, src=None):
    """把载荷解码成中文可读文本，兼容旧固件与新固件(客厅端v2)。

    优先级：
      1) 新固件每条都带 event_msg（如"儿童危险区域闯入"），直接用它最准，
         彻底避开 04=摔倒 / 06=危险区 这类同码不同义的坑；
      2) 没有 event_msg（旧固件/本地兜底数据）时，按 type 和 src 用旧码表解。
    """
    # 新固件自带中文文案，原样显示（心跳的"设备心跳"除外，交给调用方处理）
    if event_msg and event_msg != "设备心跳":
        return event_msg
    try:
        data = bytes.fromhex(hexstr or "")
    except Exception:
        return hexstr or "—"

    # 能走到这里的都是没有 event_msg 的旧数据（新固件每条都带中文文案，已在上面返回），
    # 所以一律按旧码表解：04=危险区闯入、01烟02气03湿04温湿。
    # 若误用新表，会把旧数据的 04 解成"摔倒"，故这里坚决只用旧表。
    if type_ == 0x01:
        code = data[0] if data else 0
        return HUMAN_STATUS.get(code, "异常数据" if code else "无人")

    if type_ == 0x02:
        if not data or all(b == 0 for b in data):
            return "正常"
        b0 = data[0]
        name = ENV_ALARM.get(b0, "未知")
        return f"{name} {data[1]}" if len(data) >= 2 else name

    if type_ == 0x03:
        return "问询/故障"   # 旧=问询，新=故障汇总，具体看 event_msg
    if type_ == 0x04:
        return "按键确认"
    if type_ == 0x05:
        return "配置变更"
    return hexstr or "—"


def aggregate(events):
    """把所有户的原始事件聚合成「每户一个卡片」的结构。

    返回按严重程度+最新时间排序的户列表。每户含：
      gateway_id, name, human, human_level, env, env_level,
      level(该户最高级别), last_ts(毫秒), total(事件数)
    """
    households = {}
    for e in events:
        gid = e.get("gateway_id") or "未知户"
        h = households.setdefault(gid, {
            "gateway_id": gid,
            "name": GATEWAY_NAMES.get(gid, gid),
            "human": "—", "human_level": "info", "human_ts": 0,
            "env": "—", "env_level": "info", "env_ts": 0,
            "level": "info", "last_ts": 0, "total": 0, "crit_history": 0,
        })
        h["total"] += 1
        ts = e.get("ts_ms", 0)
        lvl = normalize_level(e.get("level", "info"))
        if ts > h["last_ts"]:
            h["last_ts"] = ts
        # 历史紧急次数（用于统计，不影响当前标红）
        if lvl == "critical":
            h["crit_history"] += 1
        type_ = e.get("type")
        src = e.get("src")
        # 心跳(src=0,type=4)只刷新 last_ts 表示设备在线，绝不更新人体/环境状态，
        # 否则摔倒状态下心跳每 60s 带一次 04，会反复冲掉真实状态
        if src == 0 and type_ == 4:
            continue
        text = decode_payload(type_, e.get("payload_hex"),
                              e.get("event_msg"), src)
        if src == 1 and ts >= h["human_ts"]:      # 人体（ESP32）最新一条
            h["human"] = text
            h["human_level"] = lvl
            h["human_ts"] = ts
        elif src == 2 and ts >= h["env_ts"]:      # 环境（STM32）最新一条
            h["env"] = text
            h["env_level"] = lvl
            h["env_ts"] = ts

    # 当前级别 = 最新人体状态与最新环境状态里较高的那个（反映"此刻"，不用历史）
    for h in households.values():
        cur = max(LEVEL_WEIGHT.get(h["human_level"], 0),
                  LEVEL_WEIGHT.get(h["env_level"], 0))
        h["level"] = {0: "info", 1: "warning", 2: "critical"}[cur]

    result = sorted(
        households.values(),
        key=lambda x: (LEVEL_WEIGHT.get(x["level"], 0), x["last_ts"]),
        reverse=True,
    )
    return result


def _fallback_from_local():
    """断网兜底：用本地 SQLite 的最近事件，伪装成本网关一户。"""
    rows = store.get_recent(50)
    events = []
    for r in rows:
        _id, ts, src, type_, payload, level = r
        events.append({
            "gateway_id": GATEWAY_ID,
            "src": src, "type": type_, "payload_hex": payload,
            "level": level, "ts_ms": int(ts * 1000),
        })
    return aggregate(events)


def _save_cache(households):
    try:
        with open(CACHE_FILE, "w", encoding="utf-8") as f:
            json.dump({"ts": time.time(), "households": households}, f,
                      ensure_ascii=False)
    except Exception:
        pass


def _load_cache():
    try:
        with open(CACHE_FILE, "r", encoding="utf-8") as f:
            return json.load(f).get("households", [])
    except Exception:
        return []


def get_community(cache_on_error=True):
    """大屏数据总入口：拉云端 → 聚合 → 返回。

    返回 dict:
      ok          : 是否云端实时数据（False=兜底缓存/本地）
      source      : 'cloud' / 'cache' / 'local'
      households  : 每户卡片列表
      updated_at  : 拉取时间（秒）
      total/crit/warn : 汇总统计
    """
    source = "cloud"
    ok = True
    try:
        events = _query_cloud(limit=1000)
        households = aggregate(events)
        if not households:
            raise RuntimeError("云端暂无数据")
        _save_cache(households)
    except Exception as e:
        ok = False
        cached = _load_cache()
        if cached:
            households = cached
            source = "cache"
        else:
            households = _fallback_from_local()
            source = "local"
        print(f"[大屏] 云端读取失败，改用{source}兜底：{e}")

    # 单户演示：只保留自己这一户（真 ESP 上报的 GATEWAY_ID）
    if ONLY_MY_HOUSEHOLD:
        households = [h for h in households if h["gateway_id"] == GATEWAY_ID]
        if not households:
            # 云端还没这一户的数据时，造一张空卡，保证大屏不白屏
            households = [{
                "gateway_id": GATEWAY_ID,
                "name": GATEWAY_NAMES.get(GATEWAY_ID, GATEWAY_ID),
                "human": "—", "human_level": "info", "human_ts": 0,
                "env": "—", "env_level": "info", "env_ts": 0,
                "level": "info", "last_ts": 0, "total": 0, "crit_history": 0,
            }]

    crit = sum(1 for h in households if h["level"] == "critical")
    warn = sum(1 for h in households if h["level"] == "warning")
    return {
        "ok": ok,
        "source": source,
        "households": households,
        "updated_at": time.time(),
        "total": len(households),
        "critical": crit,
        "warning": warn,
    }


if __name__ == "__main__":
    store.init_db()
    data = get_community()
    print(f"来源: {data['source']}  时间: {time.strftime('%H:%M:%S', time.localtime(data['updated_at']))}")
    print(f"总户数: {data['total']}  紧急: {data['critical']}  警告: {data['warning']}")
    for h in data["households"]:
        print(f"  [{h['level']:8}] {h['name']:20} 人体={h['human']:8} 环境={h['env']:10} 事件数={h['total']}")
