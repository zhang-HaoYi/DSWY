# message::node 订阅式收发（仿 ROS）+ 隔离增强 实施计划

> **状态（2026-11-26）：✅ P1 + P2 + P3 已全部实施完成**
> - `test_message_node` **21/21 通过**（含跨进程 Host→Slave 指令 + Slave 回 ack 双向订阅收发断言、Master 关闭降级不崩）
> - 回归：`test_message_bus` 13/13（顺带修复既有并发用例挂死）、`test_message` ✅、`test_message_fmt` 37/37、`test_network` 25/25
> - 各 Task 下方 checkbox 为设计时清单，未逐项回勾

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在不大改现有 API 的前提下：(1) 补上同进程节点间、跨进程节点间的**订阅式收发**（仿 ROS topic pub/sub 组播语义）；(2) 增强"信息不串"的隔离模式，修复订阅生命周期的三个真 bug（UAF、重复投递、topic key 不一致）。

**Architecture:**
- **同进程**：新增进程级单例 `intra_router`（内部复用 `message_tree` Trie），`intra_process_transport` / `queue_transport` 的订阅注册进共享路由，publish 统一走共享路由 → 节点 A 发、节点 B 同 topic 订即收；隔离靠 topic 精确匹配（`+`/`*` 仅订阅串显式包含时生效）。
- **跨进程**：仿 ROS Master 两步——subscriber 向 Master 注册（`/sub/*` 新路由），publisher 侧异步扇出线程按订阅者缓存逐个 `publish_remote`；Master 不可达优雅降级为仅本地投递。
- **隔离加固**：`transport::subscribe` 返回 subscription_id + 新增 `unsubscribe(id)`；`subscriber` 析构真正反注册（修 UAF）、`set_callback` 替换不叠加（修重复投递）；`/msg/` 路由统一 `normalize_name`（修 topic key 不一致）。
- **P3 加成**（additive，不动旧签名）：`set_namespace()` 命名空间隔离、`publish_to()` 按节点名定向组播、UDP 公告附带订阅表（无 Master 模式下按发现的订阅者扇出）。

**Tech Stack:** C++20, nlohmann_json, 现有 message::core（message_tree/message_bus）, network::api（http_server/http_client）, network::discovery::multicast_discovery

## Global Constraints

- 全中文注释
- 蛇形命名法（snake_case）
- 线程安全
- **现有 18 个测试保持全绿**（`test_message_node` 18/18）
- `advertise / subscribe / create / spin / connect_master` 签名不变
- `transport::subscribe` 返回值 `void → uint64_t` 属源码兼容变更（调用方本就忽略返回值）
- 跨进程通讯测试必须通过（含**断言对端确实收到**，不再只断言发送数）

## 现状问题（检测依据，2026-11-26 实测）

| # | 问题 | 位置 | 实测证据 |
|---|------|------|----------|
| 1 | 同进程节点 A→B pub/sub 不通（transport 各自独立，无共享路由） | `src/message/node/node_handle.cpp:37` | `[检测] 跨节点(同进程 A→B 同 topic): 0` |
| 2 | 跨进程 publish 只发本地，订阅式收发出不了本节点 | `src/message/node/http_transport.cpp:44-58` | Host 发 2 条，Slave 从未打印 `收到消息` |
| 3 | `subscribe(host,port,...)` 远程注册是 TODO 空壳 | `src/message/node/http_transport.cpp:66-73` | 代码自证 |
| 4 | `unsubscribe()` 空壳 → 残留捕获 `this` 的 lambda → UAF | `include/message/node/subscriber.h:90-95` | 代码注释自证 TODO |
| 5 | `set_callback` "替换"实为 push → 同消息回调两次 | `include/message/node/subscriber.h:75-81` | 代码自证 |
| 6 | `/msg/` 路由提取 topic 未 normalize | `src/message/node/http_transport.cpp:173-178` | 代码自证 |
| 7 | Master 只登记发布者，无订阅者注册表 | `src/message/node/node_master.cpp:168-249` | 代码自证 |

## 文件结构

| 文件 | 层 | 操作 | 职责 |
|------|-----|------|------|
| `include/message/node/intra_router.h` | node | 新建 | 进程级共享路由（单例，包装 message_tree） |
| `include/message/node/transport.h` | node | 修改 | `subscribe` 返回 uint64_t；新增 `unsubscribe(id)`（默认空）、`get_subscribed_topics()`（默认空） |
| `include/message/node/intra_process_transport.h` + `src/message/node/transport.cpp` | node | 修改 | 订阅注册进 intra_router，跟踪本 transport 的 subscription_id |
| `include/message/node/queue_transport.h` + `src/message/node/queue_transport.cpp` | node | 修改 | 订阅 = 本地 bus 队列 + 共享 router 桥接（保持 per-node spin 语义） |
| `include/message/node/http_transport.h` + `src/message/node/http_transport.cpp` | node | 修改 | 订阅 id 化；Master 订阅注册/心跳；异步扇出线程；`publish_to`；peer 兜底 |
| `include/message/node/subscriber.h` | node | 修改 | 存 id、真正 unsubscribe、set_callback 替换语义 |
| `include/message/node/node_handle.h` + `src/message/node/node_handle.cpp` | node | 修改 | `set_namespace()`、`publish_to()`、connect_master 下发 master、discovery 订阅表接入 |
| `src/message/node/node_master.cpp` | node | 修改 | 新增 `/sub/register`、`/sub/list`、`/sub/unregister`；节点注销连带清订阅 |
| `include/network/core/multicast_discovery.hpp` + `src/network/core/multicast_discovery.cpp` | network | 修改 | 公告附带 `subs` 订阅表；`discovered_node.subs` |
| `tests/message/test_message_node.cpp` | test | 修改 | 隔离检测断言升级 + 新增用例 |

---

### Task 1: 同进程共享路由（P1-a）

**Files:**
- Create: `include/message/node/intra_router.h`
- Modify: `include/message/node/transport.h`, `include/message/node/intra_process_transport.h`, `src/message/node/transport.cpp`, `include/message/node/queue_transport.h`, `src/message/node/queue_transport.cpp`

**步骤:**

- [ ] **Step 1: intra_router.h** — 单例包装 `message::core::message_tree`：
  - `subscribe(pattern, cb) → uint64_t`（内部 lambda 忽略 tree 的 topic 形参）
  - `unsubscribe(id)` / `publish(topic, data)` / `match_count(topic)`
- [ ] **Step 2: transport 接口**
  - `virtual uint64_t subscribe(...) = 0;`
  - `virtual void unsubscribe(uint64_t id) { (void)id; }`（默认空，向后兼容）
  - `virtual std::vector<std::string> get_subscribed_topics() const { return {}; }`
- [ ] **Step 3: intra_process_transport**
  - `subscribe` → `intra_router::instance().subscribe`，本 transport 记录 `id → pattern`
  - `unsubscribe(id)` → router 注销 + 本表移除
  - `publish` → `intra_router::instance().publish`
  - `shutdown` → 反注册本 transport 全部订阅（防 UAF、防跨测试泄漏）
  - `get_subscriber_count` → 统计本 transport 自己的订阅（语义不变）
- [ ] **Step 4: queue_transport**（保持 per-node spin）
  - `subscribe(topic, cb)` → ① `bus_->subscribe`（本节点队列）② `intra_router::subscribe` 桥接 lambda：`[this](data){ bus_->publish(topic, data); }`；记录 bus_id → router_id 映射
  - `unsubscribe(bus_id)` → 两侧注销
  - `publish` → 走共享 router（回流进各节点自己的 bus）
  - `shutdown` → 先注销全部 router 桥接，再 `bus_->shutdown()`

**验收:** `test_intra_process_*`、`test_queue_transport_*` 全绿；隔离检测用例 A→B 变为互通。

---

### Task 2: 订阅生命周期与 topic key 加固（P1-b）

**Files:**
- Modify: `include/message/node/subscriber.h`, `src/message/node/http_transport.cpp`

**步骤:**

- [ ] **Step 1: subscriber.h**
  - 新增 `uint64_t sub_id_`；`do_subscribe` 保存返回 id
  - `unsubscribe()` → 真调 `transport_->unsubscribe(sub_id_)`；移动构造/赋值把源 `sub_id_` 置 0（防双重注销）
  - `set_callback` → 已订阅时先 `unsubscribe()` 再重新订阅（替换语义，修重复投递）
- [ ] **Step 2: http_transport 本地订阅 id 化**
  - `local_subscribers_` 条目带 id；新增 `sub_id_to_topic_`、`next_sub_id_`
  - `subscribe` 返回 id；新增 `unsubscribe(id)` 实现
  - `/msg/` 路由提取 topic 后统一过 `normalize_name()`
  - `publish` / `/msg/` 分发遍历带 id 条目

**验收:** 新用例：unsubscribe 后再 publish 回调不再触发；set_callback 二次设置后旧回调零次、新回调一次。

---

### Task 3: 跨进程订阅注册 + 异步扇出（P2）

**Files:**
- Modify: `src/message/node/node_master.cpp`, `include/message/node/http_transport.h`, `src/message/node/http_transport.cpp`, `src/message/node/node_handle.cpp`

**步骤:**

- [ ] **Step 1: node_master 订阅者注册表**
  - `sub_info {topic, node_name, node_host, node_port, last_seen_ms}`
  - `POST /sub/register`（按 node+topic upsert + 刷新 last_seen）
  - `GET /sub/list?topic=xxx`（返回 TTL 内的条目；空 topic 返回全部）
  - `DELETE /sub/unregister?topic=&node=`
  - TTL = 15s；`DELETE /node/unregister` 连带清该节点订阅
- [ ] **Step 2: http_transport Master 接入**
  - 新增 `set_master(host, port, node_name)`（由 `node_handle::connect_master` 调用，内部方法）
  - `subscribe` → 本地注册 + 置 `need_register_`（worker 500ms 内向 Master `POST /sub/register` 心跳重发，每 5s 一轮）
  - `unsubscribe` → 向 Master 注销
  - 新增 `my_topics_` 集合
- [ ] **Step 3: 异步扇出线程**
  - `publish()` = 现有本地分发（原样）+ 入有界队列（容量 1024，drop_oldest）
  - worker：每 5s `GET /sub/list` 全量刷新订阅缓存（按 topic 分组，**排除自身 host:port**）；缓存刷新失败 → 清缓存（= 降级仅本地）
  - 有消息项 → 查缓存 → 逐个 `publish_remote(host, port, topic, data)`（复用现有带重试 http_post，全部在 worker 线程，热路径零阻塞）
  - `shutdown()` → 停 worker、向 Master 注销全部订阅
- [ ] **Step 4: 优雅降级**
  - 未 `connect_master` 或 Master 挂掉：行为 = 今天（仅本地），不崩不卡

**验收:** 新增跨进程用例：Slave 订阅 → Host 发布 → Slave 收到并回 ack → Host 计数断言；Master 关闭后再 publish 不崩。

---

### Task 4: P3 加成（additive API）

**Files:**
- Modify: `include/message/node/node_handle.h`, `src/message/node/node_handle.cpp`, `src/message/node/http_transport.*`

**步骤:**

- [ ] **Step 1: `set_namespace(ns)`** — 存 ns；`advertise/subscribe/advertise_service/create_service_client` 经 `qualify(topic)` 加前缀（默认空 = 零行为变化）
- [ ] **Step 2: `publish_to(node_names, topic, msg)`** — 经 Master `GET /node?name=` 解析端点 → 跳过自身 → 循环 `publish_remote`，返回成功数；非 http transport 或无 Master 返回 0
- [ ] **Step 3: UDP 公告订阅表**
  - `multicast_discovery`：新增 topics provider 回调，公告 JSON 附带 `subs: [...]`；`discovered_node.subs`
  - `node_handle::enable_multicast_discovery` 把 `transport->get_subscribed_topics()` 接为 provider
  - `http_transport` 新增 `set_peer_provider(fn)`：无 Master 缓存时，按发现节点的 `subs` 是否含该 topic 扇出（无 Master 模式兜底）

**验收:** namespace 用例（`/r1/cmd` 收、`/cmd` 零）；`publish_to` 定向用例；组播发现用例断言 `subs` 字段。

---

### Task 5: 测试验收

**Files:**
- Modify: `tests/message/test_message_node.cpp`

- [ ] **Step 1:** 隔离检测用例断言升级：A→B 同 topic `== 2`（互通）、不相关 topic `== 0`（不串）
- [ ] **Step 2:** unsubscribe / set_callback 生命周期用例
- [ ] **Step 3:** 跨进程 Host/Slave 真实收发 + ack 断言（替换"只断言 msg_sent"的假测试）
- [ ] **Step 4:** namespace / publish_to / 发现订阅表用例
- [ ] **Step 5:** 全量构建 + `test_message_node` 全绿（18 老 + 新增）

---

## 风险与回滚

| 风险 | 缓解 |
|------|------|
| `transport` 虚函数签名变化需全量重编 | 静态库全树内，一次 Debug 构建验证 |
| 扇出 N 次 HTTP POST 放大 | 异步队列 + 订阅缓存 + drop_oldest 有界队列 |
| 共享路由引入跨测试泄漏 | transport `shutdown()` 强制反注册自有订阅 |
| 并发 unsubscribe vs 回调执行 | 与现有实现同级风险（回调列表先复制再执行），不扩大 |
| multicast 公告体积增大 | 仅 topic 字符串数组，公告 1s/次，可忽略 |
