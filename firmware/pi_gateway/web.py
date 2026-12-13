"""Web 后台（Flask）：实时状态 + 告警记录查询。

看板每 3 秒自动刷新，读取 store 里的 events 表。
家属 / 村管在浏览器打开 http://<树莓派IP>:5000 即可看。
"""
import time

from flask import Flask, render_template_string

from store import get_recent, init_db
from decision import TYPE_NAMES, SRC_NAMES, HUMAN_STATUS, ENV_ALARM


def decode_payload(type_, hexstr):
    """把原始十六进制载荷解码成中文可读文本。"""
    try:
        data = bytes.fromhex(hexstr)
    except Exception:
        return hexstr
    if type_ == 0x01:  # 人体状态
        code = data[0] if data else 0
        return HUMAN_STATUS.get(code, f"未知({code:02X})")
    if type_ == 0x02:  # 环境告警
        name = ENV_ALARM.get(data[0], "未知") if data else "未知"
        if len(data) >= 2:
            return f"{name} {data[1]}"
        return name
    if type_ == 0x03:  # 问询事件
        return "问询触发" if not data else f"问询 {data[0]:02X}"
    if type_ == 0x04:  # 按键确认
        return "按键确认"
    return hexstr

app = Flask(__name__)

TPL = """
<!doctype html>
<html lang="zh">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="refresh" content="3">
<title>树莓派监护网关</title>
<style>
  body{font-family:-apple-system,Segoe UI,Microsoft YaHei,sans-serif;margin:24px;background:#f7f7f5;color:#222}
  h1{font-size:18px;margin-bottom:4px}
  .meta{color:#888;font-size:12px;margin-bottom:12px}
  table{border-collapse:collapse;width:100%;background:#fff;font-size:13px}
  th,td{border:1px solid #ddd;padding:8px;text-align:left}
  th{background:#f0f0ee}
  .warn{color:#b00;font-weight:600}
  .crit{color:#fff;background:#b00;font-weight:600}
</style>
</head>
<body>
<h1>树莓派边缘网关 · 监护看板</h1>
<div class="meta">每 3 秒自动刷新 · 数据源：ESP32(人体) / STM32(环境)</div>
<table>
  <tr><th>#</th><th>时间</th><th>来源</th><th>类型</th><th>内容</th><th>级别</th></tr>
  {% for r in rows %}
  <tr>
    <td>{{ r[0] }}</td>
    <td>{{ r[1] }}</td>
    <td>{{ src_name(r[2]) }}</td>
    <td>{{ type_name(r[3]) }}</td>
    <td>{{ r[4] }}</td>
    <td class="{{ 'crit' if r[5]=='紧急' else ('warn' if r[5]=='警告' else '') }}">{{ r[5] }}</td>
  </tr>
  {% endfor %}
</table>
</div>
</body>
</html>
"""


@app.route("/")
def index():
    rows = get_recent(50)
    level_map = {"info": "正常", "warning": "警告", "critical": "紧急"}
    display = [
        (r[0], time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(r[1])),
         r[2], r[3], decode_payload(r[3], r[4]), level_map.get(r[5], r[5]))
        for r in rows
    ]
    return render_template_string(
        TPL,
        rows=display,
        src_name=lambda s: SRC_NAMES.get(s, str(s)),
        type_name=lambda t: TYPE_NAMES.get(t, str(t)),
    )
