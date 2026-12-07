#!/usr/bin/env python3
"""路径 B：C++ 发布 → Python 接收（有 Master）。

原理：
    1. 本脚本起 HTTP 服务，暴露 POST /msg/<topic> 接收端点；
    2. 向 Master POST /sub/register 注册 {topic,node,host,port}，每 5s 心跳
       （Master 侧订阅条目 TTL 15s，断心跳自动剔除）；
    3. C++ 端 publish() 的扇出线程查到本节点后，自动把消息 POST 过来。

用法：
    python subscribe.py --topic cmd --port 8899
    python subscribe.py --master 127.0.0.1:11311 --host 10.0.0.5 --topic camera/image

注意：--host 必须是对端（C++ 节点）可达的地址，不能填 0.0.0.0。
仅依赖 Python 标准库。
"""

import argparse
import atexit
import json
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def http_json(method, url, body=None, timeout=3.0):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(
        url, data=data, method=method,
        headers={"Content-Type": "application/json"} if data is not None else {},
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read().decode()


class MsgHandler(BaseHTTPRequestHandler):
    """接收 C++ 扇出的消息：POST /msg/<topic>，body = message_base JSON。"""

    def do_POST(self):
        if not self.path.startswith("/msg/"):
            self.send_response(404)
            self.end_headers()
            return
        length = int(self.headers.get("Content-Length", 0))
        try:
            doc = json.loads(self.rfile.read(length))
            topic = doc.get("topic", "") or self.path[len("/msg/"):]
            payload = doc.get("payload")
            # ===== 用户回调：在这里处理消息 =====
            print(f"[subscribe] 收到 topic={topic} "
                  f"payload={json.dumps(payload, ensure_ascii=False)}")
        except Exception as e:
            print(f"[subscribe] 解析失败: {e}")
        self.send_response(200)
        self.end_headers()
        self.wfile.write(b'{"ok":true}')

    def log_message(self, *a):  # 静默访问日志
        pass


def main():
    ap = argparse.ArgumentParser(description="Python 订阅端（接收 C++ publish 扇出）")
    ap.add_argument("--master", default="127.0.0.1:11311", help="Master 地址 host:port")
    ap.add_argument("--host", default="127.0.0.1",
                    help="对外可达地址（注册给 Master，须能被 C++ 节点访问）")
    ap.add_argument("--port", type=int, default=8899, help="HTTP 收消息端口")
    ap.add_argument("--topic", required=True, help="订阅的规范 topic 名（无前导 /）")
    args = ap.parse_args()

    topic = args.topic.lstrip("/")
    node_name = "py_listener"
    reg = {"topic": topic, "node": node_name,
           "host": args.host, "port": args.port}

    server = ThreadingHTTPServer((args.host, args.port), MsgHandler)

    def unregister():
        try:
            http_json("DELETE",
                      f"http://{args.master}/sub/unregister"
                      f"?topic={topic}&node={node_name}")
            print("[subscribe] 已向 Master 注销")
        except Exception:
            pass

    atexit.register(unregister)

    def heartbeat():
        while True:
            try:
                http_json("POST", f"http://{args.master}/sub/register", reg)
            except Exception as e:
                print(f"[subscribe] 心跳失败（Master 不可达？）: {e}")
            time.sleep(5)  # TTL 15s，5s 一次足够

    # 首次立即注册，避免 C++ 首条消息早于注册窗口
    try:
        http_json("POST", f"http://{args.master}/sub/register", reg)
        print(f"[subscribe] 已注册到 Master: {reg}")
    except Exception as e:
        print(f"[subscribe] 首次注册失败: {e}")

    threading.Thread(target=heartbeat, daemon=True).start()
    print(f"[subscribe] 监听 http://{args.host}:{args.port}/msg/{topic}，"
          f"等待 C++ 发布…（Ctrl+C 退出）")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
