"""主程序：把各层串起来。

流程：串口源(模拟/真实) -> StreamDecoder 解帧 -> decide 分级 -> insert_event 落库
                                                  -> Web 看板后台线程读取展示

运行：
    python run.py --mock        # 无硬件，模拟 ESP32/STM32，立刻能跑
    python run.py               # 接真实硬件（需 pyserial + 两个 USB-TTL）
"""
import argparse
import threading

from config import SERIAL, WEB_HOST, WEB_PORT
from store import init_db, insert_event
from serial_io import StreamDecoder, MockSource, RealSerialSource
from decision import decide
from web import app


def main():
    init_db()

    ap = argparse.ArgumentParser(description="树莓派边缘网关")
    ap.add_argument("--mock", action="store_true", help="无硬件模拟模式")
    args = ap.parse_args()

    decoder = StreamDecoder()
    if args.mock:
        print("[启动] 模拟模式（无需 ESP32/STM32 硬件）")
        source = MockSource()
    else:
        print("[启动] 真实串口模式")
        source = RealSerialSource(SERIAL)

    # Web 看板后台线程（监听 0.0.0.0，同网设备可访问）
    t = threading.Thread(
        target=lambda: app.run(host=WEB_HOST, port=WEB_PORT, threaded=True),
        daemon=True,
    )
    t.start()
    import socket
    try:
        _s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        _s.connect(("8.8.8.8", 80))
        _ip = _s.getsockname()[0]
        _s.close()
    except Exception:
        _ip = "未知(在树莓派终端输入 hostname -I 查)"
    print("[Web] 看板已启动：")
    print(f"      本机:          http://localhost:{WEB_PORT}")
    print(f"      手机/同网电脑:  http://{_ip}:{WEB_PORT}")

    for raw in source:
        for f in decoder.feed(raw):
            level = decide(f)
            insert_event(f["src"], f["type"], f["payload"], level)
            print(
                f"[事件] src={f['src']} type={f['type']} "
                f"payload={f['payload'].hex()} level={level}"
            )


if __name__ == "__main__":
    main()
