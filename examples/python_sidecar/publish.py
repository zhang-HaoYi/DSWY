#!/usr/bin/env python3
"""路径 A：Python 发布 → C++ 订阅者接收（有 Master）。

原理：C++ 订阅者已向 Master 注册（POST /sub/register），
本脚本查 GET /sub/list?topic=<topic> 得到订阅端点后，
逐个 POST http://host:port/msg/<topic>，body 为 message_base JSON：
    {"topic": "...", "type": "json", "payload": ...}

用法：
    python publish.py --topic cmd --payload '{"x": 1, "msg": "hello"}'
    python publish.py --master 127.0.0.1:11311 --topic cmd --count 10 --interval 0.5

仅依赖 Python 标准库。
"""

import argparse
import json
import sys
import time
import urllib.request


def http_json(method, url, body=None, timeout=3.0):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(
        url, data=data, method=method,
        headers={"Content-Type": "application/json"} if data is not None else {},
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read().decode()


def main():
    ap = argparse.ArgumentParser(description="Python → C++ 订阅者（经 Master 查表投递）")
    ap.add_argument("--master", default="127.0.0.1:11311", help="Master 地址 host:port")
    ap.add_argument("--topic", required=True, help="规范 topic 名（无前导 /）")
    ap.add_argument("--payload", default='{"x": 1}', help="JSON 负载")
    ap.add_argument("--count", type=int, default=1, help="发送条数")
    ap.add_argument("--interval", type=float, default=0.5, help="条间隔（秒）")
    args = ap.parse_args()

    topic = args.topic.lstrip("/")          # 规范化：剥前导 /
    try:
        payload = json.loads(args.payload)
    except json.JSONDecodeError as e:
        print(f"[publish] --payload 不是合法 JSON: {e}")
        return 2

    # 1) 查 Master：谁订阅了该 topic
    try:
        _, raw = http_json("GET", f"http://{args.master}/sub/list?topic={topic}")
    except Exception as e:
        print(f"[publish] Master 不可达 {args.master}: {e}")
        return 2
    subs = json.loads(raw)
    if not subs:
        print(f"[publish] topic '{topic}' 当前无订阅者"
              f"（C++ 端是否 connect_master + subscribe 了？注册心跳窗口 ≤1.3s）")
        return 1

    # 2) 逐个投递（body = message_base JSON）
    doc = {"topic": topic, "type": "json", "payload": payload}
    ok = 0
    for s in subs:
        url = f"http://{s['host']}:{s['port']}/msg/{topic}"
        for i in range(args.count):
            try:
                status, _ = http_json("POST", url, doc)
                print(f"[publish] -> {s['node']} {url} status={status} #{i}")
                if status == 200:
                    ok += 1
            except Exception as e:
                print(f"[publish] -> {s['node']} {url} 失败: {e}")
            time.sleep(args.interval)
    print(f"[publish] 完成，成功 {ok} 条，目标 {len(subs)} 个订阅节点")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
