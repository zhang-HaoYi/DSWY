#!/usr/bin/env python3
"""路径 C：无 Master —— UDP 组播公告（带订阅表）+ 监听 C++ 公告 + HTTP 收消息。

对称双向：
    ① 每 1s 向 239.255.0.1:11312 发公告 JSON（附带 subs 订阅表），
       C++ 端 enable_multicast_discovery() 会发现本节点；当 C++ 发布且
       Master 订阅缓存不可用时，会按公告 subs 兜底扇出到本 HTTP 端口；
    ② 同时监听组播，维护 C++ 节点表 {name,host,port,subs}，
       可据此向"订阅了某 topic 的 C++ 节点"逐个 POST /msg/<topic>
       （无 Master 版 publish，见文件底部 publish_to_subscribers 演示）。

用法：
    python announce.py --subs cmd,camera/image --port 8899
    python announce.py --name py_node --host 127.0.0.1 --port 8899 --subs cmd

仅依赖 Python 标准库。
"""

import argparse
import json
import socket
import struct
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

GROUP, PORT = "239.255.0.1", 11312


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

    peers = []          # 发现的节点 [{name,host,port,subs}]
    peers_lock = threading.Lock()

    def do_POST(self):
        if not self.path.startswith("/msg/"):
            self.send_response(404)
            self.end_headers()
            return
        n = int(self.headers.get("Content-Length", 0))
        try:
            doc = json.loads(self.rfile.read(n))
            print(f"[announce] 收到 topic={doc.get('topic')} "
                  f"payload={json.dumps(doc.get('payload'), ensure_ascii=False)}")
        except Exception as e:
            print(f"[announce] 解析失败: {e}")
        self.send_response(200)
        self.end_headers()
        self.wfile.write(b'{"ok":true}')

    def log_message(self, *a):
        pass


def multicast_socks():
    """加入组播组的收发 socket（收发各一个，避免自收自发干扰）。"""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", PORT))
    mreq = struct.pack("4sl", socket.inet_aton(GROUP), socket.INADDR_ANY)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreq)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)
    return s


def publish_to_subscribers(topic, payload, peers_snap, self_host, self_port):
    """无 Master 版 publish：向公告 subs 中包含该 topic 的节点逐个投递。"""
    topic = topic.lstrip("/")
    ok = 0
    for p in peers_snap:
        if topic not in p.get("subs", []):
            continue
        if p["host"] == self_host and p["port"] == self_port:
            continue  # 跳过自身
        url = f"http://{p['host']}:{p['port']}/msg/{topic}"
        doc = {"topic": topic, "type": "json", "payload": payload}
        try:
            status, _ = http_json("POST", url, doc)
            print(f"[announce] publish -> {p['name']} {url} status={status}")
            ok += 1
        except Exception as e:
            print(f"[announce] publish -> {p['name']} 失败: {e}")
    return ok


def main():
    ap = argparse.ArgumentParser(description="无 Master 组播侧载（公告订阅表 + 双向收发）")
    ap.add_argument("--name", default="py_node", help="本节点名（公告用）")
    ap.add_argument("--host", default="127.0.0.1",
                    help="对外可达地址（公告给 C++，须可访问）")
    ap.add_argument("--port", type=int, default=8899, help="HTTP 收消息端口")
    ap.add_argument("--subs", default="",
                    help="本节点订阅的 topic，逗号分隔（进公告 subs）")
    ap.add_argument("--group", default=GROUP)
    ap.add_argument("--gport", type=int, default=PORT)
    args = ap.parse_args()

    group, gport = args.group, args.gport
    subs = [t.strip().lstrip("/") for t in args.subs.split(",") if t.strip()]

    server = ThreadingHTTPServer((args.host, args.port), MsgHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    send_sock = multicast_socks()
    recv_sock = multicast_socks()

    def announce():
        """每 1s 发一次公告（附带订阅表 subs）。"""
        doc = {"name": args.name, "host": args.host, "port": args.port,
               "timestamp": int(time.time() * 1000), "subs": subs}
        data = json.dumps(doc).encode()
        while True:
            try:
                send_sock.sendto(data, (group, gport))
            except Exception:
                pass
            time.sleep(1)

    def listen():
        """收其他节点公告，维护节点表（含 subs）。"""
        while True:
            try:
                raw, _ = recv_sock.recvfrom(4096)
                n = json.loads(raw.decode(errors="ignore"))
                if n.get("name") == args.name:
                    continue  # 忽略自己的公告
                with MsgHandler.peers_lock:
                    for p in MsgHandler.peers:
                        if p["name"] == n["name"]:
                            p.update(n)
                            break
                    else:
                        MsgHandler.peers.append(n)
                        print(f"[announce] 发现节点 {n['name']} "
                              f"{n['host']}:{n['port']} subs={n.get('subs', [])}")
            except Exception:
                pass

    threading.Thread(target=announce, daemon=True).start()
    threading.Thread(target=listen, daemon=True).start()

    print(f"[announce] HTTP 收消息: http://{args.host}:{args.port}/msg/<topic>")
    print(f"[announce] 组播公告: {group}:{gport}，subs={subs}（1s/次）")
    print("[announce] 运行中… Ctrl+C 退出")

    # 演示：每 10s 把一条消息发给"公告 subs 包含 demo 的对端"（无 Master publish）
    tick = 0
    try:
        while True:
            time.sleep(1)
            tick += 1
            if tick % 10 == 0:
                with MsgHandler.peers_lock:
                    snap = list(MsgHandler.peers)
                if snap:
                    publish_to_subscribers("demo", {"tick": tick},
                                           snap, args.host, args.port)
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
