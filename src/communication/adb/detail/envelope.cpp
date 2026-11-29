/**
 * @file envelope.cpp
 * @brief envelope 协议实现：CRC32C 查表、帧编码、流式解码与重同步
 */

#include "communication/adb/detail/envelope.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace comm::adb::detail {
namespace {

/// 已消费前缀最多允许滞留的字节数（超过即压缩，控制内存与拷贝摊销）
constexpr std::size_t k_compact_max_prefix = 1024 * 1024;

/// 每次 feed 至少获得的前视 CRC 预算（字节）；预算按输入字节累积、有上限，
/// 因此总前视 CRC 开销 ≤ 输入字节数 + 上限，与输入线性相关。
constexpr std::size_t k_probe_crc_min_budget = 64 * 1024;

/// CRC32C 查表（编译期生成，反射多项式 0x82F63B78）
constexpr std::array<std::uint32_t, 256> make_crc32c_table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t index = 0; index < 256; ++index) {
        std::uint32_t crc = index;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
        }
        table[index] = crc;
    }
    return table;
}

constexpr std::array<std::uint32_t, 256> k_crc32c_table = make_crc32c_table();

/// 小端读 u32
inline std::uint32_t read_u32_le(const unsigned char* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

/// 小端读 u64
inline std::uint64_t read_u64_le(const unsigned char* p) noexcept {
    std::uint64_t value = 0;
    for (int index = 7; index >= 0; --index) {
        value = (value << 8) | static_cast<std::uint64_t>(p[index]);
    }
    return value;
}

/// 小端写 u32
inline void write_u32_le(unsigned char* p, std::uint32_t value) noexcept {
    p[0] = static_cast<unsigned char>(value & 0xFFu);
    p[1] = static_cast<unsigned char>((value >> 8) & 0xFFu);
    p[2] = static_cast<unsigned char>((value >> 16) & 0xFFu);
    p[3] = static_cast<unsigned char>((value >> 24) & 0xFFu);
}

/// 小端写 u64
inline void write_u64_le(unsigned char* p, std::uint64_t value) noexcept {
    for (int index = 0; index < 8; ++index) {
        p[index] = static_cast<unsigned char>((value >> (8 * index)) & 0xFFu);
    }
}

} // namespace

std::uint32_t crc32c_update(std::uint32_t state, std::string_view data) noexcept {
    for (const char ch : data) {
        const std::uint32_t index =
            (state ^ static_cast<std::uint8_t>(static_cast<unsigned char>(ch))) & 0xFFu;
        state = k_crc32c_table[index] ^ (state >> 8);
    }
    return state;
}

// ============================================================================
// frame_encoder
// ============================================================================

frame_encoder::frame_encoder(std::size_t max_payload) : max_payload_(max_payload) {}

adb_result<std::string> frame_encoder::encode(codec c, bool restart, bool keyframe,
                                              std::string_view payload,
                                              std::uint64_t timestamp_us) {
    const std::uint8_t codec_bits = static_cast<std::uint8_t>(c);
    if (!codec_bits_valid(codec_bits)) {
        return adb_result<std::string>::failure(adb_error::invalid_argument,
                                                "codec 非法（仅支持 h264/h265/png）");
    }
    if (payload.size() > max_payload_) {
        return adb_result<std::string>::failure(
            adb_error::output_limit_exceeded,
            "envelope payload 超限: " + std::to_string(payload.size()) + " > " +
                std::to_string(max_payload_));
    }
    if (payload.size() > static_cast<std::size_t>(0xFFFFFFFFu)) {
        return adb_result<std::string>::failure(adb_error::output_limit_exceeded,
                                                "envelope payload 超过 u32 length 字段上限");
    }

    const std::uint32_t seq = seq_;
    std::string frame(envelope_overhead_size + payload.size(), '\0');
    auto* bytes = reinterpret_cast<unsigned char*>(frame.data());
    bytes[0] = make_version_byte(make_frame_flags(c, restart, keyframe));
    write_u32_le(bytes + 1, seq);
    write_u64_le(bytes + 5, timestamp_us);
    write_u32_le(bytes + 13, static_cast<std::uint32_t>(payload.size()));
    if (!payload.empty()) {
        std::memcpy(bytes + envelope_header_size, payload.data(), payload.size());
    }
    const std::size_t crc_span = envelope_header_size + payload.size();
    write_u32_le(bytes + crc_span,
                 crc32c(std::string_view(frame.data(), crc_span)));

    seq_ = seq + 1;
    return adb_result<std::string>::success(std::move(frame));
}

// ============================================================================
// frame_decoder
// ============================================================================

frame_decoder::frame_decoder(std::size_t max_payload)
    : max_payload_(max_payload),
      stall_budget_(clamp_stall_budget(max_payload, 2 * (max_payload + envelope_overhead_size))),
      probe_crc_left_(k_probe_crc_min_budget) {}

bool frame_decoder::looks_like_candidate(unsigned char byte) noexcept {
    return (byte & envelope_version_mask) == (envelope_version_current & envelope_version_mask);
}

std::size_t frame_decoder::next_candidate(std::size_t from) const noexcept {
    for (std::size_t index = from; index < buffer_.size(); ++index) {
        if (looks_like_candidate(static_cast<unsigned char>(buffer_[index]))) {
            return index;
        }
    }
    return buffer_.size();
}

void frame_decoder::discard_until(std::size_t to) noexcept {
    const std::size_t target = std::min(to, buffer_.size());
    if (target <= head_) {
        return;
    }
    if (!in_discard_run_) {
        // 连续丢弃段只记一次 resync；出帧后（in_discard_run_ 复位）才算新的一段
        in_discard_run_ = true;
        ++stats_.resyncs;
        if (!logged_first_resync_) {
            logged_first_resync_ = true;
            print(MES::_log, "<adb> envelope 解码进入重同步（丢弃字节：统计只计数，不逐帧打日志）");
        }
    }
    stats_.dropped_bytes += static_cast<std::uint64_t>(target - head_);
    head_ = target;
}

bool frame_decoder::verify_candidate(std::size_t pos) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(buffer_.data()) + pos;
    const std::uint32_t length = read_u32_le(bytes + 13);
    const std::size_t span = envelope_header_size + static_cast<std::size_t>(length);
    const std::uint32_t expected = read_u32_le(bytes + span);
    const std::uint32_t actual = crc32c(std::string_view(buffer_.data() + pos, span));
    return expected == actual;
}

void frame_decoder::add_probe(std::size_t pos, std::size_t required) {
    if (pos <= head_) {
        return;
    }
    constexpr std::size_t k_max_probes = 4096;
    if (probes_.size() >= k_max_probes) {
        // 上限保护：淘汰「最晚凑齐」的候选（几乎不可能成帧），保留更早会凑齐的
        if (probes_.back().required <= required) {
            return;
        }
        probes_.pop_back();
    }
    const auto where = std::upper_bound(
        probes_.begin(), probes_.end(), required,
        [](std::size_t value, const probe_candidate& probe) { return value < probe.required; });
    probes_.insert(where, probe_candidate{pos, required, false});
}

bool frame_decoder::lookahead() {
    const std::size_t size = buffer_.size();

    // 1) 已凑齐的挂起候选：每个位置只做一次 CRC（失败即淘汰，绝不重复验）。
    //    预算按输入字节累积，因此「验一个大候选」不会击穿预算，总开销仍然线性。
    bool has_dead = false;
    for (std::size_t index = 0; index < probes_.size(); ++index) {
        probe_candidate& probe = probes_[index];
        if (probe.dead) {
            continue;
        }
        if (probe.pos <= head_) {
            probe.dead = true;
            has_dead = true;
            continue;
        }
        if (probe.required > size) {
            continue; // 数据还没凑齐
        }
        const std::size_t cost = probe.required - probe.pos;
        if (cost > probe_crc_left_) {
            continue; // 预算暂不足：保留，等后续 feed 累积预算再验（不重复扫描）
        }
        probe_crc_left_ -= cost;
        if (verify_candidate(probe.pos)) {
            const std::size_t target = probe.pos;
            probes_.clear();
            discard_until(target);
            probe_pos_ = std::max(probe_pos_, head_ + 1);
            return true;
        }
        ++stats_.crc_failures;
        probe.dead = true;
        has_dead = true;
    }
    if (has_dead) {
        std::erase_if(probes_, [](const probe_candidate& probe) { return probe.dead; });
    }

    // 2) 增量扫描新候选：游标单调前进，每个字节位置只检查一次（不随 feed 次数重扫）
    if (probe_pos_ <= head_) {
        probe_pos_ = head_ + 1;
    }
    const std::size_t max_frame = max_payload_ + envelope_overhead_size;
    const std::size_t window_end = std::min(size, head_ + max_frame);
    while (probe_pos_ + envelope_overhead_size <= window_end) {
        const std::size_t pos = probe_pos_;
        if (!looks_like_candidate(static_cast<unsigned char>(buffer_[pos]))) {
            ++probe_pos_;
            continue;
        }
        const auto* bytes = reinterpret_cast<const unsigned char*>(buffer_.data()) + pos;
        const std::uint32_t length = read_u32_le(bytes + 13);
        if (length > max_payload_) {
            ++probe_pos_;
            continue;
        }
        const std::size_t required = envelope_overhead_size + static_cast<std::size_t>(length);
        if (pos + required > size) {
            // 只挂起「可能成帧」的候选：合法帧起点不会超过扫描窗口，且帧长不超过
            // max_payload，故 required 不会超过 head_ + 2*(max_payload+开销)。
            // 超出该上界的候选必然不是真帧，直接前进（避免熵级数据把探针表撑爆）。
            if (pos + required <= head_ + 2 * max_frame) {
                add_probe(pos, pos + required);
            }
            ++probe_pos_;
            continue;
        }
        if (required > probe_crc_left_) {
            // 数据已到齐但预算不够：挂起等预算累积（不重复扫描该位置）
            add_probe(pos, pos + required);
            ++probe_pos_;
            continue;
        }
        probe_crc_left_ -= required;
        if (verify_candidate(pos)) {
            probes_.clear();
            discard_until(pos);
            probe_pos_ = std::max(probe_pos_, head_ + 1);
            return true;
        }
        ++stats_.crc_failures;
        ++probe_pos_;
    }
    return false;
}

void frame_decoder::note_continuity(const frame_envelope& frame) noexcept {
    if (frame.restart()) {
        ++stats_.restart_frames;
    }
    if (!has_previous_) {
        has_previous_ = true;
        previous_seq_ = frame.seq;
        previous_timestamp_us_ = frame.timestamp_us;
        return;
    }
    if (!frame.restart()) {
        if (frame.seq != static_cast<std::uint32_t>(previous_seq_ + 1u)) {
            ++stats_.seq_gaps;
        }
        if (frame.timestamp_us < previous_timestamp_us_) {
            ++stats_.timestamp_regressions;
        }
    }
    previous_seq_ = frame.seq;
    previous_timestamp_us_ = frame.timestamp_us;
}

void frame_decoder::process(const frame_sink& sink) {
    for (;;) {
        const std::size_t available = buffer_.size() - head_;
        if (available == 0) {
            return;
        }
        const auto* base = reinterpret_cast<const unsigned char*>(buffer_.data()) + head_;
        if (!looks_like_candidate(base[0])) {
            discard_until(next_candidate(head_));
            continue;
        }
        if (available < envelope_header_size) {
            return; // 需要完整的 length 字段才能判断，等后续字节
        }
        const std::uint32_t length = read_u32_le(base + 13);
        if (length > max_payload_) {
            ++stats_.length_rejects;
            discard_until(head_ + 1);
            continue;
        }
        const std::size_t total = envelope_overhead_size + static_cast<std::size_t>(length);
        if (available < total) {
            // 半帧：增量前视后续完整帧（游标 + 预算 + 挂起候选，线性开销）
            if (lookahead()) {
                continue;
            }
            if (available > stall_budget_) {
                // 安全阀：pending 超预算且前视无果 -> 整段丢弃后重新同步
                if (!logged_stall_) {
                    logged_stall_ = true;
                    print(MES::_war, "<adb> envelope 解码 pending 超预算，整段丢弃后重新同步");
                }
                discard_until(buffer_.size());
                return;
            }
            return; // 没有可确认的后续完整帧：继续等字节，不猜测
        }
        const std::uint32_t expected = read_u32_le(base + envelope_header_size + length);
        const std::uint32_t actual =
            crc32c(std::string_view(buffer_.data() + head_, envelope_header_size + length));
        if (expected != actual) {
            ++stats_.crc_failures;
            discard_until(head_ + 1);
            continue;
        }

        frame_envelope frame;
        frame.version = static_cast<std::uint8_t>(base[0] & envelope_version_mask);
        frame.flags = static_cast<std::uint8_t>(base[0] & 0xF0u);
        frame.seq = read_u32_le(base + 1);
        frame.timestamp_us = read_u64_le(base + 5);
        frame.payload_size = length;
        frame.checksum = expected;
        frame.checksum_ok = true;
        frame.payload = std::string_view(buffer_.data() + head_ + envelope_header_size, length);

        note_continuity(frame);
        ++stats_.frames;
        stats_.payload_bytes += static_cast<std::uint64_t>(length);
        head_ += total;
        in_discard_run_ = false; // 出帧后重新开始计「连续丢弃段」
        if (probe_pos_ <= head_) {
            probe_pos_ = head_ + 1;
        }

        if (!sink(frame)) {
            return;
        }
    }
}

void frame_decoder::feed_into(std::string_view chunk, const frame_sink& sink) {
    if (!chunk.empty()) {
        // 调用方可能把内部视图再喂回来：重叠时先做独立副本，避免 append 重分布后悬垂
        const auto chunk_begin = reinterpret_cast<std::uintptr_t>(chunk.data());
        const auto buffer_begin = reinterpret_cast<std::uintptr_t>(buffer_.data());
        const auto buffer_end = buffer_begin + buffer_.size();
        if (chunk_begin >= buffer_begin && chunk_begin < buffer_end) {
            const std::string copy(chunk);
            buffer_.append(copy);
        } else {
            buffer_.append(chunk.data(), chunk.size());
        }
        // 前视 CRC 预算按输入字节累积（有上限）：总前视开销 ≤ 输入字节 + 上限，
        // 与输入线性相关；大帧被分块喂入时不会出现「每 feed 重算整帧 CRC」。
        const std::size_t cap = max_payload_ + envelope_overhead_size;
        const std::size_t gain = std::max(k_probe_crc_min_budget, chunk.size());
        probe_crc_left_ = std::min(probe_crc_left_ + gain, cap);
    }
    process(sink);
    compact();
}

std::vector<decoded_frame> frame_decoder::feed(std::string_view chunk) {
    std::vector<decoded_frame> frames;
    feed_into(chunk, [&frames](const frame_envelope& frame) {
        decoded_frame decoded;
        decoded.envelope = frame;
        decoded.envelope.payload = std::string_view();
        if (!frame.payload.empty()) {
            decoded.payload.assign(frame.payload.data(), frame.payload.size());
        }
        frames.push_back(std::move(decoded));
        return true;
    });
    return frames;
}

void frame_decoder::reset() noexcept {
    buffer_.clear();
    head_ = 0;
    probes_.clear();
    probe_pos_ = 0;
    probe_crc_left_ = 0;
    in_discard_run_ = false;
    has_previous_ = false;
    previous_seq_ = 0;
    previous_timestamp_us_ = 0;
}

void frame_decoder::compact() {
    if (head_ == 0) {
        return;
    }
    if (head_ >= buffer_.size()) {
        buffer_.clear();
        head_ = 0;
        probes_.clear();
        probe_pos_ = 0;
        return;
    }
    if (head_ * 2 >= buffer_.size() || head_ >= k_compact_max_prefix) {
        const std::size_t shift = head_;
        buffer_.erase(0, shift);
        head_ = 0;
        // 前视游标与挂起候选的下标同步左移（二者都 > 旧 head_，故不会下溢）
        probe_pos_ = probe_pos_ > shift ? probe_pos_ - shift : 0;
        for (auto& probe : probes_) {
            probe.pos = probe.pos > shift ? probe.pos - shift : 0;
            probe.required = probe.required > shift ? probe.required - shift : 0;
        }
    }
}

} // namespace comm::adb::detail
