# 分片/重组传输编解码（fragment_codec）

> 模块文件：`include/message/node/fragment_codec.h` + `src/message/node/fragment_codec.cpp`
> 归属：方案 §4.3 反哺归属表「分片/重组传输层 → message」（T5 引入）
> 交叉链接：[message README](./README.md)、[05_api_node_subsystem.md](./05_api_node_subsystem.md)、[09_api_udp_mcast_transport.md](./09_api_udp_mcast_transport.md)、[10_api_typed_payload.md](./10_api_typed_payload.md)

目录

1. [定位与边界](#1-定位与边界)
2. [§4.4 传输规范（逐字口径）](#2-4-4-传输规范逐字口径)
3. [分片头字段表](#3-分片头字段表)
4. [API 参考](#4-api-参考)
5. [重组状态机](#5-重组状态机)
6. [统计口径与丢弃率](#6-统计口径与丢弃率)
7. [行为详解与已知坑](#7-行为详解与已知坑)
8. [完整示例](#8-完整示例)
9. [单测覆盖](#9-单测覆盖)

## 1. 定位与边界

本头只做**编解码与重组状态机**：不依赖 socket、不依赖 thread、不引入第三方库，因而可直接单测（`tests/message/test_message_fragment.cpp`）。真正的网络收发在 [udp_mcast_transport](./09_api_udp_mcast_transport.md)；同进程大数据走 `intra_process_transport` 共享 buffer，**不经本层分片**。

| 职责 | 在本层 | 不在本层 |
|---|---|---|
| 32 B 分片头编解码（网络字节序） | ✅ | |
| 消息切片、CRC 计算 | ✅ | |
| 乱序归位、超时丢弃、缓冲上限淘汰 | ✅ | |
| 按 topic 统计发送/接收片数与丢弃率 | ✅ | |
| socket 收发、线程调度、重传 | | ✅（不重传，§4.4 明确不做） |

## 2. §4.4 传输规范（逐字口径）

常量（`fragment_codec.h` 中即以此名导出）：

| 常量 | 值 | 说明 |
|---|---|---|
| `kMaxDatagramPayload` | 1400 B | 单条 UDP 数据报上限（避开以太网 MTU 1500）——**含 32 B 分片头**的总口径 |
| `kFragmentHeaderSize` | 32 B | 分片头固定长度 |
| `kMaxFragmentBody` | 1368 B | `kMaxDatagramPayload - kFragmentHeaderSize`，**单片净荷口径** |
| `kFragmentVersion` | 1 | 变更分片头即升版本 |
| `kFragmentMagic` | `0x4D4C4647`（'MLFG'） | 分片头魔数 |
| `kReassemblyTimeoutMs` | 500 ms | 重组超时，未收齐即整消息丢弃并计数 |
| `kReassemblyBufferLimit` | 16 MB | 重组缓冲上限，超限淘汰最老未完成消息 |
| `kFragmentFlagFragmented` | `0x01` | flags bit0：本消息分片 |
| `kFragmentFlagBinary` | `0x02` | flags bit1：二进制载荷（0 = 文本/JSON） |

**口径提醒（T5 修复轮更正）**：`1400` 与 `1368` 是两个不同口径 —— 前者是
**数据报上限**（头 + 净荷），后者是**单片净荷上限**。发送侧切片长度与接收侧
自洽性检查必须都用 `kMaxFragmentBody`：
若不分片路径按 1400 B 放行，1369–1400 B 的载荷会做出一条 1401–1432 B 的数据报，
接收侧又按 `payload_len > kMaxFragmentBody` 判畸形 → **发送放行、接收整条丢弃**的静默黑洞。

**双轨约定**：

- 文本/JSON 载荷 ≤ `kMaxFragmentBody`(1368 B) 才允许单数据报发送；**超过即报错丢弃，不分片**（由 `udp_mcast_transport::publish` 执行，见其手册）。
- 二进制载荷任意长度均分片。片数按 `ceil(len / 1368)` 算，两个常见口径要分清数据来源：

  | 载荷 | 字节数 | 片数 | 数据来源 |
  |---|---|---|---|
  | 示例程序点云单帧 | 120016 B | **88 片** | 实跑日志 `examples/Robot Control/logs/run13_sim.log`（`tx_bytes=12241632 / tx_msg=102`，`tx_frag=8976`） |
  | 单测里的 128 KB 压力载荷 | 131072 B | **96 片** | 直跑 `test_message_fragment` 的输出行（见 §8） |

  两者不是同一个载荷：88 片对应 120016 B 的点云帧，96 片对应 131072 B 的单测载荷。
  写「128 KB ≈ 88 片」是把两个口径混用了（T5 修复轮更正）。

## 3. 分片头字段表

固定 32 B，**全部网络字节序（大端）**：

| 偏移 | 长度 | 字段 | 说明 |
|---|---|---|---|
| 0 | 4 | `magic` | `'MLFG'` = `0x4D4C4647` |
| 4 | 1 | `version` | 固定 1；不匹配 → 直接丢弃并计数 |
| 5 | 1 | `flags` | bit0=分片，bit1=二进制 |
| 6 | 4 | `topic_hash` | FNV-1a 32 位 topic 名哈希（先归一化去前导 `/`） |
| 10 | 4 | `msg_seq` | 发送端单调递增消息序号 |
| 14 | 2 | `frag_idx` | 本片下标，从 0 起 |
| 16 | 2 | `frag_count` | 本消息总片数（1 = 未分片） |
| 18 | 4 | `payload_len` | 本片净荷字节数 |
| 22 | 4 | `total_len` | 整消息净荷字节数 |
| 26 | 4 | `crc32` | **本片净荷**的 CRC-32（IEEE 802.3） |
| 30 | 2 | `reserved` | 保留，置 0，凑满 32 B |

`crc32` 覆盖本片而非整消息：任一片损坏即可就地发现并计数，不必等整消息收齐；整消息完整性由「`total_len` == 实际拼装长度」兜底。

## 4. API 参考

```cpp
namespace message::node {

// ---- 基础工具 ----
std::uint32_t crc32(const std::uint8_t* data, std::size_t len) noexcept;
std::uint32_t topic_hash(const std::string& topic) noexcept;      // FNV-1a，前导 '/' 归一化
std::string   fragment_topic_key(const std::string& topic);        // 统计表键（去前导 '/'）

// ---- 分片头 ----
struct fragment_header {
    std::uint32_t magic = kFragmentMagic;
    std::uint8_t  version = kFragmentVersion;
    std::uint8_t  flags = 0;
    std::uint32_t topic_hash = 0;
    std::uint32_t msg_seq = 0;
    std::uint16_t frag_idx = 0;
    std::uint16_t frag_count = 1;
    std::uint32_t payload_len = 0;
    std::uint32_t total_len = 0;
    std::uint32_t crc32 = 0;
    std::uint16_t reserved = 0;
};
void encode_header(const fragment_header& h, std::uint8_t* out) noexcept;
bool decode_header(const std::uint8_t* in, std::size_t len, fragment_header& out) noexcept;
bool is_fragment_datagram(const std::uint8_t* in, std::size_t len) noexcept;  // 只查 magic

// ---- 分片 ----
using datagram_list = std::vector<std::vector<std::uint8_t>>;
std::size_t fragment_message(const std::string& topic, std::uint32_t msg_seq,
                             bool binary, const std::uint8_t* data, std::size_t len,
                             datagram_list& out);
// 返回片数；≤ kMaxDatagramPayload 时返回 1 片且 flags 无 bit0；空载荷也产出 1 片

// ---- 统计 ----
struct topic_fragment_stats {
    std::string topic;
    std::uint64_t tx_messages = 0, tx_fragments = 0, tx_bytes = 0;
    std::uint64_t rx_fragments = 0, reassembled = 0;
    std::uint64_t timeout_dropped = 0, version_dropped = 0, crc_failed = 0;
    std::uint64_t malformed_dropped = 0, oversize_dropped = 0, evicted = 0;
    std::uint64_t duplicate_fragments = 0;
    double drop_rate() const noexcept;         // (timeout+evicted)/(reassembled+timeout+evicted)
    std::string format() const;                // 一行文本，供终端页/日志
};

class fragment_stats {                          // 线程安全，按 topic 记账
    void add_tx(const std::string& topic, std::uint64_t fragments,
                std::uint64_t bytes, bool message_done);
    void add_rx_fragment(const std::string& topic);
    void add_reassembled(const std::string& topic);
    void add_duplicate(const std::string& topic);
    void add_timeout_dropped(const std::string& topic, std::uint64_t n = 1);
    void add_version_dropped(const std::string& topic);
    void add_crc_failed(const std::string& topic);
    void add_malformed(const std::string& topic);
    void add_oversize(const std::string& topic);
    void add_evicted(const std::string& topic, std::uint64_t n = 1);
    std::vector<topic_fragment_stats> snapshot() const;
    topic_fragment_stats get(const std::string& topic) const;
    void clear();
};

// ---- 重组器 ----
class reassembler {
public:
    using clock_fn = std::function<std::int64_t()>;   // 毫秒；默认 steady_clock，测试可注入
    explicit reassembler(clock_fn clock = nullptr,
                         std::size_t buffer_limit = kReassemblyBufferLimit,
                         std::int64_t timeout_ms = kReassemblyTimeoutMs);

    void register_topic(const std::string& topic);     // 接收侧必须先注册
    void unregister_topic(const std::string& topic);   // 同时丢弃其未完成消息
    void clear_pending();

    bool on_datagram(const std::uint8_t* datagram, std::size_t len,
                     std::vector<std::uint8_t>& out_data, std::uint8_t& out_flags,
                     std::string* out_topic = nullptr);   // true = 整消息就绪

    std::size_t purge();                          // 清扫超时，返回丢弃条数
    std::size_t pending_count() const;
    std::size_t pending_bytes() const;
    fragment_stats& stats();
    std::size_t buffer_limit() const;
    std::int64_t timeout_ms() const;
};

} // namespace message::node
```

## 5. 重组状态机

按 `(topic_hash, msg_seq)` 聚合（内部键 `(hash << 32) | seq`）：

1. **头解码失败**（长度 < 32 或 magic 不匹配）→ `malformed_dropped++`，直接返回 false。
2. **topic 未注册** → **静默丢弃**，不计任何错误、不计 `rx_fragments`。这就是接收侧订阅过滤：非订阅 topic 的分片不会污染丢弃率。
3. `version != 1` → `version_dropped++`（§4.4「版本不匹配直接丢弃」）。
4. 自洽性检查分两级（**T5 修复轮更正**）：
   - `payload_len > kMaxFragmentBody`(1368) → `oversize_dropped++`（**片级**：单条数据报净荷超过扣头后的净荷上限）；
   - `frag_count == 0`、`frag_idx >= frag_count`、数据报短于头声明长度 → `malformed_dropped++`。
5. **CRC 校验本片净荷** → 失败 `crc_failed++`。
6. 顺带 `purge_locked(now)` 清扫超时；再 `rx_fragments++`。
7. `frag_count == 1`：直接产出整消息（不占重组缓冲），`reassembled++`。
8. 多片：按 `frag_idx` 归位。**重复片** → `duplicate_fragments++`，忽略。
9. 收齐（`have == frag_count`）→ 按 `frag_idx` 顺序拼接，校验拼装长度 == `total_len`（不符则 `malformed_dropped++`），产出整消息并 `reassembled++`。
10. 每次多片写入后检查 `pending_bytes_ > buffer_limit_`，超限**循环淘汰 `first_ms` 最老者**（`evicted++`）。

`purge()` 的语义：`now - first_ms >= timeout_ms` 即丢弃该未完成消息并 `timeout_dropped++`。`on_datagram` 内部也会顺带清扫，因此接收空闲时由接收线程按 tick 调 `purge()` 保证「500 ms 未收齐即丢弃」在没有后续包时依然成立。

## 6. 统计口径与丢弃率

```cpp
double drop_rate() const {
    const auto total = reassembled + timeout_dropped + evicted;
    if (total == 0) return 0.0;
    return (timeout_dropped + evicted) / total;
}
```

- **丢弃率只统计「整消息级丢弃」**：超时（`timeout_dropped`）+ 缓冲淘汰（`evicted`）。
- 片级错误（`version_dropped` / `crc_failed` / `malformed_dropped` / **`oversize_dropped`** / `duplicate_fragments`）单列计数，**不混入丢弃率** —— 否则一个坏片就能把丢弃率推到不合理的量级。
- `oversize_dropped` 的口径（**T5 修复轮更正**）：此前它是一个无调用点的死计数器（恒 0）却被算进 `drop_rate()` 分子，与「片级错误不进丢弃率」自相矛盾。现改为**片级**计数器，对应的真实调用点是接收侧
  `on_datagram` 的 `h.payload_len > kMaxFragmentBody` 分支；同时已从 `drop_rate()` 分子移除。这与「代码 / 统计口径 / 手册」三者一致，也让 P1 边界修复的接收侧拦截变得可观测（修复前这类片计 `malformed`，修复后计 `oversize`）。
- `format()` 输出一行，示例程序每 5 s 打到日志、每 N 帧打到终端页：

```
topic=robot_control/pointcloud tx_msg=0 tx_frag=0 tx_bytes=0 rx_frag=4488
reassembled=51 timeout=0 version=0 crc=0 malformed=0 oversize=0 evicted=0 dup=0 drop_rate=0.00%
```

（上面这行取自 `examples/Robot Control/logs/fix1_ui.log` 的实测输出。）
- 发送侧与接收侧**共用同一张表**（`tx_*` / `rx_*` 分字段累加）。`udp_mcast_transport` 里 `stats_ = &reasm_->stats()`，各开一份会让 `transport::stats()` 看不到 rx 计数（T5 实测踩过）。

## 7. 行为详解与已知坑

- **topic 归一化是双重的**：`topic_hash()` 内部归一化；统计表的键也必须归一化（`fragment_topic_key`）。只做前者会让 `stats().get("/robot_control/scan")` 取不到以 `robot_control/scan` 记账的行 —— 单测实测到的真实坑（修复前该断言成对红）。
- **`clock_fn` 是测试注入口**：超时/淘汰的边界用假时钟（注入可变 `int64_t`）验证，不要靠真 sleep 500 ms。
- **`is_fragment_datagram` 只查 magic**：组播端口上同时跑着发现公告（裸 JSON），接收线程先用它区分，非本协议数据报**静默跳过**，不污染统计。
- **不重传**：§4.4 明确本次不做可靠性层。丢包表现为整消息丢弃 + `timeout_dropped` 计数，这是可观测性的一部分。
- **`frag_count` 上限 65535**：`fragment_message` 对超长消息截断到 u16 可表示片数，调用方应在业务层限制单帧大小（§4.4 预算：点云/深度 ≤ 128 KB）。

## 8. 完整示例

```cpp
#include "message/node/fragment_codec.h"
#include <cstdio>
#include <vector>

using namespace message::node;

int main() {
    // ---- 发送侧：128 KB 二进制载荷 → 分片 ----
    std::vector<std::uint8_t> blob(128 * 1024, 0xAB);
    datagram_list dgrams;
    const std::size_t n = fragment_message("/robot_control/pointcloud",
                                           /*msg_seq=*/7, /*binary=*/true,
                                           blob.data(), blob.size(), dgrams);
    std::printf("fragments=%zu, 每片净荷上限=%zu\n", n, kMaxFragmentBody);

    // ---- 接收侧：乱序喂入后重组 ----
    reassembler r;
    r.register_topic("/robot_control/pointcloud");

    std::vector<std::uint8_t> out;
    std::uint8_t flags = 0;
    std::string topic;
    for (std::size_t i = 1; i < dgrams.size(); i += 2)          // 先奇数片
        r.on_datagram(dgrams[i].data(), dgrams[i].size(), out, flags, &topic);
    for (std::size_t i = 0; i < dgrams.size(); i += 2) {        // 再偶数片
        if (r.on_datagram(dgrams[i].data(), dgrams[i].size(), out, flags, &topic)) {
            std::printf("重组完成 topic=%s bytes=%zu binary=%d\n",
                        topic.c_str(), out.size(), (flags & kFragmentFlagBinary) != 0);
        }
    }

    // ---- 取证：统计一行 ----
    std::printf("%s\n", r.stats().get("/robot_control/pointcloud").format().c_str());
    return out.size() == blob.size() ? 0 : 1;
}
```

与单测同口径的实跑输出（`test_message_fragment` 的「3. >MTU 分片 + 乱序重组」分组，
131072 B 载荷）：

```
payload=131072 B → 96 片（单片净荷 ≤ 1368 B）
```

即 128 KB = 131072 B ÷ 1368 B/片 向上取整 = **96 片**（不是 88 片 —— 88 片对应示例程序
120016 B 的点云帧，两个口径见 §2 的对照表）。接收侧对应统计为
`rx_fragments = 96`、`reassembled = 1`、`drop_rate = 0.00%`。

## 9. 单测覆盖

`tests/message/test_message_fragment.cpp`（T5 新增，T5 修复轮补充边界分组；当前
**127 项断言全绿**：`===== 结果: 127 通过 / 0 失败 =====`）覆盖：

| 分组 | 覆盖点 |
|---|---|
| 1. 头编解码 | 32 B 固定、magic/version/flags 字节位、大端、往返一致、短包/错 magic 拒收、topic 归一化哈希 |
| 2. 不分片 | ≤1368 B 恰 1 片、无分片位、空载荷仍 1 片、直接产出 |
| **3b. 单数据报边界** | **1368 / 1369 / 1400 / 1401 四个长度点**：片数（1 / 2 / 2 / 2）、每条数据报 ≤1400 B、每片净荷 ≤1368 B、分片位、接收侧不误判畸形/超限、`drop_rate=0`；并验证 1368 B 载荷的数据报恰为 1400 B |
| 3. 分片+乱序 | 131072 B → **96 片**（≥20 ✓）、每片数据报 ≤1400 B、奇数片先/偶数片后仍正确归位、字节完全一致、`rx_fragments`/`reassembled` 计数 |
| 4. 超时丢弃 | 假时钟 400 ms 不清扫、500 ms 丢弃 1 条、`timeout_dropped=1`、`drop_rate>0` |
| 5. 各类错误 | version / CRC / 重复片 / 畸形头 / 未注册 topic（静默）各自计数；**超限片 `payload_len=1369` → `oversize_dropped=1`、`malformed_dropped=0`、不进 `drop_rate` 分子** |
| 6. 缓冲淘汰 | 上限压到 4 KB，4 条未完成消息触发 `evicted>0`，回到上限内 |
| 7/7b/8/9 | payload_traits 双轨、intra_process 共享路径、byte_writer/byte_reader 对称性、periodic_timer |
