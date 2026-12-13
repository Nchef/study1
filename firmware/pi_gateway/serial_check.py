"""树莓派串口自检工具 - 一步一步排查 ESP32/STM32 串口连接问题。

它回答三个问题：
  1) 系统认到串口了吗？        -> 扫描 /dev/ttyUSB* /dev/ttyACM*
  2) 串口有数据进来吗？        -> 抓原始字节打印十六进制
  3) 数据是合法的 AA55 帧吗？  -> 用项目的 StreamDecoder 解帧

运行：
    cd pi-gateway
    python3 serial_check.py
"""
import time
import glob


def scan_ports():
    return sorted(set(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*")))


def hr():
    print("-" * 54)


def main():
    print("=== 树莓派串口自检工具 ===")
    print()

    ports = scan_ports()
    hr()
    print("[第1步] 扫描串口设备")
    if not ports:
        print("  结果：一个串口都没找到！")
        print()
        print("  怎么办：")
        print("   1. 确认 USB 线是『数据线』（能传数据，不是只能充电）")
        print("   2. 把线插紧，换一个树莓派 USB 口再试")
        print("   3. 插好后重新运行：python3 serial_check.py")
        hr()
        return
    print(f"  找到 {len(ports)} 个：")
    for i, p in enumerate(ports, 1):
        print(f"   {i}) {p}")
    hr()

    try:
        import serial
    except ImportError:
        print("缺少串口库，先运行： sudo apt install python3-serial -y")
        return

    default = ports[0]
    print(f"[第2步] 选一个串口监听（直接回车用 {default}）")
    choice = input("  输入序号或完整路径: ").strip()
    if choice == "":
        port = default
    elif choice.isdigit() and 1 <= int(choice) <= len(ports):
        port = ports[int(choice) - 1]
    else:
        port = choice

    print("[第3步] 波特率（直接回车用 115200）")
    baud_s = input("  波特率: ").strip()
    baud = int(baud_s) if baud_s.isdigit() else 115200

    print("[第4步] 监听几秒（直接回车用 8 秒）")
    sec_s = input("  秒数: ").strip()
    seconds = int(sec_s) if sec_s.isdigit() else 8

    from serial_io import StreamDecoder
    from decision import decide

    print()
    hr()
    print(f"开始监听 {port} @ {baud}，共 {seconds} 秒...")
    print("（ESP32 正常的话，RAW 十六进制会一行行冒出来）")
    hr()

    try:
        ser = serial.Serial(port, baud, timeout=1)
    except Exception as e:
        print(f"打不开串口 {port}：{e}")
        print("可能原因：串口被别的程序占了（比如 run.py 正在跑），先关掉它。")
        return

    decoder = StreamDecoder()
    total_bytes = 0
    frame_count = 0
    start = time.time()
    try:
        while time.time() - start < seconds:
            data = ser.read(64)
            if data:
                total_bytes += len(data)
                print("  RAW:", data.hex(" "))
                for f in decoder.feed(data):
                    frame_count += 1
                    lvl = decide(f)
                    print(f"     >>> 解出帧 src={f['src']} type={f['type']} "
                          f"payload={f['payload'].hex()} level={lvl}")
    except KeyboardInterrupt:
        print("\n（你按了 Ctrl+C，提前结束）")
    finally:
        ser.close()

    hr()
    print("=== 诊断结果 ===")
    print(f"  收到字节数：{total_bytes}")
    print(f"  解出合法帧：{frame_count}")
    print()
    if total_bytes == 0:
        print("  结论：串口里一个字节都没有。")
        print("  排查：ESP32 通电了吗？线接对了吗？波特率是不是 115200？")
    elif frame_count == 0:
        print("  结论：有数据，但都不是合法 AA55 帧。")
        print("  排查：ESP32 烧的是『串口测试版』固件吗？波特率对吗？")
    else:
        print("  结论：串口通了！合法帧都解出来了。")
        print(f"  下一步：把 config.py 里 SERIAL['esp32']['port'] 改成 '{port}'，")
        print("          然后跑 python3 run.py（不加 --mock）")
    hr()


if __name__ == "__main__":
    main()
