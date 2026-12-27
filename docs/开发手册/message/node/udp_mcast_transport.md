# udp_mcast_transport 模块手册

> 模块文件：`include/message/node/udp_mcast_transport.h`（声明）+ `src/message/node/udp_mcast_transport.cpp`（实现）
> 职责：UDP 组播载荷传输——文本 JSON 走单数据报、二进制走 §4.4 分片/重组，承载点云/深度图等大数据；与 HTTP 传输并存。
> 相关：[README.md](../README.md) · [node/fragment_codec.md](./fragment_codec.md)（分片/重组/统计）· [node/transport.md](./transport.md)（基类）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只承载 topic 收发（组播），**不承载 RPC**；小状态 JSON 可继续走 [node/http_transport.md](./http_transport.md)。
- 设计要点（与头注释一致）：
  1. 发送 socket 开 `IP_MULTICAST_LOOP=1`（同机多进程可收）、TTL=1；接收 socket `SO_REUSEADDR` 绑组播端口并 `IP_ADD_MEMBERSHIP`，接收缓冲 4 MB、发送缓冲 4 MB。
  2. 接收线程 100 ms 轮询，顺带清扫 500 ms 重组超时；非本协议数据报（发现公告）按魔数静默跳过。
  3. 发送目标地址启动期解析一次（热路径免解析）；组播接口可显式绑定（回环=限本机）。

## 2. 引入方式与依赖

```cpp
#include "message/node/udp_mcast_transport.h"   // 建议经 DSWY_NODE_ENABLED 构建
```

内部引入：`transport.h`、`fragment_codec.h`（fragment_stats）与 `<atomic>/<cstdint>/<functional>/<memory>/<string>/<vector>`。实现另引 `network/platform.hpp`（winsock2/netinet，**在 windows.h 之前**）、`message/print.hpp`、`message_base.h`；平台 socket 头 `ws2tcpip.h` 或 `<netinet/in.h>/<arpa/inet.h>/<unistd.h>`。链接 `dswy_message_node`。

条件变量口径：本文件正文区统一 #include <debug/debug_config.hpp> 并使用 DSWY_NODE_ENABLED（及需要的 DSWY_HAS_HTTPLIB）；旧名 MYLIB_NODE_ENABLED / MYLIB_HAS_HTTPLIB 由统合头双向兼容，CMake 侧统合入口为 cmake/DSWYDebugConfig.cmake，目标规范名为 dswy_message_node（mylib_message_node 为兼容别名）。

## 3. 类型定义

### `class DSWY_API udp_mcast_transport : public transport`（Pimpl，不可拷贝）

内部 impl 关键成员：`subs_`（id→`sub_entry{topic, binary, text_cb, bin_cb}`）、`reasm_`（重组器）、`stats_`（与重组器**共用同一张统计表**）、socket 句柄、`tx_dest`（启动期解析的发送目标）、`joined`（入组成败）、`seq`（发送序号）、故障注入参数。

内部常量：接收轮询 100 ms、收/发缓冲各 4 MB、单次 recv 缓冲 2048 B、单片发送超时 `kSendTimeoutMs=1000ms`、整帧发送预算 `kSendBatchBudgetMs=3000ms`。

命名空间：头文件与实现 TU 统一为规范名 `MES::node`（STANDARDS §1.4/§7）；旧写法 `message::node` 由 `include/message/message_compat.h` 以 using-directive 再导出，仍可编译。

## 4. API 参考

```cpp
udp_mcast_transport(const std::string& group, std::uint16_t port);
~udp_mcast_transport() override;                      // 调 shutdown()

// transport 接口
void publish(const std::string& topic, const std::string& data) override;
std::uint64_t subscribe(const std::string& topic,
                        std::function<void(const std::string&)> callback) override;
void publish_binary(const std::string& topic,
                    const std::vector<std::uint8_t>& blob) override;
std::uint64_t subscribe_binary(const std::string& topic,
                               std::function<void(std::vector<std::uint8_t>)> callback) override;
void unsubscribe(std::uint64_t id) override;
std::vector<std::string> get_subscribed_topics() const override;
bool supports_binary() const override;                // 恒 true
void advertise_service(const std::string& name,
                       std::function<std::string(const std::string&)> handler) override;
std::string call_service(const std::string& host, int port,
                         const std::string& service_name,
                         const std::string& request, int timeout_ms = 5000) override;
void start() override;
void shutdown() override;
bool is_running() const override;
const char* get_type() const override;                // "udp_mcast"

// 专有
const std::string& get_group() const;
std::uint16_t get_port() const;
bool joined() const;
std::string last_error() const;
fragment_stats& stats();  const fragment_stats& stats() const;
void register_topic(const std::string& topic);
void set_multicast_interface(const std::string& ip);
void set_tx_fault(double drop_rate, bool reorder);
```

关键行为（与实现一致）：

| 函数 | 行为 |
|---|---|
| `start` | ① `prepare_tx_dest` 解析组播地址（失败=启动失败）；② `resolve_iface_addr`（显式接口时解析，失败=启动失败）；③ `open_sender`（LOOP/TTL、`SO_SNDTIMEO=1000ms` **失败即拒启动**、SO_SNDBUF、显式接口时 `IP_MULTICAST_IF` **失败即拒启动**）；④ `open_receiver`（SO_REUSEADDR、SO_RCVBUF、bind、`IP_ADD_MEMBERSHIP`——**入组失败非致命**，`joined=false`）；⑤ 起接收线程 |
| `shutdown` | `running=false` → join 接收线程（100 ms tick 内返回）→ 关 socket → `purge` + `clear_pending`；幂等 |
| `publish`（JSON） | `data.size() > 1368` → 计 `malformed` + `print(_war, …)` 后**丢弃**（JSON 不分片）；否则 `fragment_message(binary=false)` 逐片发送，`add_tx`（`message_done = ok==片数`） |
| `publish_binary` | 任意长度自动分片（128 KB → 96 片）；逐片发送 + `add_tx` |
| `subscribe`/`subscribe_binary` | 登记回调 → `reasm_->register_topic(key)`，返回自增 id |
| `unsubscribe` | 删条目；该 topic 无剩余订阅者时 `unregister_topic`（丢弃未完成消息） |
| `advertise_service`/`call_service` | ⚠️ 空实现/返回 `""`——本 transport 不承载 RPC |
| `set_multicast_interface(ip)` | 仅 `start()` **之前**生效；空串=恢复未指定（内核默认选路） |
| `set_tx_fault(drop_rate, reorder)` | 发送侧故障注入（验收用）：按概率丢片/打乱片序，`drop_rate` 钳到 [0,1] |

接收线程 `recv_loop`：`recvfrom` 得数据报 → `is_fragment_datagram` 查魔数 → `on_datagram` 重组 → 成功则 `dispatch(topic, flags, data)`（按 topic 匹配订阅，binary 分发 `bin_cb`、文本转 `std::string` 分发 `text_cb`，锁外调用）；无数据时每 100 ms `purge()` 一次。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| JSON 超限口径 | ⚠️ 净荷上限是 **1368 B**（`kMaxFragmentBody`，1400 含 32 B 头）；超限报错丢弃、不分片（§4.4） |
| 统计表 | 发送/接收共用 `reassembler` 内的 `fragment_stats`（tx_/rx_ 分字段）；`stats()` 直接暴露 |
| 接口绑定 | 默认不设 `IP_MULTICAST_IF`/`INADDR_ANY`，多网卡主机可能把组播发进局域网（TTL=1 只挡路由转发）；限本机传 `127.0.0.1`（同机多进程仍通、跨机不通） |
| 启动失败语义 | 地址解析/`IP_MULTICAST_IF`/socket/bind 失败 → `start()` 直接返回、`is_running()==false`；`last_error()` 有原因。`IP_ADD_MEMBERSHIP` 失败不致命（`joined()==false`） |
| `set_multicast_interface` 迟调 | `running` 为 true 时直接 return（不生效、不报错） |
| 故障注入 | 仅影响发送路径（`send_batch`），默认全关；用于复现乱序/丢片下重组与超时计数 |
| 性能注释 | 674 片突发耗时与订阅方数量正相关（回环扇出复制），与 SO_SNDBUF 无关（源码注释实测口径） |
| 发送链防卡死（T1） | `SO_SNDTIMEO=1000ms` 给单片 `sendto` 上界；`sock_mtx_` 串行化 `send_datagram` 与 `close_sockets`，避免 shutdown 与发送线程并发时关闭/复用句柄；`seq` 为原子自增，四定时器并发 publish 安全；协议与分片格式不变 |
| 发送失败取证（修复轮） | `send_datagram` 失败（含 `SO_SNDTIMEO` 超时 / socket 未打开 / 预算耗尽）从 MLFG 头解出 `msg_seq`、`frag_idx/frag_count`，打 `[ERR]` 含 socket 错误文本并记入 `last_error()`；日志形如 `<udp_mcast> [ERR] 发送失败 msg_seq=... frag=.../... reason=...` |
| 整帧发送预算（修复轮） | `send_batch` 起算 `kSendBatchBudgetMs=3000ms` 总预算传给 `send_datagram`；预算尾段在 `sock_mtx_` 内收紧单片 `SO_SNDTIMEO` 并在发后恢复，超预算即停本帧余下分片，避免 674 片逐片各 1000ms 造成最坏 674s；持锁顺序与 MLFG 协议不变 |
| `open_sender` 竞态（修复轮） | 发送 socket 的全部 `setsockopt`（含 `SO_SNDTIMEO` / `SO_SNDBUF` / `IP_MULTICAST_IF`）与句柄赋值都在 `sock_mtx_` 内完成；失败路径在锁内直接关闭本句柄（不调 `close_sockets()` 以免重入死锁）；`open_receiver` 同样纳入 `sock_mtx_` |

## 6. 完整示例

```cpp
#include "message/node/udp_mcast_transport.h"
#include <iostream>

int main() {
    MES::node::udp_mcast_transport t("239.255.42.97", 11312);  // ① 组 + 端口
    t.set_multicast_interface("127.0.0.1");                        // ② 限本机（须在 start 前）
    t.start();
    if (!t.is_running()) { std::cout << t.last_error() << "\n"; return 1; }

    t.subscribe("/scan", [](const std::string& s) {                // ③ 文本订阅
        std::cout << s << "\n";
    });
    t.subscribe_binary("/pc", [](std::vector<std::uint8_t> blob) { // ④ 二进制订阅
        std::cout << blob.size() << " bytes\n";
    });
    t.publish("/scan", "{\"n\":1}");
    t.publish_binary("/pc", std::vector<std::uint8_t>(3000, 1));   // 自动分片
    std::cout << t.stats().get("/pc").format() << "\n";            // 统计（归一化键 "pc"）
    t.shutdown();
}
```

## 7. 常见问题

**`joined()` 是 false 还能收数据吗？**
结论：入组失败只影响跨机/跨网卡接收；同机多进程靠组播回环与 `SO_REUSEADDR` 仍可能收到（源码注释口径）。`joined()==false` 时先查 `last_error()`（防火墙/交换机阻断是最常见原因）。

**JSON 消息发不出去？**
结论：超过 1368 B 的 JSON 载荷按 §4.4 规定直接丢弃并打 `_war` 日志（JSON 不分片）；要发大数据用 `publish_binary` 或改走 http 传输。
