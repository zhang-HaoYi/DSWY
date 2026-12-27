/**
 * @file envelope_view.hpp
 * @brief adb 帧 envelope 的公共视图（POD）、常量与枚举
 * @details 帧格式固定为小端序（与 C5 规格逐字节一致）：
 *
 *   | 偏移 | 长度 | 字段          | 说明                                        |
 *   |------|------|---------------|---------------------------------------------|
 *   | 0    | 1    | version       | 低 4 位 = 协议版本（当前 1），高 4 位 = flags |
 *   | 1    | 4    | seq           | 帧序号（u32 小端，回绕时按 u32 处理）        |
 *   | 5    | 8    | timestamp_us  | 采集时间戳（u64 微秒，小端）                 |
 *   | 13   | 4    | length        | payload 字节数（u32 小端，默认上限 8 MiB）   |
 *   | 17   | N    | payload       | 编码后的码流原始字节（不解码）                |
 *   | 17+N | 4    | crc32c        | CRC32C(17 字节头 + payload)，小端             |
 *
 *   flags（version 字节高 4 位，保持原始位序）：
 *     - bit4..5 = codec：0 = h264，1 = h265，2 = png，3 保留
 *     - bit6    = restart：本帧是流重启后的首帧
 *     - bit7    = keyframe：本帧为关键帧（IDR/IRAP 或 PNG 完整帧）
 *
 * 本头只暴露视图/常量/枚举（纯数据，不引入流/日志/实现依赖），不含编码器/解码器
 * 实现，也不新增导出符号：全部为 inline constexpr / inline。codec 的流输出重载
 * 放在 detail/envelope.hpp（仅 detail 层与测试使用），公共视图头保持纯数据。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include <cstddef>
#include <cstdint>
#include <string_view>

namespace comm::adb {

/// 帧头字节数（version 1 + seq 4 + timestamp 8 + length 4）
inline constexpr std::size_t envelope_header_size = 17;

/// 帧尾校验和字节数（CRC32C）
inline constexpr std::size_t envelope_checksum_size = 4;

/// 单帧固定开销（帧头 + 校验和），与 payload 长度无关
inline constexpr std::size_t envelope_overhead_size =
    envelope_header_size + envelope_checksum_size;

/// payload 默认上限（8 MiB）；解码器对声明长度超过上限的候选帧直接拒绝
inline constexpr std::size_t envelope_max_payload_default = 8u * 1024u * 1024u;

/// 协议版本号（version 字节低 4 位）
inline constexpr std::uint8_t envelope_version_current = 0x01;

/// version 字节低 4 位掩码（版本号）
inline constexpr std::uint8_t envelope_version_mask = 0x0F;

/// flags：codec 占 bit4..5
inline constexpr std::uint8_t frame_flag_codec_mask = 0x30;

/// flags：流重启后的首帧
inline constexpr std::uint8_t frame_flag_restart = 0x40;

/// flags：关键帧（IDR/IRAP）
inline constexpr std::uint8_t frame_flag_keyframe = 0x80;

/**
 * @brief 帧载荷的编码格式
 * @details 顺序与线上 codec 位一致（0/1/2），不得随意调整。
 */
enum class codec : std::uint8_t {
    h264 = 0, ///< H.264 / AVC（Annex-B 码流）
    h265 = 1, ///< H.265 / HEVC（Annex-B 码流）
    png = 2,  ///< PNG 单帧（PNG 兜底路径）
};

/// codec 的短名称（日志/断言用）
inline constexpr const char* codec_name(codec c) noexcept {
    switch (c) {
        case codec::h264: return "h264";
        case codec::h265: return "h265";
        case codec::png: return "png";
        default: return "unknown";
    }
}

/// 从 flags 高位取 codec 位（0..3，3 为保留值）
inline constexpr std::uint8_t codec_from_flags(std::uint8_t flags) noexcept {
    return static_cast<std::uint8_t>((flags & frame_flag_codec_mask) >> 4);
}

/// codec 位是否为已定义值（0/1/2）
inline constexpr bool codec_bits_valid(std::uint8_t bits) noexcept {
    return bits <= static_cast<std::uint8_t>(codec::png);
}

/// 组装 flags（高位原始位序），供编码器/测试构造帧头
inline constexpr std::uint8_t make_frame_flags(codec c, bool restart, bool keyframe) noexcept {
    std::uint8_t flags = static_cast<std::uint8_t>(
        (static_cast<std::uint8_t>(c) << 4) & frame_flag_codec_mask);
    if (restart) {
        flags = static_cast<std::uint8_t>(flags | frame_flag_restart);
    }
    if (keyframe) {
        flags = static_cast<std::uint8_t>(flags | frame_flag_keyframe);
    }
    return flags;
}

/// 由 flags 组装 version 字节（低 4 位版本号 | 高 4 位 flags）
inline constexpr std::uint8_t make_version_byte(std::uint8_t flags) noexcept {
    return static_cast<std::uint8_t>((flags & 0xF0) | (envelope_version_current & envelope_version_mask));
}

/// payload 长度对应的完整帧字节数（含头与校验和）
inline constexpr std::size_t envelope_frame_size(std::uint32_t payload_size) noexcept {
    return envelope_overhead_size + static_cast<std::size_t>(payload_size);
}

/**
 * @brief 单帧 envelope 的 POD 视图
 * @details 由解码器产出：payload 指向解码器内部缓冲，仅在回调期间有效；
 *          frame_decoder::feed() 返回的 decoded_frame 持有独立副本，可长期保存。
 *          编码器不返回此类型，只返回线格式字节串。
 */
struct frame_envelope {
    std::uint8_t version = 0;        ///< 低 4 位协议版本（解码后已掩掉 flags）
    std::uint8_t flags = 0;          ///< 高 4 位 flags（原始位序 bit4..bit7）
    std::uint32_t seq = 0;           ///< 帧序号
    std::uint64_t timestamp_us = 0;  ///< 采集时间戳（微秒）
    std::uint32_t payload_size = 0;  ///< 头部 length 字段（有效帧时等于 payload.size()）
    std::uint32_t checksum = 0;      ///< 头部携带的 CRC32C
    bool checksum_ok = false;        ///< 校验是否通过（解码器只产出通过校验的帧）
    std::string_view payload{};      ///< payload 视图（有效帧时长度 == payload_size）

    /// codec 位（0..3）
    constexpr std::uint8_t codec_bits() const noexcept { return codec_from_flags(flags); }

    /// 编码格式
    constexpr codec codec_type() const noexcept { return static_cast<codec>(codec_bits()); }

    /// 是否重启后的首帧
    constexpr bool restart() const noexcept { return (flags & frame_flag_restart) != 0; }

    /// 是否关键帧
    constexpr bool keyframe() const noexcept { return (flags & frame_flag_keyframe) != 0; }

    /// 线上 version 字节（版本号 | flags）
    constexpr std::uint8_t version_byte() const noexcept {
        return static_cast<std::uint8_t>((version & envelope_version_mask) | (flags & 0xF0));
    }

    /// 完整帧字节数（头 + payload + 校验和）
    constexpr std::size_t frame_size() const noexcept { return envelope_frame_size(payload_size); }
};

} // namespace comm::adb
