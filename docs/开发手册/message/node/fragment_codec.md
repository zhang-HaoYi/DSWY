# fragment_codec 模块手册

> 模块文件：`include/message/node/fragment_codec.h`（声明）+ `src/message/node/fragment_codec.cpp`（实现）
> 职责：二进制载荷分片/重组编解码——32 B 网络序分片头、CRC-32 校验、重组状态机与按 topic 统计（纯逻辑，无 socket/线程）。
> 相关：[README.md](../README.md) · [node/udp_mcast_transport.md](./udp_mcast_transport.md)（真实收发方）· [node/typed_payload.md](./typed_payload.md)（载荷轨道）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [常量与类型定义](#3-常量与类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：只做编解码与重组状态机；真正的收发在 [node/udp_mcast_transport.md](./udp_mcast_transport.md)。可单测（`tests/message/test_message_fragment.cpp`）。
- 设计要点（§4.4 硬规范，逐字实现）：
  1. 单条 UDP 数据报净荷 ≤ 1400 B（**含 32 B 分片头**），单片净荷上限 `kMaxFragmentBody=1368 B`。
  2. 重组按 `(topic_hash, msg_seq)` 聚合，乱序按 `frag_idx` 归位；500 ms 未收齐整消息丢弃并计数。
  3. 重组缓冲上限 16 MB，超限淘汰最老未完成消息；version 不匹配丢弃并计数；不重传（尽力而为）。
  4. `crc32` 覆盖**本片净荷**（不是整消息），坏片就地发现。

## 2. 引入方式与依赖

```cpp
#include "message/node/fragment_codec.h"
```

内部引入：`../../config.hpp`（`MYLIB_API`）与 `<cstddef>/<cstdint>/<functional>/<map>/<mutex>/<string>/<unordered_map>/<vector>`；实现另引 `message_base.h`（`normalize_name`）与 `<algorithm>/<chrono>/<cstdio>/<cstring>`。链接 `mylib_message_node`。

## 3. 常量与类型定义

### 3.1 常量（`inline constexpr`）

| 常量 | 值 | 含义 |
|---|---|---|
| `kFragmentMagic` | `0x4D4C4647`（'MLFG'） | 分片头魔数 |
| `kFragmentVersion` | `1` | 头格式版本，变更即升版 |
| `kFragmentHeaderSize` | `32` | 固定头长 |
| `kMaxDatagramPayload` | `1400` | 单数据报上限（含头） |
| `kMaxFragmentBody` | `1368` | 单片净荷上限（=1400-32），发送/接收两侧口径必须一致 |
| `kReassemblyTimeoutMs` | `500` | 重组超时 |
| `kReassemblyBufferLimit` | `16*1024*1024` | 重组缓冲上限 |
| `kFragmentFlagFragmented` | `0x01` | flags bit0：分片 |
| `kFragmentFlagBinary` | `0x02` | flags bit1：二进制载荷（0=文本/JSON） |

### 3.2 分片头 `struct fragment_header`（内存态；网络上大端）

| 偏移 | 长度 | 字段 | 说明 |
|---|---|---|---|
| 0 | 4 | `magic` | `'MLFG'` |
| 4 | 1 | `version` | 固定 1 |
| 5 | 1 | `flags` | bit0 分片、bit1 二进制 |
| 6 | 4 | `topic_hash` | FNV-1a 32 位 topic 哈希 |
| 10 | 4 | `msg_seq` | 发送端单调递增消息序号 |
| 14 | 2 | `frag_idx` | 本片下标（0 起） |
| 16 | 2 | `frag_count` | 总片数（1=未分片） |
| 18 | 4 | `payload_len` | 本片净荷字节 |
| 22 | 4 | `total_len` | 整消息净荷字节 |
| 26 | 4 | `crc32` | 本片净荷 CRC-32（IEEE 802.3） |
| 30 | 2 | `reserved` | 置 0，凑满 32 B |

### 3.3 统计 `struct topic_fragment_stats`

| 字段 | 计数对象 |
|---|---|
| `tx_messages` / `tx_fragments` / `tx_bytes` | 发送整消息数 / 片数 / 净荷字节 |
| `rx_fragments` | 收到的片数（含重复片） |
| `reassembled` | 重组成功的整消息数 |
| `timeout_dropped` / `evicted` | 整消息级丢弃（超时 / 缓冲淘汰） |
| `version_dropped` / `crc_failed` / `malformed_dropped` / `oversize_dropped` / `duplicate_fragments` | 片级错误（不进丢弃率分子） |

`drop_rate()` = `(timeout_dropped + evicted) / (reassembled + timeout_dropped + evicted)`，无消息时 0。
`format()`：一行 `topic=… tx_msg=… … drop_rate=…%` 文本。

`class fragment_stats`：线程安全（`std::mutex`）按 topic（归一化键）记账表；`add_tx/add_rx_fragment/add_reassembled/add_duplicate/add_timeout_dropped/add_version_dropped/add_crc_failed/add_malformed/add_oversize/add_evicted`、`snapshot()`（`std::map` 序）、`get(topic)`（不存在返回全 0）、`clear()`。

## 4. API 参考

### 4.1 基础工具

```cpp
MYLIB_API std::uint32_t crc32(const std::uint8_t* data, std::size_t len) noexcept;
MYLIB_API std::uint32_t topic_hash(const std::string& topic) noexcept;
inline std::string fragment_topic_key(const std::string& topic);
MYLIB_API void encode_header(const fragment_header& h, std::uint8_t* out) noexcept;
MYLIB_API bool decode_header(const std::uint8_t* in, std::size_t len,
                             fragment_header& out) noexcept;
inline bool is_fragment_datagram(const std::uint8_t* in, std::size_t len) noexcept;
```

| 函数 | 行为 |
|---|---|
| `crc32` | IEEE 802.3 反射多项式 `0xEDB88320`，查表实现 |
| `topic_hash` | 先 `normalize_name` 再 FNV-1a（basis `2166136261`、prime `16777619`），`"/a"` 与 `"a"` 同哈希 |
| `fragment_topic_key` | 去全部前导 `/`（与 `normalize_name` 等价），统计表/重组器键 |
| `decode_header` | `false` = 长度不足或 magic 不符（调用方计畸形） |
| `is_fragment_datagram` | 只查前 4 字节 magic；用于同端口上混跑的发现公告（裸 JSON）静默跳过 |

### 4.2 分片

```cpp
using datagram_list = std::vector<std::vector<std::uint8_t>>;
MYLIB_API std::size_t fragment_message(const std::string& topic, std::uint32_t msg_seq,
                                       bool binary, const std::uint8_t* data,
                                       std::size_t len, datagram_list& out);
```

流程（与实现一致）：片数 `ceil(len/1368)`（空消息 1 片；超 `0xFFFF` 片截断到 65535，调用方应先拒绝）→ 逐片写头（`frag_count>1` 置分片位、`binary` 置 bit1）→ 拼数据报（≤1400 B）**追加**进 `out` → 返回片数。

### 4.3 `class MYLIB_API reassembler`

```cpp
using clock_fn = std::function<std::int64_t()>;   // 毫秒时钟（可注入假时钟）
explicit reassembler(clock_fn clock = nullptr,
                     std::size_t buffer_limit = kReassemblyBufferLimit,
                     std::int64_t timeout_ms = kReassemblyTimeoutMs);

void register_topic(const std::string& topic);     // 重复注册幂等
void unregister_topic(const std::string& topic);   // 同时丢弃其未完成消息
void clear_pending();                              // 不清注册与统计
bool on_datagram(const std::uint8_t* datagram, std::size_t len,
                 std::vector<std::uint8_t>& out_data, std::uint8_t& out_flags,
                 std::string* out_topic = nullptr);
std::size_t purge();                               // 清扫超时，返回丢弃条数
std::size_t pending_count() const;
std::size_t pending_bytes() const;
fragment_stats& stats();  const fragment_stats& stats() const;
std::size_t buffer_limit() const;
std::int64_t timeout_ms() const;
```

`on_datagram` 处理流程（与实现一致，失败点→统计）：

| 步骤 | 失败点 | 返回 | 统计 |
|---|---|---|---|
| ① | `decode_header` 失败 | false | `malformed`（topic 键 `<bad-header>`） |
| ② | topic 未注册 | false | **静默跳过**（订阅过滤，不算错误） |
| ③ | `version != 1` | false | `version_dropped` |
| ④ | `payload_len > 1368` | false | `oversize`（片级） |
| ⑤ | `frag_count==0` / `frag_idx>=frag_count` / `len < 32+payload_len` | false | `malformed` |
| ⑥ | 本片 CRC 不符 | false | `crc_failed` |
| ⑦ | 同 key 片数/`total_len` 与首片不一致 | false | `malformed` |
| ⑧ | 重复片（`got[idx]` 已置） | false | `duplicate` |
| ⑨ | 收齐但拼装长度 ≠ `total_len` | false | `malformed` |
| 成功 | 未分片直接产出 / 收齐产出 | true | `reassembled` |

其余：每次成功路径前 `purge_locked(now)` 顺带清扫超时；缓冲超限时 `evict_if_needed_locked` 按 `first_ms` 淘汰最老未完成消息并计 `evicted`。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 丢弃率口径 | 分子只含**整消息级**丢弃（超时/淘汰）；坏片单列计数，不推高丢弃率 |
| 不变式 | 任一路径产出的每条数据报 ≤ `kMaxDatagramPayload(1400)`；发送切片与接收校验都用 `kMaxFragmentBody`（否则 1369–1400 B 区间会形成"发送放行、接收判畸形"的黑洞，实测修复过） |
| 超时基线 | 用 `first_ms`（首片到达时间）计龄，`purge` 阈值 `>= timeout_ms` |
| `key_type` | `(topic_hash << 32) | msg_seq` |
| 未注册 topic | 直接丢弃（也是订阅过滤），**不计任何统计** |
| `msg_seq` 由发送端单调递增 | 复用 seq + 不同载荷会被当作同消息的片合并/判不一致（malformed） |

## 6. 完整示例

```cpp
#include "message/node/fragment_codec.h"
#include <iostream>

int main() {
    using namespace message::node;
    // ① 发送侧分片
    std::vector<std::uint8_t> payload(3000, 0xAB);
    datagram_list dgrams;
    std::size_t n = fragment_message("robot/pc", 1, true, payload.data(), payload.size(), dgrams);

    // ② 接收侧重组
    reassembler r;
    r.register_topic("robot/pc");
    std::vector<std::uint8_t> out;
    std::uint8_t flags = 0;
    for (const auto& d : dgrams) {
        if (r.on_datagram(d.data(), d.size(), out, flags)) {
            std::cout << "assembled " << out.size() << " bytes\n";
        }
    }
    std::cout << "fragments=" << n << " " << r.stats().get("robot/pc").format() << "\n";
}
```

预期输出：

```text
assembled 3000 bytes
fragments=3 topic=robot/pc tx_msg=0 tx_frag=0 tx_bytes=0 rx_frag=3 reassembled=1 timeout=0 version=0 crc=0 malformed=0 oversize=0 evicted=0 dup=0 drop_rate=0.00%
```

## 7. 常见问题

**怎么统计丢包率？**
结论：用 `stats().get(topic).drop_rate()`——只算整消息级丢弃（超时 + 淘汰）；片级错误（version/crc/malformed/oversize/duplicate）看各自的计数器。依据：`topic_fragment_stats::drop_rate` 的分子定义（§3.3）。

**发现公告和载荷共用组播端口会互相污染统计吗？**
结论：不会。接收侧先 `is_fragment_datagram` 查 magic，非本协议数据报静默跳过、不计分片统计。
