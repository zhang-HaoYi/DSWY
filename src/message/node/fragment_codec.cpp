/**
 * @file fragment_codec.cpp
 * @brief 二进制载荷分片/重组实现（方案 §4.4）
 */

#include "message/node/fragment_codec.h"

#include "message/node/message_base.h"   // normalize_name（topic 归一化口径统一）

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace message::node {

// ============================================================
// CRC-32（IEEE 802.3，反射多项式 0xEDB88320）
// ============================================================

namespace {

/// 运行期惰性生成的 256 项查表（避免静态初始化顺序问题）
struct crc32_table {
    std::uint32_t t[256];
    crc32_table() {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
    }
};

const crc32_table& get_crc32_table() {
    static const crc32_table tbl;
    return tbl;
}

/// 默认时钟：steady_clock 毫秒
std::int64_t default_clock_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// ---- 网络字节序（大端）读写 ----
inline void put_u16(std::uint8_t* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[1] = static_cast<std::uint8_t>(v & 0xFFu);
}
inline void put_u32(std::uint8_t* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<std::uint8_t>(v & 0xFFu);
}
inline std::uint16_t get_u16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) |
                                      static_cast<std::uint16_t>(p[1]));
}
inline std::uint32_t get_u32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

} // namespace

std::uint32_t crc32(const std::uint8_t* data, std::size_t len) noexcept {
    const crc32_table& tbl = get_crc32_table();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc = tbl.t[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::uint32_t topic_hash(const std::string& topic) noexcept {
    const std::string key = normalize_name(topic);
    std::uint32_t h = 2166136261u;   // FNV-1a offset basis
    for (unsigned char c : key) {
        h ^= static_cast<std::uint32_t>(c);
        h *= 16777619u;              // FNV prime
    }
    return h;
}

// ============================================================
// 头编解码
// ============================================================

void encode_header(const fragment_header& h, std::uint8_t* out) noexcept {
    if (!out) return;
    put_u32(out + 0, h.magic);
    out[4] = h.version;
    out[5] = h.flags;
    put_u32(out + 6, h.topic_hash);
    put_u32(out + 10, h.msg_seq);
    put_u16(out + 14, h.frag_idx);
    put_u16(out + 16, h.frag_count);
    put_u32(out + 18, h.payload_len);
    put_u32(out + 22, h.total_len);
    put_u32(out + 26, h.crc32);
    put_u16(out + 30, h.reserved);
}

bool decode_header(const std::uint8_t* in, std::size_t len,
                   fragment_header& out) noexcept {
    if (!in || len < kFragmentHeaderSize) return false;
    if (get_u32(in + 0) != kFragmentMagic) return false;
    out.magic = kFragmentMagic;
    out.version = in[4];
    out.flags = in[5];
    out.topic_hash = get_u32(in + 6);
    out.msg_seq = get_u32(in + 10);
    out.frag_idx = get_u16(in + 14);
    out.frag_count = get_u16(in + 16);
    out.payload_len = get_u32(in + 18);
    out.total_len = get_u32(in + 22);
    out.crc32 = get_u32(in + 26);
    out.reserved = get_u16(in + 30);
    return true;
}

// ============================================================
// 分片
// ============================================================

std::size_t fragment_message(const std::string& topic, std::uint32_t msg_seq,
                             bool binary, const std::uint8_t* data,
                             std::size_t len, datagram_list& out) {
    const std::uint32_t hash = topic_hash(topic);
    // 单条数据报上限 1400 B 是**含 32 B 分片头**的口径（§4.4），因此任一路径
    // （不分片直发 / 分片）的单片净荷上限都必须是扣头后的 kMaxFragmentBody(=1368)。
    // 曾把不分片路径也按 1400 B 切，导致 1369–1400 B 的载荷做出一条 >1400 B 的
    // 数据报，接收侧又按 payload_len > kMaxFragmentBody 判畸形
    // → 发送放行、接收丢弃的静默黑洞。片数 > 1 时由 frag_count 自动置分片位。
    const std::size_t body_cap = kMaxFragmentBody;
    // 片数：向上取整；空消息也产出 1 片
    std::size_t count = (len + body_cap - 1) / body_cap;
    if (count == 0) count = 1;
    if (count > 0xFFFFu) count = 0xFFFFu;   // 超长消息截断到 u16 可表示（调用方应先拒绝）

    const std::size_t first_out = out.size();
    out.reserve(first_out + count);

    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t off = i * body_cap;
        const std::size_t body = (off >= len) ? 0 : (std::min)(body_cap, len - off);

        fragment_header h;
        h.magic = kFragmentMagic;
        h.version = kFragmentVersion;
        h.flags = static_cast<std::uint8_t>((count > 1 ? kFragmentFlagFragmented : 0u) |
                                            (binary ? kFragmentFlagBinary : 0u));
        h.topic_hash = hash;
        h.msg_seq = msg_seq;
        h.frag_idx = static_cast<std::uint16_t>(i);
        h.frag_count = static_cast<std::uint16_t>(count);
        h.payload_len = static_cast<std::uint32_t>(body);
        h.total_len = static_cast<std::uint32_t>(len);
        h.crc32 = crc32(body ? (data + off) : nullptr, body);
        h.reserved = 0;

        std::vector<std::uint8_t> dgram(kFragmentHeaderSize + body);
        encode_header(h, dgram.data());
        if (body) std::memcpy(dgram.data() + kFragmentHeaderSize, data + off, body);
        out.push_back(std::move(dgram));
    }
    return count;
}

// ============================================================
// 统计
// ============================================================

std::string topic_fragment_stats::format() const {
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "topic=%s tx_msg=%llu tx_frag=%llu tx_bytes=%llu "
                  "rx_frag=%llu reassembled=%llu timeout=%llu version=%llu "
                  "crc=%llu malformed=%llu oversize=%llu evicted=%llu dup=%llu "
                  "drop_rate=%.2f%%",
                  topic.c_str(),
                  static_cast<unsigned long long>(tx_messages),
                  static_cast<unsigned long long>(tx_fragments),
                  static_cast<unsigned long long>(tx_bytes),
                  static_cast<unsigned long long>(rx_fragments),
                  static_cast<unsigned long long>(reassembled),
                  static_cast<unsigned long long>(timeout_dropped),
                  static_cast<unsigned long long>(version_dropped),
                  static_cast<unsigned long long>(crc_failed),
                  static_cast<unsigned long long>(malformed_dropped),
                  static_cast<unsigned long long>(oversize_dropped),
                  static_cast<unsigned long long>(evicted),
                  static_cast<unsigned long long>(duplicate_fragments),
                  drop_rate() * 100.0);
    return std::string(buf);
}

// ============================================================
// 重组器
// ============================================================

reassembler::reassembler(clock_fn clock, std::size_t buffer_limit,
                         std::int64_t timeout_ms)
    : buffer_limit_(buffer_limit ? buffer_limit : kReassemblyBufferLimit)
    , timeout_ms_(timeout_ms > 0 ? timeout_ms : kReassemblyTimeoutMs)
    , clock_(clock ? std::move(clock) : clock_fn(&default_clock_ms)) {}

reassembler::~reassembler() = default;

void reassembler::register_topic(const std::string& topic) {
    const std::string key = normalize_name(topic);
    std::lock_guard<std::mutex> lock(mtx_);
    topics_[topic_hash(key)] = key;
}

void reassembler::unregister_topic(const std::string& topic) {
    const std::string key = normalize_name(topic);
    const std::uint32_t hash = topic_hash(key);
    std::lock_guard<std::mutex> lock(mtx_);
    topics_.erase(hash);
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (static_cast<std::uint32_t>(it->first >> 32) == hash) {
            pending_bytes_ -= it->second.bytes;
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
}

void reassembler::clear_pending() {
    std::lock_guard<std::mutex> lock(mtx_);
    pending_.clear();
    pending_bytes_ = 0;
}

std::string reassembler::topic_of(std::uint32_t hash) const {
    auto it = topics_.find(hash);
    if (it != topics_.end()) return it->second;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "#%08x", hash);
    return std::string(buf);
}

void reassembler::evict_if_needed_locked() {
    // 上限保护：淘汰 first_ms 最老（即最久未完成）的消息，直到回到上限内
    while (pending_bytes_ > buffer_limit_ && !pending_.empty()) {
        auto oldest = pending_.begin();
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            if (it->second.first_ms < oldest->second.first_ms) oldest = it;
        }
        const std::string topic = oldest->second.topic;
        pending_bytes_ -= oldest->second.bytes;
        pending_.erase(oldest);
        stats_.add_evicted(topic);
    }
}

std::size_t reassembler::purge_locked(std::int64_t now) {
    std::size_t dropped = 0;
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (now - it->second.first_ms >= timeout_ms_) {
            stats_.add_timeout_dropped(it->second.topic);
            pending_bytes_ -= it->second.bytes;
            it = pending_.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    return dropped;
}

std::size_t reassembler::purge() {
    std::lock_guard<std::mutex> lock(mtx_);
    return purge_locked(clock_());
}

std::size_t reassembler::pending_count() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return pending_.size();
}

std::size_t reassembler::pending_bytes() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return pending_bytes_;
}

bool reassembler::on_datagram(const std::uint8_t* datagram, std::size_t len,
                              std::vector<std::uint8_t>& out_data,
                              std::uint8_t& out_flags, std::string* out_topic) {
    if (!datagram) return false;

    fragment_header h;
    if (!decode_header(datagram, len, h)) {
        std::lock_guard<std::mutex> lock(mtx_);
        stats_.add_malformed("<bad-header>");
        return false;
    }

    // topic 名（未注册 → 丢弃；同时是订阅过滤）
    std::string topic;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = topics_.find(h.topic_hash);
        if (it == topics_.end()) {
            // 未订阅的 topic：静默丢弃（不计丢弃率，不算错误）
            return false;
        }
        topic = it->second;
    }

    std::lock_guard<std::mutex> lock(mtx_);
    const std::int64_t now = clock_();

    // ① 版本不匹配 → 丢弃并计数（§4.4）
    if (h.version != kFragmentVersion) {
        stats_.add_version_dropped(topic);
        return false;
    }
    // ② 头/长度自洽性
    //    单片净荷超过 kMaxFragmentBody(1368) 单独计「超限片」（oversize），
    //    这是**片级**丢弃，与 version/crc/malformed 同级，不进 drop_rate 分子；
    //    其余自洽性失败计畸形。
    if (h.payload_len > kMaxFragmentBody) {
        stats_.add_oversize(topic);
        return false;
    }
    if (h.frag_count == 0 || h.frag_idx >= h.frag_count ||
        len < kFragmentHeaderSize + h.payload_len) {
        stats_.add_malformed(topic);
        return false;
    }
    const std::uint8_t* body = datagram + kFragmentHeaderSize;
    // ③ CRC 覆盖本片净荷
    if (crc32(body, h.payload_len) != h.crc32) {
        stats_.add_crc_failed(topic);
        return false;
    }
    // ④ 超时清扫（顺带：保证空闲时也不会无限堆积）
    purge_locked(now);

    stats_.add_rx_fragment(topic);

    const key_type key = (static_cast<key_type>(h.topic_hash) << 32) |
                         static_cast<key_type>(h.msg_seq);

    // 未分片消息：直接产出（不占用重组缓冲）
    if (h.frag_count == 1) {
        out_data.assign(body, body + h.payload_len);
        out_flags = h.flags;
        stats_.add_reassembled(topic);
        if (out_topic) *out_topic = topic;
        return true;
    }

    auto& pm = pending_[key];
    if (pm.fragments.empty()) {
        pm.topic = topic;
        pm.flags = h.flags;
        pm.frag_count = h.frag_count;
        pm.total_len = h.total_len;
        pm.first_ms = now;
        pm.last_ms = now;
        pm.fragments.resize(h.frag_count);
        pm.got.assign(h.frag_count, false);
    } else {
        // 同一 (hash, seq) 的后续片：片数/total_len 不一致 → 视为不同消息，丢弃新片
        if (pm.frag_count != h.frag_count || pm.total_len != h.total_len) {
            stats_.add_malformed(topic);
            return false;
        }
        pm.last_ms = now;
    }

    if (pm.got[h.frag_idx]) {
        stats_.add_duplicate(topic);
        return false;
    }

    pm.fragments[h.frag_idx].assign(body, body + h.payload_len);
    pm.got[h.frag_idx] = true;
    pm.have = static_cast<std::uint16_t>(pm.have + 1);
    pm.bytes += h.payload_len;
    pending_bytes_ += h.payload_len;

    // 收齐判定
    if (pm.have == pm.frag_count) {
        std::vector<std::uint8_t> assembled;
        assembled.reserve(pm.total_len);
        for (const auto& f : pm.fragments) {
            assembled.insert(assembled.end(), f.begin(), f.end());
        }
        const std::string done_topic = pm.topic;
        const std::uint8_t done_flags = pm.flags;
        const std::uint32_t expect = pm.total_len;
        pending_bytes_ -= pm.bytes;
        pending_.erase(key);

        // ⑤ 整消息长度自洽（total_len 与实际拼装长度一致）
        if (assembled.size() != expect) {
            stats_.add_malformed(done_topic);
            return false;
        }
        out_data = std::move(assembled);
        out_flags = done_flags;
        stats_.add_reassembled(done_topic);
        if (out_topic) *out_topic = done_topic;
        return true;
    }

    // ⑥ 缓冲上限：超限淘汰最老未完成消息
    evict_if_needed_locked();
    return false;
}

} // namespace message::node
