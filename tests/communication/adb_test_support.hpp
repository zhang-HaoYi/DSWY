/**
 * @file adb_test_support.hpp
 * @brief communication/adb 测试辅助（合成 Annex-B 码流、切块、字节篡改）
 * @details 仅被 tests/communication/test_adb.cpp 包含；不引入任何外部依赖，
 *          也不包含库内部实现头（除公共的 envelope_view.hpp 用于常量）。
 *          由 mylib_add_simple_test 直接编译 test_adb.cpp 即可（同目录 quoted include）。
 */

#pragma once

#include <communication/adb/envelope_view.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace adb_test {

/// 构造 Annex-B 起始码（3 或 4 字节；其它值按 4 字节处理）
inline std::string start_code(std::size_t size) {
    if (size == 3) {
        return std::string("\x00\x00\x01", 3);
    }
    return std::string("\x00\x00\x00\x01", 4);
}

/// 合成 H.264 NAL：起始码 + NAL 头（ref_idc=3 | type） + body_size 个填充字节
inline std::string h264_nal(std::uint8_t nal_type, std::size_t body_size, char fill = '\x11',
                            std::size_t sc_size = 4) {
    std::string unit = start_code(sc_size);
    unit.push_back(static_cast<char>(0x60u | (nal_type & 0x1Fu)));
    unit.append(body_size, fill);
    return unit;
}

/// 合成 H.265 NAL：起始码 + 2 字节头（type<<1、layer/tid）+ body_size 个填充字节
inline std::string h265_nal(std::uint8_t nal_type, std::size_t body_size, char fill = '\x22',
                            std::size_t sc_size = 4) {
    std::string unit = start_code(sc_size);
    unit.push_back(static_cast<char>((nal_type & 0x3Fu) << 1));
    unit.push_back('\x01');
    unit.append(body_size, fill);
    return unit;
}

/// 按顺序拼接若干字节串
inline std::string concat(const std::vector<std::string>& parts) {
    std::string out;
    for (const auto& part : parts) {
        out += part;
    }
    return out;
}

/// 按固定块大小切分（返回的视图指向 data，调用方保证 data 生命周期）
inline std::vector<std::string_view> split_chunks(std::string_view data, std::size_t chunk_size) {
    std::vector<std::string_view> chunks;
    const std::size_t step = chunk_size == 0 ? 1 : chunk_size;
    for (std::size_t offset = 0; offset < data.size(); offset += step) {
        chunks.push_back(data.substr(offset, step));
    }
    return chunks;
}

/// 小端写 u32（用于篡改 length 字段等）
inline void write_u32_le(std::string& buffer, std::size_t offset, std::uint32_t value) {
    for (int index = 0; index < 4; ++index) {
        buffer[offset + static_cast<std::size_t>(index)] =
            static_cast<char>((value >> (8 * index)) & 0xFFu);
    }
}

/// 小端写 u64
inline void write_u64_le(std::string& buffer, std::size_t offset, std::uint64_t value) {
    for (int index = 0; index < 8; ++index) {
        buffer[offset + static_cast<std::size_t>(index)] =
            static_cast<char>((value >> (8 * index)) & 0xFFu);
    }
}

/// 小端读 u32
inline std::uint32_t read_u32_le(std::string_view buffer, std::size_t offset) {
    std::uint32_t value = 0;
    for (int index = 3; index >= 0; --index) {
        value = (value << 8) |
                static_cast<std::uint8_t>(
                    static_cast<unsigned char>(buffer[offset + static_cast<std::size_t>(index)]));
    }
    return value;
}

/// 小端读 u64
inline std::uint64_t read_u64_le(std::string_view buffer, std::size_t offset) {
    std::uint64_t value = 0;
    for (int index = 7; index >= 0; --index) {
        value = (value << 8) |
                static_cast<std::uint8_t>(
                    static_cast<unsigned char>(buffer[offset + static_cast<std::size_t>(index)]));
    }
    return value;
}

/// 是否以 4 字节起始码开头（envelope/NAL 规范化断言用）
inline bool starts_with_four_byte_start_code(std::string_view data) {
    return data.size() >= 4 && data.substr(0, 4) == std::string_view("\x00\x00\x00\x01", 4);
}

} // namespace adb_test
