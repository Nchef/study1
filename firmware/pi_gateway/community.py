"""村委社区监控大屏（Flask，独立端口 5001）。

用途：村委值班室的大屏/电视，从云数据库读回【所有户】状态，集中盯防。
     - 每户一张卡片：人体状态 / 环境状态 / 最近更新
     - 紧急（critical）卡片红色闪烁 + 顶部告警横幅 + 蜂鸣报警
     - 自动刷新（每 5 秒拉一次云端），断网自动用缓存兜底并在页面标注

运行： python3 community.py
打开： 浏览器访问 http://<树莓派IP>:5001
（原家属看板仍在 5000 端口，互不影响）
"""
import time
from flask import Flask, jsonify, render_template_string

from config import WEB_HOST
from community_cloud import get_community

app = Flask(__name__)

COMMUNITY_PORT = 5001

# 大屏页面：数据全部由 JS 从 /api/community 拉取渲染，避免整页刷新打断报警声
PAGE = r"""<!doctype html>
<html lang="zh">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>村委社区监护中心</title>
<style>
  :root{
    --bg:#0d1420; --panel:#161f30; --line:#26344a; --txt:#e8eef7;
    --muted:#8a9bb3; --info:#3d9be9; --warn:#f5a623; --crit:#ff4757;
  }
  *{box-sizing:border-box;margin:0;padding:0}
  body{font-family:"Microsoft YaHei",-apple-system,"Segoe UI",sans-serif;
       background:var(--bg);color:var(--txt);min-height:100vh;padding:18px 22px}
  .top{display:flex;align-items:center;justify-content:space-between;
       border-bottom:1px solid var(--line);padding-bottom:14px;margin-bottom:16px}
  .title{font-size:26px;font-weight:700;letter-spacing:2px}
  .title small{font-size:14px;color:var(--muted);font-weight:400;margin-left:12px;letter-spacing:0}
  .top-right{display:flex;align-items:center;gap:16px}
  .clock{font-size:18px;color:var(--muted);font-variant-numeric:tabular-nums}
  .src{font-size:12px;padding:4px 10px;border-radius:12px;border:1px solid var(--line)}
  .src.online{color:#4cd137;border-color:#2e7d32}
  .src.offline{color:var(--warn);border-color:var(--warn)}
  button{cursor:pointer;font-family:inherit}
  .sound{background:var(--panel);color:var(--txt);border:1px solid var(--line);
         padding:8px 16px;border-radius:20px;font-size:14px}
  .sound.on{background:#2e7d32;border-color:#4cd137;color:#fff}
  .stats{display:flex;gap:14px;margin-bottom:16px}
  .stat{flex:1;background:var(--panel);border:1px solid var(--line);
        border-radius:12px;padding:16px 20px}
  .stat .num{font-size:34px;font-weight:700;line-height:1}
  .stat .lbl{font-size:13px;color:var(--muted);margin-top:6px}
  .s-total .num{color:var(--info)}
  .s-crit .num{color:var(--crit)}
  .s-warn .num{color:var(--warn)}
  .s-last .num{font-size:16px;font-weight:600}
  .banner{background:var(--crit);color:#fff;border-radius:10px;
          padding:14px 20px;font-size:18px;font-weight:600;margin-bottom:16px;
          display:none;align-items:center;gap:12px;animation:breathe 1.2s ease-in-out infinite}
  .banner.show{display:flex}
  .banner .dot{width:12px;height:12px;background:#fff;border-radius:50%}
  @keyframes breathe{0%,100%{opacity:1}50%{opacity:.6}}
  .grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(280px,1fr));gap:16px}
  .house{background:var(--panel);border:1px solid var(--line);border-radius:12px;
         padding:18px;position:relative;overflow:hidden}
  .house::before{content:"";position:absolute;left:0;top:0;bottom:0;width:4px;background:var(--info)}
  .house.warning::before{background:var(--warn)}
  .house.critical::before{background:var(--crit)}
  .house.critical{animation:cardflash 1.2s ease-in-out infinite}
  @keyframes cardflash{0%,100%{border-color:var(--line)}50%{border-color:var(--crit);box-shadow:0 0 22px rgba(255,71,87,.35)}}
  .h-head{display:flex;justify-content:space-between;align-items:flex-start;margin-bottom:14px}
  .h-name{font-size:18px;font-weight:600}
  .h-id{font-size:12px;color:var(--muted);margin-top:3px;font-family:monospace}
  .badge{font-size:12px;padding:3px 10px;border-radius:12px;white-space:nowrap}
  .badge.info{background:rgba(61,155,233,.18);color:var(--info)}
  .badge.warning{background:rgba(245,166,35,.18);color:var(--warn)}
  .badge.critical{background:var(--crit);color:#fff}
  .row{display:flex;justify-content:space-between;align-items:center;
       padding:9px 0;border-top:1px solid var(--line);font-size:15px}
  .row .k{color:var(--muted)}
  .row .v{font-weight:600}
  .v.info{color:var(--txt)} .v.warning{color:var(--warn)} .v.critical{color:var(--crit)}
  .foot{color:var(--muted);font-size:12px;margin-top:18px;text-align:center;line-height:1.8}
  .empty{color:var(--muted);text-align:center;padding:60px 0;font-size:16px}
</style>
</head>
<body>
<div class="top">
  <div class="title">村委社区监护中心 <small>乡村"一老一小"毫米波无感监护</small></div>
  <div class="top-right">
    <div class="clock" id="clock">--:--:--</div>
    <div class="src" id="src">连接中…</div>
    <button class="sound" id="soundBtn" onclick="toggleSound()">🔇 开启声音</button>
  </div>
</div>

<div class="stats">
  <div class="stat s-total"><div class="num" id="stTotal">0</div><div class="lbl">监护户数</div></div>
  <div class="stat s-crit"><div class="num" id="stCrit">0</div><div class="lbl">紧急告警户</div></div>
  <div class="stat s-warn"><div class="num" id="stWarn">0</div><div class="lbl">警告户</div></div>
  <div class="stat s-last"><div class="num" id="stLast">--:--:--</div><div class="lbl">最近更新</div></div>
</div>

<div class="banner" id="banner"><span class="dot"></span><span id="bannerText"></span></div>

<div class="grid" id="grid"><div class="empty">正在读取云端数据…</div></div>

<div class="foot">
  数据源：各户 ESP32 经自家 WiFi 上云 → 云数据库集中汇聚 → 村委树莓派读回显示<br>
  每 5 秒自动刷新 · 断网自动切换缓存数据 · 紧急告警声光提醒
</div>

<script>
let soundOn = false;
let audioCtx = null;
let lastAlertKey = "";

const LABEL = {info:"正常", warning:"警告", critical:"紧急"};

function fmtTime(ms){
  if(!ms) return "—";
  const d = new Date(ms);
  const p = n => String(n).padStart(2,"0");
  return `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`;
}

function toggleSound(){
  soundOn = !soundOn;
  const btn = document.getElementById("soundBtn");
  if(soundOn){
    // 浏览器要求用户交互后才能播放音频，这里正好是点击回调
    if(!audioCtx) audioCtx = new (window.AudioContext||window.webkitAudioContext)();
    if(audioCtx.state === "suspended") audioCtx.resume();
    btn.textContent = "🔊 声音已开";
    btn.classList.add("on");
    beep();
  }else{
    btn.textContent = "🔇 开启声音";
    btn.classList.remove("on");
  }
}

function beep(){
  if(!soundOn || !audioCtx) return;
  // 三声短促蜂鸣：滴-滴-滴
  [0, 0.28, 0.56].forEach(t => {
    const osc = audioCtx.createOscillator();
    const gain = audioCtx.createGain();
    osc.type = "square";
    osc.frequency.value = 880;
    gain.gain.setValueAtTime(0.0001, audioCtx.currentTime + t);
    gain.gain.exponentialRampToValueAtTime(0.18, audioCtx.currentTime + t + 0.02);
    gain.gain.exponentialRampToValueAtTime(0.0001, audioCtx.currentTime + t + 0.18);
    osc.connect(gain); gain.connect(audioCtx.destination);
    osc.start(audioCtx.currentTime + t);
    osc.stop(audioCtx.currentTime + t + 0.2);
  });
}

function render(data){
  const hs = data.households || [];
  document.getElementById("stTotal").textContent = data.total;
  document.getElementById("stCrit").textContent = data.critical;
  document.getElementById("stWarn").textContent = data.warning;
  document.getElementById("stLast").textContent = fmtTime(data.updated_at*1000);

  const src = document.getElementById("src");
  if(data.ok){ src.textContent = "云端实时"; src.className = "src online"; }
  else { src.textContent = "缓存/离线"; src.className = "src offline"; }

  const critList = hs.filter(h => h.level === "critical");
  const banner = document.getElementById("banner");
  if(critList.length){
    banner.classList.add("show");
    document.getElementById("bannerText").textContent =
      "紧急告警：" + critList.map(h => h.name+"（"+h.human+" / "+h.env+"）").join("； ");
    // 只在出现【新的】紧急时蜂鸣，避免每 5 秒重复响
    const key = critList.map(h => h.gateway_id+":"+h.last_ts).join("|");
    if(key !== lastAlertKey){ beep(); lastAlertKey = key; }
  }else{
    banner.classList.remove("show");
    lastAlertKey = "";
  }

  const grid = document.getElementById("grid");
  if(!hs.length){ grid.innerHTML = '<div class="empty">暂无数据</div>'; return; }
  grid.innerHTML = hs.map(h => `
    <div class="house ${h.level}">
      <div class="h-head">
        <div><div class="h-name">${h.name}</div><div class="h-id">${h.gateway_id}</div></div>
        <div class="badge ${h.level}">${LABEL[h.level]}</div>
      </div>
      <div class="row"><span class="k">人体状态</span><span class="v ${h.human_level}">${h.human}</span></div>
      <div class="row"><span class="k">环境状态</span><span class="v ${h.env_level}">${h.env}</span></div>
      <div class="row"><span class="k">最近更新</span><span class="v">${fmtTime(h.last_ts)}</span></div>
      <div class="row"><span class="k">累计事件 / 历史紧急</span><span class="v">${h.total} / ${h.crit_history}</span></div>
    </div>`).join("");
}

async function refresh(){
  try{
    const r = await fetch("/api/community?t="+Date.now());
    render(await r.json());
  }catch(e){
    const src = document.getElementById("src");
    src.textContent = "连接失败"; src.className = "src offline";
  }
}

setInterval(()=>{
  const d = new Date();
  const p = n => String(n).padStart(2,"0");
  document.getElementById("clock").textContent = `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}`;
}, 1000);

refresh();
setInterval(refresh, 5000);
</script>
</body>
</html>
"""


@app.route("/")
def index():
    return render_template_string(PAGE)


@app.route("/api/community")
def api_community():
    return jsonify(get_community())


if __name__ == "__main__":
    print("=" * 56)
    print("村委社区监控大屏")
    print(f"本机打开: http://127.0.0.1:{COMMUNITY_PORT}")
    print(f"局域网访问: http://<树莓派IP>:{COMMUNITY_PORT}  （用 hostname -I 查 IP）")
    print("每 5 秒自动从云端刷新；紧急告警声光提醒（需点开启声音）")
    print("=" * 56)
    app.run(host=WEB_HOST, port=COMMUNITY_PORT, debug=False, threaded=True)
