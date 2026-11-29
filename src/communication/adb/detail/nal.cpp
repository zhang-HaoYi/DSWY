/**
 * @file nal.cpp
 * @brief Annex-B 起始码切分与 H.264/H.265 NAL 分类实现
 */

#include "communication/adb/detail/nal.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace comm::adb::detail {
namespace {

constexpr std::size_t npos = std::string::npos;

/// 查找第一个 00 00 01 模式的起点（指向第一个 0x00）；找不到返回 npos
std::size_t find_start_code_pattern(const std::string& buffer, std::size_t from) noexcept {
    const std::size_t size = buffer.size();
    if (from + 3 > size) {
        return npos;
    }
    for (std::size_t index = from; index + 3 <= size; ++index) {
        if (buffer[index] == '\0' && buffer[index + 1] == '\0' && buffer[index + 2] == '\x01') {
            return index;
        }
    }
    return npos;
}

/// H.264 NAL 分类（nal_unit_type 5 位）
nalu_kind classify_h264(std::uint8_t type) noexcept {
    if (type >= 1 && type <= 5) {
        return type == 5 ? nalu_kind::idr : nalu_kind::slice;
    }
    switch (type) {
        case 6: return nalu_kind::sei;
        case 7: return nalu_kind::sps;
        case 8: return nalu_kind::pps;
        default: return nalu_kind::other;
    }
}

/// H.265 NAL 分类（nal_unit_type 6 位）
nalu_kind classify_h265(std::uint8_t type) noexcept {
    if (type >= 16 && type <= 21) {
        // 19/20 = IDR，16..18 与 21 = BLA/CRA（同属 IRAP）
        return (type == 19 || type == 20) ? nalu_kind::idr : nalu_kind::irap;
    }
    switch (type) {
        case 32: return nalu_kind::vps;
        case 33: return nalu_kind::sps;
        case 34: return nalu_kind::pps;
        case 39:
        case 40: return nalu_kind::sei;
        default: break;
    }
    if (type <= 31) {
        return nalu_kind::slice; // 0..15 与 22..31 的 VCL 片
    }
    return nalu_kind::other;
}

} // namespace

annex_b_parser::annex_b_parser(codec c, bool normalize_start_code)
    : codec_(c), normalize_(normalize_start_code) {}

nalu_unit annex_b_parser::make_unit(std::size_t data_end) const {
    nalu_unit unit;
    unit.start_code_size = start_code_size_;
    const std::string_view body(buffer_.data() + start_code_size_, data_end - start_code_size_);
    if (normalize_) {
        static constexpr char k_four_byte_start_code[] = {'\0', '\0', '\0', '\x01'};
        unit.data.assign(k_four_byte_start_code, sizeof(k_four_byte_start_code));
        unit.prefix_size = sizeof(k_four_byte_start_code);
        unit.data.append(body.data(), body.size());
    } else {
        unit.data.assign(buffer_.data(), data_end);
        unit.prefix_size = start_code_size_;
    }
    if (!body.empty()) {
        const auto header = static_cast<unsigned char>(body[0]);
        if (codec_ == codec::h264) {
            unit.type = static_cast<std::uint8_t>(header & 0x1Fu);
            unit.kind = classify_h264(unit.type);
        } else {
            unit.type = static_cast<std::uint8_t>((header >> 1) & 0x3Fu);
            unit.kind = classify_h265(unit.type);
        }
        unit.keyframe = unit.kind == nalu_kind::idr || unit.kind == nalu_kind::irap;
        unit.parameter_set = unit.kind == nalu_kind::vps || unit.kind == nalu_kind::sps ||
                             unit.kind == nalu_kind::pps;
    }
    return unit;
}

std::vector<nalu_unit> annex_b_parser::feed(std::string_view chunk) {
    std::vector<nalu_unit> units;
    if (!applicable()) {
        return units;
    }
    if (!chunk.empty()) {
        // 与解码器一致：允许把内部视图再喂回来，重叠时先做独立副本
        const auto chunk_begin = reinterpret_cast<std::uintptr_t>(chunk.data());
        const auto buffer_begin = reinterpret_cast<std::uintptr_t>(buffer_.data());
        const auto buffer_end = buffer_begin + buffer_.size();
        if (chunk_begin >= buffer_begin && chunk_begin < buffer_end) {
            const std::string copy(chunk);
            buffer_.append(copy);
        } else {
            buffer_.append(chunk.data(), chunk.size());
        }
    }

    for (;;) {
        if (!pending_) {
            const std::size_t pattern = find_start_code_pattern(buffer_, search_from_);
            if (pattern == npos) {
                // 还没有起始码：保留尾部整段 0x00（可能是起始码的前导零/半截起始码），
                // 其余脏字节丢弃并计数
                const std::size_t size = buffer_.size();
                std::size_t keep = 0;
                while (keep < size && buffer_[size - 1 - keep] == '\0') {
                    ++keep;
                }
                if (size > keep) {
                    dropped_bytes_ += size - keep;
                    buffer_.erase(0, size - keep);
                }
                search_from_ = 0;
                break;
            }
            // 起始码紧邻的前导零按 Annex-B 规范并入起始码（前面的脏字节丢弃）
            std::size_t sc_begin = pattern;
            while (sc_begin > 0 && buffer_[sc_begin - 1] == '\0') {
                --sc_begin;
            }
            if (sc_begin > 0) {
                dropped_bytes_ += sc_begin;
                buffer_.erase(0, sc_begin);
            }
            start_code_size_ = (pattern - sc_begin) + 3;
            pending_ = true;
            scan_pos_ = start_code_size_;
            continue;
        }

        // 已有起始码：找下一个起始码，两起始码之间即一个 NAL 单元。
        // 搜索下界不得早于当前起始码末端，否则会重新命中当前起始码而死循环；
        // 回退 2 字节用于覆盖「上一块末尾是 00 00、本块开头是 01」的跨块情况。
        const std::size_t from =
            std::max(scan_pos_ > 2 ? scan_pos_ - 2 : 0, start_code_size_);
        const std::size_t next = find_start_code_pattern(buffer_, from);
        if (next == npos) {
            scan_pos_ = buffer_.size();
            break;
        }
        // 下一个起始码的前导零同样并入其自身，但不越过当前 NAL 的数据起点
        std::size_t sc_begin = next;
        while (sc_begin > start_code_size_ && buffer_[sc_begin - 1] == '\0') {
            --sc_begin;
        }
        const std::size_t data_end = sc_begin;
        const bool emits = data_end > start_code_size_;
        nalu_unit unit;
        if (emits) {
            unit = make_unit(data_end);
            ++units_;
        } else {
            ++empty_units_; // 两个起始码紧邻：零长度 NAL 丢弃
        }
        const std::size_t next_sc_len = next + 3 - data_end;
        buffer_.erase(0, data_end);
        start_code_size_ = next_sc_len;
        scan_pos_ = start_code_size_;
        if (emits) {
            units.push_back(std::move(unit));
        }
    }
    return units;
}

std::vector<nalu_unit> annex_b_parser::flush() {
    std::vector<nalu_unit> units;
    if (!applicable()) {
        return units;
    }
    if (!pending_) {
        if (!buffer_.empty()) {
            dropped_bytes_ += buffer_.size();
            buffer_.clear();
        }
        search_from_ = 0;
        return units;
    }
    // 尾部残片：可能被截断，按原样输出（类型判定只看 NAL 头字节）
    if (buffer_.size() > start_code_size_) {
        units.push_back(make_unit(buffer_.size()));
        ++units_;
    } else {
        ++empty_units_;
    }
    buffer_.clear();
    pending_ = false;
    start_code_size_ = 0;
    scan_pos_ = 0;
    search_from_ = 0;
    return units;
}

void annex_b_parser::reset() noexcept {
    buffer_.clear();
    pending_ = false;
    start_code_size_ = 0;
    scan_pos_ = 0;
    search_from_ = 0;
}

} // namespace comm::adb::detail
