# 07 — Python 侧载接入手册（经组播/订阅网络收发消息）

> **侧载（sidecar）**：非 C++ 进程（Python 脚本、其他语言）接入 `message::node`
> 的订阅式收发网络，与 C++ 节点互发消息。
>
> 完整可运行脚本见 [`examples/Robot Control Python Node/python_sidecar/`](../../../examples/Robot Control Python Node/python_sidecar/)：
> `publish.py`（路径 A）、`subscribe.py`（路径 B）、`announce.py`（路径 C）。
> 本页代码与该目录同步维护。

## 0. 前提速查

| 项 | 默认值 | 说明 |
|----|--------|------|
| Master 端口 | `11311` | C++ `node_master::create(11311)`，与 ROS 一致 |
| UDP 组播组 | `239.255.0.1:11312` | `enable_multicast_discovery()` 默认 |
| 订阅注册 TTL | 15 s | C++ 端 5 s 心跳重发；Python 订阅端需自己心跳 |
| 组播公告间隔 | 1 s | 公告 JSON 附带 `subs` 订阅表 |
| 节点 HTTP 路由 | `POST /msg/{topic}` | 收消息的唯一入口 |

**消息格式（`message_base` JSON，body 整体就是它）**：

```json
{"topic": "camera/image", "type": "json", "payload": {"frame": 42}}
```

**topic 规范化规则（务必遵守，否则匹配不上）**：

- C++ 端 `normalize_name()` 会剥掉前导 `/`，`/camera/image` 与 `camera/image` 等价；
- **URL 路径**用规范名：`POST /msg/camera/image`（不要写成 `/msg//camera/image`）；
- **查 Master 订阅表**也用规范名：`GET /sub/list?topic=camera/image`
  （C++ 注册进 Master 的就是规范化后的名字）；
- `payload` 必须是**合法 JSON 值**，且与 C++ 订阅侧 `subscribe<MsgT>` 的类型一致
  （`subscribe<nlohmann::json>` → 任意 JSON；`subscribe<std::string>` → payload 必须是 JSON 字符串）。
  类型不匹配时 C++ 端**静默丢弃**（catch 吞掉），不报错——这是最常见的"收不到"原因。

---

## 1. 路径 A：Python 发布 → C++ 节点接收（有 Master，最常用）

**原理**：C++ 订阅者已向 Master 注册（`POST /sub/register`），Python 查表后
逐个 `POST /msg/{topic}` —— 完全复刻 C++ 扇出逻辑，不需要组播。

```
C++: node->connect_master("127.0.0.1", 11311)
     node->subscribe<json>("/cmd", cb)        ← 自动注册到 Master
                          │
Python: GET /sub/list?topic=cmd  →  [{node,host,port}, ...]
        POST http://host:port/msg/cmd  {topic,type,payload}
                          │
C++:   /msg/ 路由 → 本地订阅者回调触发
```

**完整脚本 `examples/Robot Control Python Node/python_sidecar/publish.py`**（仅标准库）：

```python
#!/usr/bin/env python3
"""路径 A：Python 发布 → C++ 订阅者接收（有 Master）。"""
import argparse, json, sys, time, urllib.request

def http_json(method, url, body=None, timeout=3.0):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(url, data=data, method=method,
        headers={"Content-Type": "application/json"} if data is not None else {})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read().decode()

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--master", default="127.0.0.1:11311")
    ap.add_argument("--topic", required=True, help="规范名（无前导 /）")
    ap.add_argument("--payload", default='{"x": 1}', help="JSON 负载")
    ap.add_argument("--count", type=int, default=1)
    ap.add_argument("--interval", type=float, default=0.5)
    args = ap.parse_args()

    topic = args.topic.lstrip("/")
    payload = json.loads(args.payload)

    # 1) 查 Master：谁订阅了该 topic
    _, raw = http_json("GET", f"http://{args.master}/sub/list?topic={topic}")
    subs = json.loads(raw)
    if not subs:
        print(f"[publish] topic '{topic}' 当前无订阅者（C++ 端是否 connect_master + subscribe 了？）")
        return 1

    # 2) 逐个投递（body = message_base JSON）
    doc = {"topic": topic, "type": "json", "payload": payload}
    for s in subs:
        url = f"http://{s['host']}:{s['port']}/msg/{topic}"
        for i in range(args.count):
            status, _ = http_json("POST", url, doc)
            print(f"[publish] -> {s['node']} {url} status={status} #{i}")
            time.sleep(args.interval)
    return 0

if __name__ == "__main__":
    sys.exit(main())
```

**C++ 端联调**：

```cpp
auto master = node_master::create(11311);
master->spin_async();

auto node = node_handle::create("cpp_sub", "127.0.0.1", 0);
node->connect_master("127.0.0.1", 11311);
auto sub = node->subscribe<nlohmann::json>("/cmd", [](const nlohmann::json& m) {
    std::cout << "C++ 收到: " << m.dump() << std::endl;
});
// 等待 Python 发送（订阅注册是异步心跳，首次生效 ≤ ~1.3s）
```

```bash
python examples/Robot Control Python Node/python_sidecar/publish.py --topic cmd --payload '{"x": 1, "msg": "hello"}'
```

---

## 2. 路径 B：C++ 发布 → Python 接收（有 Master）

**原理**：Python 起一个 HTTP 服务暴露 `POST /msg/{topic}`，并向 Master
`POST /sub/register` 注册 + 每 5 s 心跳（TTL 15 s）。C++ `publish()` 的
扇出线程查到 Python 的注册条目后，会自动把消息推过来。

```
Python: HTTP server :8899  +  POST /sub/register {topic,node,host,port}（5s 心跳）
C++:    node->publish("/cmd", msg)  →  扇出线程  →  POST http://py:8899/msg/cmd
Python: do_POST 解析 message_base → payload 派发给回调
```

**完整脚本 `examples/Robot Control Python Node/python_sidecar/subscribe.py`**（仅标准库）：

```python
#!/usr/bin/env python3
"""路径 B：C++ 发布 → Python 接收（有 Master，含注册心跳）。"""
import argparse, json, threading, time, urllib.request, atexit
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

def http_json(method, url, body=None, timeout=3.0):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(url, data=data, method=method,
        headers={"Content-Type": "application/json"} if data is not None else {})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.status, resp.read().decode()

class MsgHandler(BaseHTTPRequestHandler):
    def do_POST(self):
        if not self.path.startswith("/msg/"):
            self.send_response(404); self.end_headers(); return
        length = int(self.headers.get("Content-Length", 0))
        try:
            doc = json.loads(self.rfile.read(length))
            topic, payload = doc.get("topic", ""), doc.get("payload")
            # ===== 用户回调：在这里处理消息 =====
            print(f"[subscribe] 收到 topic={topic} payload={json.dumps(payload, ensure_ascii=False)}")
        except Exception as e:
            print(f"[subscribe] 解析失败: {e}")
        self.send_response(200); self.end_headers()
        self.wfile.write(b'{"ok":true}')

    def log_message(self, *a):  # 静默访问日志
        pass

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--master", default="127.0.0.1:11311")
    ap.add_argument("--host", default="127.0.0.1", help="对外可达地址（须与注册一致）")
    ap.add_argument("--port", type=int, default=8899)
    ap.add_argument("--topic", required=True)
    args = ap.parse_args()
    topic = args.topic.lstrip("/")

    server = ThreadingHTTPServer((args.host, args.port), MsgHandler)

    def heartbeat():
        body = {"topic": topic, "node": "py_listener",
                "host": args.host, "port": args.port}
        while True:
            try:
                http_json("POST", f"http://{args.master}/sub/register", body)
            except Exception as e:
                print(f"[subscribe] 心跳失败（Master 挂了？）: {e}")
            time.sleep(5)   # TTL 15s，5s 一次足够

    def unregister():
        try:
            http_json("DELETE",
                      f"http://{args.master}/sub/unregister?topic={topic}&node=py_listener")
        except Exception:
            pass

    atexit.register(unregister)
    threading.Thread(target=heartbeat, daemon=True).start()
    # 首次注册立即执行一次，避免 C++ 首条消息早于注册窗口
    http_json("POST", f"http://{args.master}/sub/register",
              {"topic": topic, "node": "py_listener",
               "host": args.host, "port": args.port})

    print(f"[subscribe] 监听 http://{args.host}:{args.port}/msg/{topic}，等待 C++ 发布…")
    server.serve_forever()

if __name__ == "__main__":
    main()
```

**C++ 端联调**：

```cpp
auto node = node_handle::create("cpp_pub", "127.0.0.1", 0);
node->connect_master("127.0.0.1", 11311);
auto pub = node->advertise<nlohmann::json>("/cmd");
pub.publish({{"frame", 42}});   // 扇出线程异步推给 Python（热路径不阻塞）
```

```bash
python examples/Robot Control Python Node/python_sidecar/subscribe.py --topic cmd --port 8899
# 另开终端跑 C++ 发布端或路径 A 的 publish.py 自发自收验证
```

---

## 3. 路径 C：UDP 组播（无 Master，发现 + 订阅表扇出）

**原理**：C++ `enable_multicast_discovery()` 后，每 1 s 向 `239.255.0.1:11312`
发公告，公告 JSON **附带 `subs` 订阅表**；同时监听组播。对称地：

- **Python 收 C++ 公告** → 得到每个 C++ 节点的 `{name,host,port,subs}`，
  于是可以挑"订阅了该 topic 的节点"逐个 `POST /msg/{topic}`（等价路径 A，但不依赖 Master）；
- **Python 发公告（带 `subs`）** → C++ 端发现 Python 后，若 C++ 发布时没有
  Master 订阅缓存（未 `connect_master` 或 Master 不可达），会**按公告 subs 兜底
  扇出**到 Python 注册的 HTTP 端口。

**公告 JSON 格式**（与 C++ `multicast_discovery` 完全一致）：

```json
{"name": "py_node", "host": "127.0.0.1", "port": 8899,
 "timestamp": 1764150000000, "subs": ["cmd", "camera/image"]}
```

**完整脚本 `examples/Robot Control Python Node/python_sidecar/announce.py`**（组播收发 + HTTP 接收一体）：

```python
#!/usr/bin/env python3
"""路径 C：无 Master —— UDP 组播公告(带 subs) + 监听 C++ 公告 + HTTP 收消息。"""
import argparse, json, socket, struct, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

GROUP, PORT = "239.255.0.1", 11312

class MsgHandler(BaseHTTPRequestHandler):
    peers = []   # 发现的 C++ 节点 [{name,host,port,subs}]

    def do_POST(self):
        if not self.path.startswith("/msg/"):
            self.send_response(404); self.end_headers(); return
        n = int(self.headers.get("Content-Length", 0))
        try:
            doc = json.loads(self.rfile.read(n))
            print(f"[announce] 收到 topic={doc.get('topic')} "
                  f"payload={json.dumps(doc.get('payload'), ensure_ascii=False)}")
        except Exception as e:
            print(f"[announce] 解析失败: {e}")
        self.send_response(200); self.end_headers()
        self.wfile.write(b'{"ok":true}')

    def log_message(self, *a):
        pass

def multicast_socks():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("", PORT))
    mreq = struct.pack("4sl", socket.inet_aton(GROUP), socket.INADDR_ANY)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, mreq)
    s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 2)
    return s

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", default="py_node")
    ap.add_argument("--host", default="127.0.0.1", help="对外可达地址")
    ap.add_argument("--port", type=int, default=8899, help="HTTP 收消息端口")
    ap.add_argument("--subs", default="", help="本节点订阅的 topic，逗号分隔")
    args = ap.parse_args()
    subs = [t.strip().lstrip("/") for t in args.subs.split(",") if t.strip()]

    server = ThreadingHTTPServer((args.host, args.port), MsgHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    send_sock = multicast_socks()
    recv_sock = multicast_socks()

    def announce():                      # 每 1s 发一次公告（带订阅表）
        doc = {"name": args.name, "host": args.host, "port": args.port,
               "timestamp": int(time.time() * 1000), "subs": subs}
        data = json.dumps(doc).encode()
        while True:
            send_sock.sendto(data, (GROUP, PORT))
            time.sleep(1)

    def listen():                        # 收 C++ 公告，维护节点表
        while True:
            try:
                raw, _ = recv_sock.recvfrom(4096)
                n = json.loads(raw.decode())
                if n.get("name") == args.name:
                    continue            # 忽略自己
                with lock:
                    for p in MsgHandler.peers:
                        if p["name"] == n["name"]:
                            p.update(n); break
                    else:
                        MsgHandler.peers.append(n)
                        print(f"[announce] 发现节点 {n['name']} "
                              f"{n['host']}:{n['port']} subs={n.get('subs', [])}")
            except Exception:
                pass

    lock = threading.Lock()
    threading.Thread(target=announce, daemon=True).start()
    threading.Thread(target=listen, daemon=True).start()

    print(f"[announce] HTTP 收消息 http://{args.host}:{args.port}/msg/<topic>；"
          f"组播 {GROUP}:{PORT} 公告 subs={subs}；Ctrl+C 退出")
    try:
        while True:
            time.sleep(1)
            # 演示：把最近一条消息发给"订阅了 cmd 的 C++ 节点"（无 Master 版 publish）
            # with lock:
            #     for p in MsgHandler.peers:
            #         if "cmd" in p.get("subs", []):
            #             ... POST http://{p.host}:{p.port}/msg/cmd ...
    except KeyboardInterrupt:
        pass

if __name__ == "__main__":
    main()
```

**C++ 端联调（不开 Master）**：

```cpp
auto node = node_handle::create("cpp_node", "127.0.0.1", 0);
node->enable_multicast_discovery();          // 默认 239.255.0.1:11312
auto sub = node->subscribe<nlohmann::json>("/cmd", cb);   // 会进公告 subs
auto pub = node->advertise<nlohmann::json>("/cmd");
pub.publish({{"x", 1}});
// 未 connect_master → 扇出走 peer provider：按发现到的 py_node 公告 subs 投递
```

```bash
python examples/Robot Control Python Node/python_sidecar/announce.py --subs cmd --port 8899
```

> **注意**：路径 C 的兜底扇出**只在 Master 订阅缓存不可用时生效**
> （未 `connect_master` 或 Master 拉取失败）。两者同时存在时以 Master 为准。

---

## 4. 三条路径怎么选

| 场景 | 推荐路径 | 依据 |
|------|----------|------|
| 有 Master 的常驻系统 | **A（发布）+ B（订阅）** | 权威订阅表、TTL 自动剔除死节点 |
| 临时脚本、点对点喂数据 | **A** | 一行 `GET /sub/list` + `POST /msg/` |
| 没有 Master / 局域网即插即用 | **C** | 组播公告自带 subs，双向可发现 |
| 双保险 | A/B + C 同开 | Master 优先，组播兜底 |

## 5. 排错清单

| 现象 | 原因与处理 |
|------|-----------|
| `GET /sub/list` 返回 `[]` | C++ 端没 `connect_master()`，或订阅后不足 1.3 s（心跳窗口） |
| POST `/msg/xxx` 200 但 C++ 无回调 | ① topic 前导 `/` 不一致（用规范名）；② `payload` 类型与 `subscribe<MsgT>` 不匹配（**静默丢弃**） |
| Python 收不到 C++ 消息 | ① 心跳断了（Master TTL 15 s 过期）；② `--host` 注册成 `0.0.0.0` 导致推不回去（注册地址必须对端可达） |
| 组播发现不到 | ① UDP 11312 被防火墙拦；② 路由器不转 239.x（跨机需开 IGMP/同网段）；③ Windows 首次会打"加入组播组失败"警告，仅本地测试可用 |
| Master 关掉后消息断了 | 预期行为：降级为仅本地投递；改走路径 C 或恢复 Master |
| 一切正常但偶尔丢 | 扇出队列有界 1024、drop_oldest；高频场景请自行加序号去重 |

## 6. 相关文档

- [05 — 节点子系统 API](05_api_node_subsystem.md) §7.1 订阅式收发（同进程/跨进程/新增 API）
- [消息节点设计](../../message_node_design.md) —— Master REST 全量路由
- 实施方案：`docs/compose/plans/2026-11-26-message-node-subscription-pubsub.md`
