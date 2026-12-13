#!/usr/bin/env bash
# ============================================================
#  挑战杯答辩 · 一键演示控制台
#  用法：进入 pi-gateway 文件夹后执行   bash demo.sh
# ============================================================
cd "$(dirname "$0")" || exit 1

IP="$(hostname -I 2>/dev/null | awk '{print $1}')"
[ -z "$IP" ] && IP="<请填树莓派IP>"

line() { printf '%s\n' "------------------------------------------------------------"; }

port_open() {
  python3 -c "import socket,sys; s=socket.socket(); s.settimeout(0.3); sys.exit(0 if s.connect_ex(('127.0.0.1',$1))==0 else 1)"
}

start_all() {
  line
  echo "正在启动村委大屏（后台运行，关掉本窗口也不受影响）..."
  mkdir -p logs
  # 关键：先停掉会刷屏的 mock 网关，否则它的假数据(近千条)会把演示户挤出显示窗口
  pkill -f "run.py --mock" 2>/dev/null && echo "  · 已关闭刷屏程序（避免挤掉演示户）"
  pkill -f "community.py" 2>/dev/null
  sleep 1
  nohup python3 -u community.py > logs/community.log 2>&1 &
  echo "  · 村委大屏  已启动（最新程序）"
  sleep 3
  line
  echo "  村委大屏：  http://$IP:5001"
  echo "  本机也可：  http://localhost:5001"
  echo
  echo "  首次使用大屏若没数据，先选 5) 写入多户演示数据"
  line
}

stop_all() {
  line
  pkill -f "run.py --mock" 2>/dev/null && echo "  · 单户看板  已停止" || echo "  · 单户看板  未在运行"
  pkill -f "community.py" 2>/dev/null && echo "  · 村委大屏  已停止" || echo "  · 村委大屏  未在运行"
  line
}

fire_alert() {
  line
  python3 fire_alert.py alert
  line
}

restore_normal() {
  line
  python3 fire_alert.py normal
  line
}

seed_data() {
  line
  echo "  先关闭刷屏程序，避免刚写的数据被挤掉..."
  pkill -f "run.py --mock" 2>/dev/null
  echo "  正在往云数据库写入 4 户演示数据（约需 3 秒）..."
  python3 seed_community.py
  echo "  写完刷新村委大屏（按 1 已把查询范围调大）即可看到多户"
  line
}

show_status() {
  line
  if port_open 5000; then echo "  单户看板：运行中"; else echo "  单户看板：未运行"; fi
  if port_open 5001; then echo "  村委大屏：运行中"; else echo "  村委大屏：未运行"; fi
  echo
  echo "  本机打开： http://localhost:5000    http://localhost:5001"
  echo "  局域网：   http://$IP:5000    http://$IP:5001"
  line
}

show_logs() {
  line
  echo "  【单户看板日志 · 最后 15 行】"
  tail -n 15 logs/run.log 2>/dev/null || echo "  （暂无日志，服务可能不是用本脚本启动的）"
  echo
  echo "  【村委大屏日志 · 最后 15 行】"
  tail -n 15 logs/community.log 2>/dev/null || echo "  （暂无日志）"
  line
}

while true; do
  clear 2>/dev/null
  echo "============================================================"
  echo "        挑战杯答辩 · 一键演示控制台"
  echo "============================================================"
  echo "  树莓派地址：$IP"
  echo
  echo "   1) 启动村委大屏（自动关掉刷屏程序）"
  echo "   2) 一键停止全部服务"
  echo "   3) 触发紧急告警（大屏红闪 + 响铃）"
  echo "   4) 恢复正常状态（解除告警）"
  echo "   5) 写入多户演示数据（大屏没数据时用）"
  echo "   6) 查看运行状态与访问地址"
  echo "   7) 查看日志（出问题时用）"
  echo "   0) 退出"
  echo
  printf "  请输入选项后回车："
  read -r choice
  case "$choice" in
    1) start_all ;;
    2) stop_all ;;
    3) fire_alert ;;
    4) restore_normal ;;
    5) seed_data ;;
    6) show_status ;;
    7) show_logs ;;
    0) echo "  已退出"; break ;;
    *) echo "  无效选项，请重新输入" ;;
  esac
  echo
  read -r -p "  按回车键返回菜单..." dummy
done
