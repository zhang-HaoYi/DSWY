# UDP 组播载荷传输层（udp_mcast_transport）

> 模块文件：`include/message/node/udp_mcast_transport.h` + `src/message/node/udp_mcast_transport.cpp`
> 归属：方案 §4.3 反哺归属表「分片/重组传输层 → message」（T5 引入）
> 交叉链接：[message README](./README.md)、[08_api_fragment_codec.md](./08_api_fragment_codec.md)、[10_api_typed_payload.md](./10_api_typed_payload.md)、[05_api_node_subsystem.md](./05_api_node_subsystem.md)

目录

1. [定位：为什么需要它](#1-定位为什么需要它)
2. [与 http_transport 的分工](#2-与-http_transport-的分工)
3. [API 参考](#3-api-参考)
4. [实现要点](#4-实现要点)
5. [node_handle 集成](#5-node_handle-集成)
6. [故障注入接口（验收用）](#6-故障注入接口验收用)
7. [实测取证数据](#7-实测取证数据)
8. [常见问题](#8-常见问题)

## 1. 定位：为什么需要它

既有跨进程形态是 `http_transport`：本地订阅者同步分发 + 异步扇出线程对远程订阅者**逐个 HTTP POST**。它能承载小状态 JSON，但**不承载 §4.4 的 UDP 分片**——HTTP 请求体放着 128 KB 点云既不合规范也没有丢弃率可观测性。

`udp_mcast_transport` 实现同一个 `transport` 接口，但载荷走「组播组 + §4.4 分片/重组」：

| 能力 | 实现 |
|---|---|
| 文本载荷（JSON） | ≤`kMaxFragmentBody`(1368 B) 单数据报；**超限报错丢弃**（§4.4：JSON 不分片） |
| 二进制载荷 | 任意长度自动分片（每片净荷 ≤1368 B；示例点云帧 120016 B = 88 片） |
| 接收 | 加入组播组 → 收片 → 重组 → 按订阅回调 |
| 统计 | 按 topic 的片数/重组数/超时/版本/CRC/丢弃率，供终端页显示 |
| 不提供 | RPC（`advertise_service` 空实现，RPC 请用 `http_transport`）、重传、拥塞控制 |

## 2. 与 http_transport 的分工

**并存、不替代。** 同一 topic 只绑定一种 transport（由 `advertise_typed` / `subscribe_typed` 的 `transport_override` 参数在调用点决定）：

| 载荷类别 | 推荐 transport | 依据 |
|---|---|---|
| odom / battery / tf / 心跳 / 返航点 / 快捷指令（小状态 JSON） | `http_transport`（节点缺省） | §4.4「小状态 → JSON」，一个数据报内 |
| scan / pointcloud / depth / map / costmap / path（含数组/栅格，>1 KB） | `udp_mcast_transport` | §4.4「结构化且 >1 KB 或含数组/栅格 → 二进制模板」 |

示例侧的实际分配（`examples/Robot Control/src/net/data_bridge.h`）就是这张表的落地。

## 3. API 参考

```cpp
namespace message::node {

class MYLIB_API udp_mcast_transport : public transport {
public:
    udp_mcast_transport(const std::string& group, std::uint16_t port);   // 如 239.255.42.97, 14550
    ~udp_mcast_transport() override;

    // ---- transport 接口 ----
    void publish(const std::string& topic, const std::string& data) override;
    std::uint64_t subscribe(const std::string& topic,
                            std::function<void(const std::string&)> callback) override;
    void publish_binary(const std::string& topic,
                        const std::vector<std::uint8_t>& blob) override;
    std::uint64_t subscribe_binary(
        const std::string& topic,
        std::function<void(std::vector<std::uint8_t>)> callback) override;
    void unsubscribe(std::uint64_t id) override;
    std::vector<std::string> get_subscribed_topics() const override;
    bool supports_binary() const override;          // 恒 true

    void advertise_service(const std::string&, std::function<std::string(const std::string&)>) override;
    std::string call_service(const std::string&, int, const std::string&,
                             const std::string&, int = 5000) override;   // 恒返回 ""
    void start() override;
    void shutdown() override;
    bool is_running() const override;
    const char* get_type() const override;          // "udp_mcast"

    // ---- 专有接口 ----
    const std::string& get_group() const;
    std::uint16_t get_port() const;
    bool joined() const;                 // IP_ADD_MEMBERSHIP 是否成功
    std::string last_error() const;      // 首个失败原因（绑定/加入）
    fragment_stats& stats();             // 与 reassembler 共用同一张表
    const fragment_stats& stats() const;
    void register_topic(const std::string& topic);
    // T10 新增：指定出口/入组接口，默认空串 = 内核选路与历史一致；
    // 必须在 start() 前调用；显式指定后解析/setsockopt 失败使 start() 失败；
    // 传 127.0.0.1 限定本机回环，传物理网卡地址恢复跨机
    void set_multicast_interface(const std::string& ip);
    void set_tx_fault(double drop_rate, bool reorder);   // 验收用故障注入
};

} // namespace message::node
```

## 4. 实现要点

**socket 布局**（两个 fd，职责分离）：

| fd | 设置 | 用途 |
|---|---|---|
| `send_sock` | `IP_MULTICAST_LOOP=1`、`IP_MULTICAST_TTL=1`、`IP_MULTICAST_IF`（仅调用方显式指定时）、`SO_SNDBUF=4 MB` | 单播到组播组；同机多进程靠 LOOP 收到；出口接口默认由内核选路，显式指定时锁定 |
| `recv_sock` | `SO_REUSEADDR`、`SO_RCVBUF=4 MB`、recv 超时 100 ms、`IP_ADD_MEMBERSHIP`（`imr_interface` 仅显式指定时绑定回环，未指定时取 `INADDR_ANY` 由内核选路） | 绑定组播端口收片 |

**T11 内部常量说明**：发送 socket 设 `SO_SNDBUF=4 MB`。头文件未暴露对应公开接口（本项纯内部），实测对回环组播耗时**无改善**——674 片突发 0 订阅方 8.12 ms / 4 MB 9.13 ms，3 订阅方 221 ms / 110 ms，耗时由**订阅方数量**决定而非缓冲（见 §7 取证）；保留无害。

**分层原则（T10）**：库层默认语义零变化——不传接口时与 HEAD 等价（内核按默认路由选路），通用库的跨机能力不受影响；是否把组播限定在本机回环，由**调用方**（Robot Control）通过 `set_multicast_interface("127.0.0.1")` / `enable_udp_mcast(group, port, iface)` 显式指定。这样「通用库跨机」与「示例本机隔离」两层各自成立，互不污染。

**接收线程**（`start()` 拉起，`shutdown()` join）：

```
while (running) {
    recvfrom(recv_sock, buf, 2048)      // 100 ms 超时
    if (got > 0 && is_fragment_datagram(buf, got))
        if (reasm.on_datagram(...))      // 整消息就绪
            dispatch(topic, flags, data)  // 按订阅表回调（binary / text 分流）
    else
        每 100 ms 调 reasm.purge()        // 空闲时也保证 500 ms 超时生效
}
```

**回调线程语义**：`dispatch` 在**接收线程**上执行订阅者回调（锁外调用，先拷回调列表）。因此回调里**不得阻塞**，也不得直接操作 GL/UI —— 示例侧的 `data_bridge` 只做「解析 + 加锁写快照」，主线程每帧再 `pump()` 取走。

**topic 归一化**：`subscribe` / `publish` 内部 `normalize_name()` 去前导 `/`，`reassembler` 注册的也是归一化名；两侧一致才收得到。

**组播加入失败不是致命错误**：`IP_ADD_MEMBERSHIP` 失败（防火墙/交换机阻断）时 `joined()=false`、`last_error()` 有说明，socket 仍可用（同机多进程单播回环场景可正常工作）。示例程序的日志会写 `joined=yes/NO` 供检查点取证。

## 5. node_handle 集成

```cpp
auto node = message::node::node_handle::create("sim_robot_node", "127.0.0.1", 0);
node->enable_multicast_discovery(group, port);       // 发现公告（既有能力）
node->enable_multicast_discovery(group, port, "127.0.0.1"); // T10 三参重载：把发现链路限定本机回环
const bool ok = node->enable_udp_mcast(group, port); // §4.4 载荷通道（T5 新增，两参=内核选路）

// T10 三参重载：Robot Control 显式绑回环，避免组播上物理网卡干扰局域网
const bool ok2 = node->enable_udp_mcast(group, port, "127.0.0.1");
auto mcast = node->get_mcast_transport();            // shared_ptr<transport>，未启用返回 nullptr

// 大数据走组播（二进制轨）
auto cloud_pub = node->advertise_typed<cloud_msg>("/robot_control/pointcloud", mcast);
auto cloud_sub = node->subscribe_typed<cloud_msg>(
    "/robot_control/pointcloud", [](const cloud_msg& m) { /* ... */ }, mcast);

// 小状态走节点缺省 transport（http，JSON 轨）
auto odom_pub = node->advertise_typed<nlohmann::json>("/robot_control/odom");
```

启用后 `enable_udp_mcast` 还会把组播订阅并入发现公告的 `subs` 表（主 transport 订阅 ∪ 组播订阅），无 Master 模式下对端据此判断谁在收。

**接口绑定说明（T10）**：`set_multicast_interface` 是 transport 侧底层入口，`enable_udp_mcast(group, port, iface)` 是 node_handle 侧封装——后者内部把 `iface_ip` 转成前者的调用，二者语义一致。三参重载均为 additive：两参版本保持原语义（内核选路），未启用时 `get_mcast_transport()` 返回 `nullptr`。示例侧 Robot Control 走三参重载显式传 `127.0.0.1`，把组播（发现 + 载荷两通道）锁在本机回环；真实硬件节点跨机部署时改传物理网卡地址即可。

## 6. 故障注入接口（验收用）

```cpp
void set_tx_fault(double drop_rate, bool reorder);
```

- `drop_rate`：每片丢弃概率 [0,1]
- `reorder`：每批分片发送前打乱顺序

用途：§4.4 规定 UDP 尽力而为、不重传，接收侧必须能「发现丢片 → 超时丢弃并计数」。该开关让发送端稳定复现两种情形，无需真制造网络丢包：

```powershell
sim_robot_node.exe --duration 28 --drop-rate 0.02 --reorder
```

实测（2% 丢片 + 乱序，`examples/Robot Control/logs/run9_ui.log`）：

```
topic=robot_control/scan       rx_frag=208  reassembled=100 timeout=8  drop_rate=7.41%
topic=robot_control/depth      rx_frag=476  reassembled=45  timeout=9  drop_rate=16.67%
topic=robot_control/pointcloud rx_frag=4659 reassembled=12  timeout=41 drop_rate=77.36%
```

片数越多的消息越容易被任一片丢失拖成整消息超时（点云 88 片 ⇒ `1-(1-0.02)^88 ≈ 83%` 的理论丢弃率，实测 77.36% 与之相符）。**乱序不影响正确性**：`reassembled` 仍在增长、字节完全一致。

## 7. 实测取证数据

T5 修复轮重跑（两进程：`sim_robot_node --duration 30` + `rocore --smoke 500`，日志
`examples/Robot Control/logs/fix1_sim.log`、`fix1_ui.log`）。下表每个数字都能在对应日志里 grep 到：

| 项 | 实测 | 日志依据 |
|---|---|---|
| 组播加入 | `group=239.255.42.97:14550 joined=yes` | `fix1_ui.log` / `fix1_sim.log` 每 5 s 一行 |
| pointcloud（120016 B / **88 片**） | `rx_frag=4488 reassembled=51 drop_rate=0.00%`（4488 = 51 × 88） | `fix1_ui.log` 末次 `[frag]` 块 |
| scan（2020 B / **2 片**） | `rx_frag=202 reassembled=101 drop_rate=0.00%`（202 = 101 × 2） | 同上 |
| depth（12308 B / **9 片**） | `rx_frag=450 reassembled=50 drop_rate=0.00%`（450 = 50 × 9） | 同上 |
| 错误计数 | `crc=0 malformed=0 oversize=0 version=0 evicted=0 timeout=0` 全表 | 同上 |
| 应用层解析 | `[bridge] 最终统计: … parse_failed=0` | `fix1_ui.log` 收尾行 |
| UI 帧率（含 3D） | 全程 ≥ target 30（本次 8 次 `[fps]` 采样区间 55.6–70.5 fps） | `fix1_ui.log` 的 `[fps]` 行 |

历史轮次的同类取证见 `examples/Robot Control/logs/run13_ui.log`（pointcloud
`rx_frag=6701 reassembled=76`、scan `rx_frag=306 reassembled=153`）。**注意**：早期
手册引用的 `run8_ui.log` 并不存在，相关数字已按实测日志更正（T5 修复轮）。

**T10/T11 追加取证（组播回环分层绑定与发送缓冲否证）**：

| 项 | 结论 | 证据 |
|---|---|---|
| ① 用户现场绑定回环效果 | 显式 `set_multicast_interface("127.0.0.1")` 后 py 侧帧率 **+3**，且无物理网卡泄漏流量（组播不再外泄局域网） | 用户现场实测反馈（本机不具多网卡同 metric 环境，见③） |
| ② T11 否证 `SO_SNDBUF` | 674 片突发：**0 订阅方** 8.12 ms / 4 MB 9.13 ms；**3 订阅方** 221 ms / 110 ms——耗时随订阅方数量变化、与发送缓冲大小无稳定关联；「加大 SNDBUF 可提速」假设被否证，保留 4 MB 无害 | T11 本地基准日志（见 `examples/Robot Control/logs/` 基准条目） |
| ③ T11 遗留科学问题 | 泄漏机制在本机未能复现（无同 metric 双网卡现场），但用户现场现象与修复效果真实；文档如实记录——**机制未完全坐实，修复效果已验证** | 用户现场 + 本机复现尝试双重记录 |

> 说明：耗时与订阅方数量相关这一结论与 §4「回调在接收线程同步执行」一致——订阅方越多，接收线程逐个回调 + 重组开销越大，瓶颈在接收/消费侧而非发送缓冲。

## 8. 常见问题

**Q：为什么 `publish()` 传 >1368 B 的 JSON 会丢？**
A：§4.4 明确「JSON 走既有单数据报（≤1400 B 上限，超限报错而非分片）」。这 1400 B 是
**含 32 B 分片头**的数据报上限，故 JSON 净荷上限实际是扣头后的 `kMaxFragmentBody` = 1368 B。
超过会打一条 `<udp_mcast> JSON 载荷超单数据报净荷上限已丢弃` 警告（含 `bytes=` 与 `cap=`）
并计入 `malformed_dropped`。大数据请用 `publish_binary` / 模板二进制轨。

**Q：`stats()` 里 tx 和 rx 会互相覆盖吗？**
A：不会。同一张表内 `tx_*` 与 `rx_*` 是不同字段。但**必须共用同一张表**（`stats_ = &reasm_->stats()`），各开一份会让 `transport::stats()` 看不到 rx 计数。

**Q：为什么接收线程要自己 `purge()`？**
A：`on_datagram` 只在收到包时顺带清扫。若最后一片丢失且此后无包到达，没有单独的清扫点就永远不会计 `timeout_dropped`。接收线程按 100 ms tick 调 `purge()` 补上这个缺口。

**Q：服务（RPC）为什么不可用？**
A：本 transport 只负责 topic 收发。`advertise_service` 是空实现、`call_service` 恒返回 `""`。RPC 请用 `http_transport`；`transport::create("…")` 注册位是 §4.4 预留的扩展点。

**Q：为什么要显式设 `IP_MULTICAST_IF` 而不依赖默认路由？**
A：本机多网卡（以太网 + WLAN metric 相同）时，内核不保证把组播出口选在回环——可能走物理网卡进入局域网，干扰局域网设备。`IP_MULTICAST_TTL=1` 只限制跨路由器，**不阻止上局域网**（同网段仍在 TTL 内）。因此示例侧用 `set_multicast_interface("127.0.0.1")` / `enable_udp_mcast(group, port, "127.0.0.1")` 显式锁定回环；库默认仍走内核选路，跨机能力不受影响（见 §4 分层原则）。
