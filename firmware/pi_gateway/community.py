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
    /* 基础色（近黑 + 白 + 灰） */
    --primary:#171717; --on-primary:#ffffff;
    --ink:#171717; --body:#4d4d4d; --mute:#888888;
    --hairline:#ebebeb; --hairline-strong:#a1a1a1;
    --canvas:#ffffff; --canvas-soft:#fafafa; --canvas-soft-2:#f5f5f5;
    --link:#0070f3; --link-deep:#0761d1; --link-bg-soft:#d3e5ff;
    /* 语义色（克制使用） */
    --info:#0070f3; --info-soft:#d3e5ff;
    --warn:#f5a623; --warn-soft:#ffefcf; --warn-deep:#ab570a;
    --crit:#ee0000; --crit-soft:#f7d4d6; --crit-deep:#c50000;
    --cyan:#50e3c2; --cyan-deep:#29bc9b;
    /* 字体 */
    --font-sans:"Inter","Geist","Microsoft YaHei",-apple-system,"Segoe UI",sans-serif;
    --font-mono:"JetBrains Mono","Geist Mono",ui-monospace,SFMono-Regular,Menlo,monospace;
    /* 圆角 */
    --rounded-sm:6px; --rounded-md:8px; --rounded-lg:12px;
    --rounded-pill:100px; --rounded-full:9999px;
    /* 间距 */
    --sp-xs:8px; --sp-sm:12px; --sp-md:16px; --sp-lg:24px; --sp-xl:32px; --sp-2xl:40px;
    /* 堆叠阴影 + inset hairline */
    --shadow-3:0 2px 2px #0000000a,0 8px 8px -8px #0000000a;
    --shadow-4:0 2px 2px #0000000a,0 8px 16px -4px #0000000a;
    --inset:inset 0 0 0 1px #00000014;
  }
  *{box-sizing:border-box;margin:0;padding:0}
  body{font-family:var(--font-sans);background:var(--canvas-soft);color:var(--ink);
       font-size:16px;line-height:24px;font-weight:400;min-height:100vh;
       -webkit-font-smoothing:antialiased}

  /* 顶部导航 */
  .nav-bar{position:sticky;top:0;z-index:50;background:var(--canvas);height:64px;
           display:flex;align-items:center;justify-content:space-between;
           padding:var(--sp-sm) var(--sp-lg);border-bottom:1px solid var(--hairline)}
  .nav-brand{display:flex;align-items:center;gap:var(--sp-sm);font-weight:600;font-size:15px;letter-spacing:-0.2px}
  .nav-logo{width:24px;height:24px;border-radius:var(--rounded-sm);background:var(--primary);
            color:var(--on-primary);display:flex;align-items:center;justify-content:center;
            font-size:13px;font-weight:600}
  .nav-meta{display:flex;align-items:center;gap:var(--sp-sm)}
  .clock{font-family:var(--font-mono);font-size:14px;color:var(--mute);font-variant-numeric:tabular-nums}
  .src{font-family:var(--font-mono);font-size:12px;padding:4px 10px;border-radius:var(--rounded-full)}
  .src.online{background:var(--info-soft);color:var(--link-deep)}
  .src.offline{background:var(--warn-soft);color:var(--warn-deep)}
  button{cursor:pointer;font-family:inherit}
  .sound{height:28px;padding:0 var(--sp-sm);font-size:14px;font-weight:500;
         border:1px solid var(--hairline);border-radius:var(--rounded-sm);
         background:var(--canvas);color:var(--ink)}
  .sound.on{background:var(--primary);color:var(--on-primary);border-color:var(--primary)}

  .container{max-width:1400px;margin:0 auto;padding:var(--sp-lg)}

  /* 页头 */
  .page-header{margin:var(--sp-lg) 0 var(--sp-xl)}
  .eyebrow{font-family:var(--font-mono);font-size:12px;line-height:16px;color:var(--mute);
           text-transform:uppercase;letter-spacing:.02em;margin-bottom:var(--sp-xs)}
  .title{font-size:32px;line-height:40px;font-weight:600;letter-spacing:-1.28px}
  .title small{font-size:14px;color:var(--mute);font-weight:400;margin-left:var(--sp-sm);letter-spacing:0}
  .page-sub{color:var(--body);font-size:16px;line-height:24px;margin-top:var(--sp-xs)}

  /* 统计卡 */
  .stats{display:grid;grid-template-columns:repeat(4,1fr);gap:var(--sp-md);margin-bottom:var(--sp-xl)}
  .stat{background:var(--canvas);border-radius:var(--rounded-md);padding:var(--sp-lg);
        box-shadow:var(--shadow-3),var(--inset)}
  .stat .num{font-size:40px;line-height:44px;font-weight:600;letter-spacing:-2px}
  .stat .lbl{font-family:var(--font-mono);font-size:12px;line-height:16px;color:var(--mute);
             text-transform:uppercase;letter-spacing:.02em;margin-top:var(--sp-sm)}
  .s-total .num{color:var(--info)}
  .s-crit .num{color:var(--crit)}
  .s-warn .num{color:var(--warn-deep)}
  .s-last .num{font-size:18px;letter-spacing:0;font-family:var(--font-mono);color:var(--ink)}

  /* 紧急告警横幅 */
  .banner{background:var(--crit);color:#fff;border-radius:var(--rounded-md);
          padding:var(--sp-md) var(--sp-lg);font-size:16px;font-weight:500;margin-bottom:var(--sp-xl);
          display:none;align-items:center;gap:var(--sp-sm);box-shadow:var(--shadow-4)}
  .banner.show{display:flex}
  .banner .dot{width:10px;height:10px;background:#fff;border-radius:var(--rounded-full);
               flex-shrink:0;animation:blink 1.1s ease-in-out infinite}
  @keyframes blink{0%,100%{opacity:1}50%{opacity:.3}}

  /* 户卡片网格 */
  .grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(300px,1fr));gap:var(--sp-md)}
  .house{background:var(--canvas);border-radius:var(--rounded-md);padding:var(--sp-lg);
         box-shadow:var(--shadow-3),var(--inset);position:relative;overflow:hidden}
  .house::before{content:"";position:absolute;left:0;top:0;bottom:0;width:3px;background:var(--info)}
  .house.warning::before{background:var(--warn)}
  .house.critical::before{background:var(--crit)}
  .house.critical{animation:cardflash 1.2s ease-in-out infinite}
  @keyframes cardflash{0%,100%{box-shadow:var(--shadow-3),var(--inset)}
                       50%{box-shadow:0 0 0 2px rgba(238,0,0,.35),var(--shadow-4)}}
  .h-head{display:flex;justify-content:space-between;align-items:flex-start;margin-bottom:var(--sp-md)}
  .h-name{font-size:18px;font-weight:600;letter-spacing:-0.2px}
  .h-id{font-family:var(--font-mono);font-size:12px;color:var(--mute);margin-top:2px}
  .badge{font-size:12px;font-weight:500;padding:3px 10px;border-radius:var(--rounded-full);white-space:nowrap}
  .badge.info{background:var(--info-soft);color:var(--link-deep)}
  .badge.warning{background:var(--warn-soft);color:var(--warn-deep)}
  .badge.critical{background:var(--crit);color:#fff}
  .row{display:flex;justify-content:space-between;align-items:center;
       padding:var(--sp-xs) 0;border-top:1px solid var(--hairline);font-size:15px}
  .row:first-of-type{border-top:none}
  .row .k{color:var(--mute)}
  .row .v{font-weight:500}
  .v.info{color:var(--ink)}
  .v.warning{color:var(--warn-deep)}
  .v.critical{color:var(--crit);font-weight:600}
  .v.mono{font-family:var(--font-mono);font-size:13px}
  .foot{color:var(--mute);font-size:13px;margin-top:var(--sp-2xl);padding-top:var(--sp-lg);
        border-top:1px solid var(--hairline);text-align:center;line-height:20px}
  .empty{color:var(--mute);text-align:center;padding:var(--sp-2xl) 0;font-size:16px;grid-column:1/-1}

  /* 响应式 */
  @media (max-width:960px){.stats{grid-template-columns:1fr 1fr}}
  @media (max-width:600px){
    .stats{grid-template-columns:1fr}
    .title{font-size:28px;line-height:34px}
    .stat .num{font-size:34px}
  }
</style>
</head>
<body>
<div class="nav-bar">
  <div class="nav-brand"><span class="nav-logo">守</span><span>无感守望 · 监护中心</span></div>
  <div class="nav-meta">
    <div class="clock" id="clock">--:--:--</div>
    <div class="src online" id="src">连接中…</div>
    <button class="sound" id="soundBtn" onclick="toggleSound()">🔇 开启声音</button>
  </div>
</div>

<div class="container">
  <header class="page-header">
    <div class="eyebrow">Community Monitoring · 实时监护</div>
    <div class="title">村委社区监护中心。 <small>乡村"一老一小"毫米波无感监护</small></div>
    <div class="page-sub">各户 ESP32 上云 → 云数据库汇聚 → 树莓派读回集中盯防。</div>
  </header>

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
      <div class="row"><span class="k">最近更新</span><span class="v mono">${fmtTime(h.last_ts)}</span></div>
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
