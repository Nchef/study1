"""本地模拟云平台：用于自测与演示"树莓派 -> 云"推送闭环。

启动：python mock_cloud.py
  - POST /api/events  接收事件（JSON），存入内存列表 RECEIVED
  - GET  /            查看已收到的事件（简易网页）

真实部署时，把 config.CLOUD_URL 指向队友的云函数/小程序后台即可，
本模块可丢弃。selftest_push.py 也会调用 start_mock() 在后台起一个实例。
"""
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import threading

RECEIVED = []          # 已收到的事件（内存，仅用于演示/自测）
PORT = 9000


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        if self.path == "/api/events":
            length = int(self.headers.get("Content-Length", 0))
            body = self.rfile.read(length)
            try:
                ev = json.loads(body)
                RECEIVED.append(ev)
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(
                    json.dumps({"ok": True, "received": len(RECEIVED)}).encode()
                )
            except Exception as e:
                self.send_response(400)
                self.end_headers()
                self.wfile.write(json.dumps({"ok": False, "err": str(e)}).encode())
        else:
            self.send_response(404)
            self.end_headers()

    def do_GET(self):
        html = (
            "<h1>Mock Cloud · 已收到事件（共 %d 条）</h1>"
            "<pre>%s</pre>"
            % (len(RECEIVED), json.dumps(RECEIVED, ensure_ascii=False, indent=2))
        )
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.end_headers()
        self.wfile.write(html.encode("utf-8"))

    def log_message(self, *args):
        pass  # 安静


def run(port: int = PORT):
    HTTPServer(("0.0.0.0", port), Handler).serve_forever()


def start_mock(port: int = PORT):
    """在后台线程启动模拟云，返回线程对象（用于自测）。"""
    t = threading.Thread(target=lambda: run(port), daemon=True)
    t.start()
    return t


if __name__ == "__main__":
    print(f"[MockCloud] 监听 http://0.0.0.0:{PORT}/api/events")
    run()
