#pragma once

/**
 * @file fragment_codec.h
 * @brief 二进制载荷分片/重组编解码 — 方案 §4.4 的纯逻辑实现
 *
 * 定位（方案 §4.3 反哺归属表「分片/重组传输层 → message」）：
 *   本文件只做**编解码与重组状态机**，不依赖 socket、不依赖 thread，
 *   因而可单测（tests/message/test_message_fragment.cpp）。真正的收发在
 *   udp_mcast_transport（组播）与 intra_process_transport（同进程共享）。
 *
 * §4.4 硬规范（逐字实现）：
 *   · 单条 UDP 数据报净荷 ≤ 1400 B（避开以太网 MTU 1500），超过即分片；
 *   · 分片头固定 32 B、网络字节序；
 *   · 重组按 (topic_hash, msg_seq) 聚合，乱序按 frag_idx 归位；
 *   · 重组超时 500 ms 未收齐 → 整消息丢弃并计数；
 *   · 重组缓冲上限 16 MB，超限淘汰最老未完成消息；
 *   · version 不匹配直接丢弃并计数（调用方据此打日志）；
 *   · 不重传（尽力而为），丢包表现为整消息丢弃，按 topic 统计丢弃率。
 *
 * 分片头字段（§4.4 列表 30 B + 2 B 保留 = 固定 32 B，便于 8 字节对齐与后续扩展）：
 *
 *   偏移 长度 字段          说明
 *   0    4    magic         'M''L''F''G' = 0x4D4C4647
 *   4    1    version       固定 1；变更分片头即升版本，保证新旧节点互不误读
 *   5    1    flags         bit0=分片（frag_count>1） bit1=二进制载荷（1）/文本 JSON（0）
 *   6    4    topic_hash    FNV-1a 32 位 topic 名哈希
 *   10   4    msg_seq       发送端单调递增消息序号（与 topic_hash 一起标识整消息）
 *   14   2    frag_idx      本片下标，从 0 起
 *   16   2    frag_count    本消息总片数（1 = 未分片）
 *   18   4    payload_len   本片净荷字节数
 *   22   4    total_len     整消息净荷字节数
 *   26   4    crc32         本片净荷的 CRC-32（IEEE 802.3）
 *   30   2    reserved      保留（置 0），凑满 32 B
 *
 * crc32 覆盖**本片净荷**（不是整消息）：这样任一片损坏即可就地发现并计数，
 * 不必等整消息收齐；整消息完整性由 total_len 与实际拼装长度一致来兜底。
 */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../config.hpp"
#include "../message_compat.h"

namespace MES::node {

// ============================================================
// 常量（§4.4）
// ============================================================

/// 分片头魔数（'MLFG'）
inline constexpr std::uint32_t kFragmentMagic = 0x4D4C4647u;
/// 分片头版本（变更头格式即升版）
inline constexpr std::uint8_t kFragmentVersion = 1;
/// 分片头固定长度
inline constexpr std::size_t kFragmentHeaderSize = 32;
/// 单条 UDP 数据报净荷上限（§4.4：≤ 1400 B）——**含 32 B 分片头**的总口径
inline constexpr std::size_t kMaxDatagramPayload = 1400;
/**
 * 单片可携带的净荷上限（= 1368 B）
 *
 * 数据报上限 1400 B 含 32 B 分片头，故任何一条数据报的净荷不得超过本值；
 * 发送侧 `fragment_message` 的切片长度与接收侧 `on_datagram` 的自洽性检查
 * **必须都用本常量**，否则会出现「发送放行、接收判畸形」的黑洞区间。
 */
inline constexpr std::size_t kMaxFragmentBody = kMaxDatagramPayload - kFragmentHeaderSize;
/// 重组超时（毫秒）
inline constexpr std::int64_t kReassemblyTimeoutMs = 500;
/// 重组缓冲上限（16 MB）
inline constexpr std::size_t kReassemblyBufferLimit = 16u * 1024u * 1024u;

/// flags：bit0 = 分片
inline constexpr std::uint8_t kFragmentFlagFragmented = 0x01;
/// flags：bit1 = 二进制载荷（0 = 文本/JSON，单数据报路径）
inline constexpr std::uint8_t kFragmentFlagBinary = 0x02;

// ============================================================
// 基础编码工具
// ============================================================

/**
 * @brief CRC-32（IEEE 802.3，反射多项式 0xEDB88320）
 */
DSWY_API std::uint32_t crc32(const std::uint8_t* data, std::size_t len) noexcept;

/**
 * @brief topic 名哈希（FNV-1a 32 位）
 *
 * 先按 MES::node 的口径归一化（去掉前导 '/'），保证 "/a/b" 与 "a/b"
 * 得到同一哈希（与 http_transport 的 normalize 一致）。
 */
DSWY_API std::uint32_t topic_hash(const std::string& topic) noexcept;

/**
 * @brief 统计表用的 topic 键（等价 normalize_name：去掉全部前导 '/'）
 *
 * 统计表与重组器内部都用归一化名作键，避免调用方传 "/a/b"、内部按 "a/b"
 * 记账导致计数丢失（单测实测过的真实坑）。
 */
inline std::string fragment_topic_key(const std::string& topic) {
    std::size_t i = 0;
    while (i < topic.size() && topic[i] == '/') ++i;
    return topic.substr(i);
}

/// 分片头结构（内存态；网络上按网络字节序编码）
struct fragment_header {
    std::uint32_t magic = kFragmentMagic;
    std::uint8_t version = kFragmentVersion;
    std::uint8_t flags = 0;
    std::uint32_t topic_hash = 0;
    std::uint32_t msg_seq = 0;
    std::uint16_t frag_idx = 0;
    std::uint16_t frag_count = 1;
    std::uint32_t payload_len = 0;
    std::uint32_t total_len = 0;
    std::uint32_t crc32 = 0;
    std::uint16_t reserved = 0;
};

/// 编码 32 B 头到 out（调用方保证 out 至少 kFragmentHeaderSize 字节）
DSWY_API void encode_header(const fragment_header& h, std::uint8_t* out) noexcept;

/**
 * @brief 解码 32 B 头
 * @return false = 长度不足或 magic 不匹配（调用方计「格式错误丢弃」）
 */
DSWY_API bool decode_header(const std::uint8_t* in, std::size_t len,
                             fragment_header& out) noexcept;

/**
 * @brief 快速判定一条数据报是否属于本分片协议（只查 magic）
 *
 * 组播端口上同时跑着发现公告（裸 JSON），接收线程据此区分：
 * 非本协议的数据报**静默跳过**，不计入分片统计（否则丢弃率会被公告污染）。
 */
inline bool is_fragment_datagram(const std::uint8_t* in, std::size_t len) noexcept {
    if (!in || len < kFragmentHeaderSize) return false;
    return in[0] == 0x4Du && in[1] == 0x4Cu && in[2] == 0x46u && in[3] == 0x47u;
}

// ============================================================
// 分片
// ============================================================

/// 分片结果（每个元素 = 一条可直接发送的数据报）
using datagram_list = std::vector<std::vector<std::uint8_t>>;

/**
 * @brief 把一条消息切成若干数据报
 *
 * 消息 ≤ kMaxFragmentBody(1368 B) 时返回 1 片（不分片，flags 无 bit0）；
 * 否则按 kMaxFragmentBody 切片，flags 置 bit0。
 * 长度 0 的消息也会产出 1 片（payload_len = 0）。
 *
 * 不变量：任一路径产出的每条数据报 ≤ kMaxDatagramPayload(1400 B)，
 * 与本层接收侧 `on_datagram` 的 `payload_len ≤ kMaxFragmentBody` 检查严格自洽。
 *
 * @param topic   topic 名（内部做归一化哈希）
 * @param msg_seq 消息序号（发送端单调递增）
 * @param binary  true = 二进制载荷（flags bit1）
 * @param data    载荷
 * @param len     载荷长度
 * @param out     输出的数据报列表（追加写入，调用方可复用容器）
 * @return 片数
 */
DSWY_API std::size_t fragment_message(const std::string& topic, std::uint32_t msg_seq,
                                       bool binary, const std::uint8_t* data,
                                       std::size_t len, datagram_list& out);

// ============================================================
// 统计（按 topic，供终端页显示丢弃率）
// ============================================================

/// 单 topic 的分片/重组统计
struct DSWY_API topic_fragment_stats {
    std::string topic;
    std::uint64_t tx_messages = 0;        ///< 发送的整消息数
    std::uint64_t tx_fragments = 0;       ///< 发送的片数
    std::uint64_t tx_bytes = 0;           ///< 发送的净荷字节数
    std::uint64_t rx_fragments = 0;       ///< 收到的片数（含重复片）
    std::uint64_t reassembled = 0;        ///< 重组成功的整消息数
    std::uint64_t timeout_dropped = 0;    ///< 重组超时丢弃（整消息）
    std::uint64_t version_dropped = 0;    ///< version 不匹配丢弃（片）
    std::uint64_t crc_failed = 0;         ///< CRC 失败丢弃（片）
    std::uint64_t malformed_dropped = 0;  ///< 头非法/长度不符丢弃（片）
    std::uint64_t oversize_dropped = 0;   ///< 单片净荷超 kMaxFragmentBody 丢弃（片，片级错误）
    std::uint64_t evicted = 0;            ///< 缓冲满淘汰的最老未完成消息数
    std::uint64_t duplicate_fragments = 0;///< 重复片（已收过，忽略）

    /// 丢弃率 = 丢弃整消息数 / (重组成功 + 丢弃整消息数)；无消息时 0
    ///
    /// 分子只含**整消息级**丢弃（超时 / 淘汰）。片级错误计数器
    /// （version_dropped / crc_failed / malformed_dropped / oversize_dropped /
    /// duplicate_fragments）单列，不混入 —— 一个坏片不该把整消息丢弃率推高。
    double drop_rate() const noexcept {
        const std::uint64_t total = reassembled + timeout_dropped + evicted;
        if (total == 0) return 0.0;
        return static_cast<double>(timeout_dropped + evicted) /
               static_cast<double>(total);
    }
    /// 一行文本（终端页/日志口径）
    std::string format() const;
};

/**
 * @brief 按 topic 的统计表（线程安全）
 *
 * 发送端与接收端共用一个实例（udp_mcast_transport 内部）：
 * 发送端 only ++tx_*，接收端 only ++rx_*，互不覆盖。
 */
class DSWY_API fragment_stats {
public:
    void add_tx(const std::string& topic, std::uint64_t fragments,
                std::uint64_t bytes, bool message_done) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.tx_fragments += fragments;
        s.tx_bytes += bytes;
        if (message_done) s.tx_messages += 1;
    }
    void add_rx_fragment(const std::string& topic) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.rx_fragments += 1;
    }
    void add_reassembled(const std::string& topic) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.reassembled += 1;
    }
    void add_duplicate(const std::string& topic) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.duplicate_fragments += 1;
    }
    void add_timeout_dropped(const std::string& topic, std::uint64_t n = 1) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.timeout_dropped += n;
    }
    void add_version_dropped(const std::string& topic) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.version_dropped += 1;
    }
    void add_crc_failed(const std::string& topic) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.crc_failed += 1;
    }
    void add_malformed(const std::string& topic) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.malformed_dropped += 1;
    }
    void add_oversize(const std::string& topic) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.oversize_dropped += 1;
    }
    void add_evicted(const std::string& topic, std::uint64_t n = 1) {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto& s = rows_[k];
        s.topic = k;
        s.evicted += n;
    }

    /// 快照（按 topic 字典序，便于日志稳定比对）
    std::vector<topic_fragment_stats> snapshot() const {
        std::lock_guard<std::mutex> lock(mtx_);
        std::vector<topic_fragment_stats> out;
        out.reserve(rows_.size());
        for (const auto& [k, v] : rows_) {
            (void)k;
            out.push_back(v);
        }
        return out;
    }
    /// 单 topic 快照（不存在则全 0）
    topic_fragment_stats get(const std::string& topic) const {
        const std::string k = fragment_topic_key(topic);
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = rows_.find(k);
        return it == rows_.end() ? topic_fragment_stats{k} : it->second;
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mtx_);
        rows_.clear();
    }

private:
    mutable std::mutex mtx_;
    std::map<std::string, topic_fragment_stats> rows_;
};

// ============================================================
// 重组器
// ============================================================

/**
 * @brief 分片重组器（§4.4 重组状态机）
 *
 * 只接受**已注册 topic** 的分片（topic_hash → 名称表由 register_topic 建立），
 * 未注册的 topic 直接丢弃并计入 unknown 统计 —— 这同时也是订阅过滤。
 *
 * 用法（接收侧）：
 * @code
 * reassembler r;
 * r.register_topic("/robot_control/pointcloud");
 * std::vector<uint8_t> blob; uint8_t flags = 0;
 * if (r.on_datagram(buf, len, blob, flags)) { ... 整消息就绪 ... }
 * @endcode
 */
class DSWY_API reassembler {
public:
    /// 时钟回调（毫秒）；默认 steady_clock。测试可注入假时钟验证超时。
    using clock_fn = std::function<std::int64_t()>;

    explicit reassembler(clock_fn clock = nullptr,
                         std::size_t buffer_limit = kReassemblyBufferLimit,
                         std::int64_t timeout_ms = kReassemblyTimeoutMs);
    ~reassembler();

    reassembler(const reassembler&) = delete;
    reassembler& operator=(const reassembler&) = delete;

    /// 注册 topic（接收侧必须先注册；重复注册幂等）
    void register_topic(const std::string& topic);
    /// 注销 topic（同时丢弃其未完成消息）
    void unregister_topic(const std::string& topic);
    /// 清空所有未完成消息（不清理 topic 注册与统计）
    void clear_pending();

    /**
     * @brief 喂入一条数据报
     *
     * @param datagram 收到的字节
     * @param len      长度
     * @param out_data 整消息就绪时写入净荷（未就绪保持不变）
     * @param out_flags 整消息就绪时写入 flags（调用方据此判文本/二进制）
     * @param out_topic 整消息就绪时写入 topic 名（可空）
     * @return true = 本次喂入使某条整消息收齐
     */
    bool on_datagram(const std::uint8_t* datagram, std::size_t len,
                     std::vector<std::uint8_t>& out_data, std::uint8_t& out_flags,
                     std::string* out_topic = nullptr);

    /**
     * @brief 清扫超时未完成消息（返回本轮丢弃条数）
     *
     * on_datagram 内部也会顺带清扫；接收空闲（无包）时由接收线程定期调用，
     * 保证「500 ms 未收齐即丢弃并计数」在没有后续包时依然成立。
     */
    std::size_t purge();

    /// 未完成消息数（调试/测试用）
    std::size_t pending_count() const;
    /// 未完成消息占用字节数
    std::size_t pending_bytes() const;

    /// 统计表（发送端也用同一实例累加 tx_*）
    fragment_stats& stats() { return stats_; }
    const fragment_stats& stats() const { return stats_; }

    std::size_t buffer_limit() const { return buffer_limit_; }
    std::int64_t timeout_ms() const { return timeout_ms_; }

private:
    struct pending_message {
        std::string topic;
        std::uint8_t flags = 0;
        std::uint16_t frag_count = 0;
        std::uint32_t total_len = 0;
        std::uint16_t have = 0;
        std::int64_t first_ms = 0;
        std::int64_t last_ms = 0;
        std::size_t bytes = 0;
        std::vector<std::vector<std::uint8_t>> fragments;  ///< 下标 = frag_idx
        std::vector<bool> got;
    };
    using key_type = std::uint64_t;   ///< (topic_hash << 32) | msg_seq

    std::string topic_of(std::uint32_t hash) const;
    void evict_if_needed_locked();
    std::size_t purge_locked(std::int64_t now);

    mutable std::mutex mtx_;
    std::unordered_map<std::uint32_t, std::string> topics_;   ///< hash → topic
    std::unordered_map<key_type, pending_message> pending_;
    std::size_t pending_bytes_ = 0;
    std::size_t buffer_limit_;
    std::int64_t timeout_ms_;
    clock_fn clock_;
    fragment_stats stats_;
};

} // namespace MES::node
