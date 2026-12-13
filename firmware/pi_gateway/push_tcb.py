"""推送层（微信云开发服务端 API 直写版）。

解决个人主体小程序拿不到「云函数 HTTP 触发地址」的问题：
    树莓派拿 AppID + AppSecret 换 access_token
        → 调微信官方 tcb/databaseadd 接口
        → 数据直接写进云数据库 events 集合
        → 小程序实时状态 / 告警记录页读取展示

与云函数 receiveEvent 写的是同一张表、同样字段，小程序端零改动。
只用 Python 标准库，树莓派无需 pip 安装任何依赖。

断网重传：任一条写入失败就抛异常，由 push.py 的 flush_once 暂停本轮，
下一周期自动重试；已成功的条目才会被标记 pushed=1。
"""
import json
import time
import urllib.request
import urllib.error

from config import (
    WX_APPID, WX_APPSECRET, CLOUD_ENV_ID, CLOUD_COLLECTION, GATEWAY_ID,
)

# access_token 缓存（官方有效期 7200 秒，提前 5 分钟刷新，避免频繁换取）
_token_cache = {"value": None, "expire_at": 0.0}


def get_access_token(force=False):
    """用 AppID + AppSecret 换取小程序 access_token，带缓存。"""
    now = time.time()
    if not force and _token_cache["value"] and now < _token_cache["expire_at"]:
        return _token_cache["value"]

    url = (
        "https://api.weixin.qq.com/cgi-bin/token"
        "?grant_type=client_credential"
        f"&appid={WX_APPID}&secret={WX_APPSECRET}"
    )
    try:
        with urllib.request.urlopen(url, timeout=10) as resp:
            data = json.loads(resp.read().decode("utf-8"))
    except Exception as e:
        raise RuntimeError(f"获取 access_token 网络失败：{e}") from e

    token = data.get("access_token")
    if not token:
        raise RuntimeError(
            f"获取 access_token 失败：errcode={data.get('errcode')} "
            f"errmsg={data.get('errmsg')}（检查 AppID/AppSecret 是否填对）"
        )
    _token_cache["value"] = token
    _token_cache["expire_at"] = now + int(data.get("expires_in", 7200)) - 300
    return token


def format_event_tcb(row):
    """把 store 的一行 (id,ts,src,type,payload,level) 转成云数据库字段。

    字段与小程序读取的完全一致：gateway_id / src / type / payload_hex / level。
    createTime 不在这里给，由 build_query 用服务器的 new Date() 自动补——
    好处：树莓派断电后系统时间不准也不影响，时间以微信服务器为准。
    """
    _id, _ts, src, _type, payload_hex, level = row
    return {
        "gateway_id": GATEWAY_ID,
        "src": src,              # 1=ESP32(人体) 2=STM32(环境)
        "type": _type,           # 1=人体状态 2=环境告警 3=问询 4=按键
        "payload_hex": payload_hex,
        "level": level,          # info / warning / critical
    }


def build_query(event):
    """把事件字典拼成 databaseAdd 要求的「数据库操作语句」字符串。"""
    parts = []
    for key, value in event.items():
        k = json.dumps(key, ensure_ascii=False)
        if isinstance(value, str):
            parts.append(f"{k}: {json.dumps(value, ensure_ascii=False)}")
        elif isinstance(value, bool):
            parts.append(f"{k}: {'true' if value else 'false'}")
        else:
            parts.append(f"{k}: {value}")
    # createTime 用服务器当前时间（Date 类型），小程序按它排序并显示
    parts.append('"createTime": new Date()')
    return (
        f'db.collection("{CLOUD_COLLECTION}").add('
        f'{{data: {{{", ".join(parts)}}}}})'
    )


def add_event(event, timeout=10, _retry=True):
    """把一条事件写入云数据库 events 集合；失败抛异常。"""
    token = get_access_token()
    url = f"https://api.weixin.qq.com/tcb/databaseadd?access_token={token}"
    body = json.dumps(
        {"env": CLOUD_ENV_ID, "query": build_query(event)},
        ensure_ascii=False,
    ).encode("utf-8")
    req = urllib.request.Request(
        url, data=body,
        headers={"Content-Type": "application/json"}, method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            result = json.loads(resp.read().decode("utf-8"))
    except Exception as e:
        raise RuntimeError(f"写入云数据库网络失败：{e}") from e

    errcode = result.get("errcode")
    if errcode == 0:
        return result
    # token 过期/不合法 → 强制刷新一次再试
    if errcode in (40014, 42001) and _retry:
        get_access_token(force=True)
        return add_event(event, timeout=timeout, _retry=False)
    raise RuntimeError(
        f"写入云数据库失败：errcode={errcode} errmsg={result.get('errmsg')}"
        f"｜query={build_query(event)}"
    )
