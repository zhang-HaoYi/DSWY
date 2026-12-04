/**
 * @file path_text.h
 * @brief 路径与文本互转的唯一入口（UTF-8 通道，网关 path_text.hpp 同构）
 *
 * 设计口径：配置字段与 JSON 一律存 UTF-8；fs::path 与窄串互转只走 u8 通道
 * （u8string / path(u8string)），与进程 locale、系统 ACP 无关，round-trip 不丢字。
 * 禁止用 path::string() 取配置值（本地 ACP 语义，中文路径缺字时抛
 * std::system_error(1113)，逃逸到 main 即 0xC0000409）。
 * 本头为 inline，无需登记 CMake 源。
 */
#pragma once

#include <filesystem>
#include <string>

namespace lingshu {

/// path -> UTF-8 字符串（不抛异常；配置存储与日志显示统一用它）
inline std::string to_utf8(const std::filesystem::path& p) {
    try {
#if defined(__cpp_lib_char8_t)
        const std::u8string u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
        return p.u8string();
#endif
    } catch (...) {
        return std::string();
    }
}

/// UTF-8 字符串 -> path（不抛异常；与 to_utf8 严格互逆）
inline std::filesystem::path path_from_utf8(const std::string& s) {
    if (s.empty()) {
        return std::filesystem::path();
    }
#if defined(__cpp_lib_char8_t)
    try {
        std::u8string u8;
        u8.reserve(s.size());
        for (const char c : s) {
            u8.push_back(static_cast<char8_t>(static_cast<unsigned char>(c)));
        }
        return std::filesystem::path(u8);
    } catch (...) {
    }
#else
    try {
        return std::filesystem::u8path(s);
    } catch (...) {
    }
#endif
    try {
        return std::filesystem::path(s);
    } catch (...) {
        return std::filesystem::path();
    }
}

} // namespace lingshu
