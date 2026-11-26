/**
 * @file path_text.hpp
 * @brief 路径 ↔ 文本的唯一转换入口：**配置/内部一律 UTF-8**，native 只在进程拉起时用
 *
 * 设计（T3 static-web-shell 修复轮的最终形态）：
 *   - 配置字段（web_root / ledger_path / audit_path / plugin_scan_dirs）与日志文本
 *     统一按 **UTF-8** 存储与打印；
 *   - fs::path 的构造/提取一律走 u8 通道（`path(u8string)` / `path::u8string()`）——
 *     标准保证该通道是 UTF-8 ↔ 宽字符，与进程 locale / 系统 ACP 无关，
 *     故 `path → string → path` round-trip 恒不丢字符；
 *   - 只有「把窄串交给操作系统进程接口」（ProcessPipe 拉起自身）才用 native 语义，
 *     即 `to_native_narrow`（`path::string()`，失败回退 UTF-8）。
 *
 * 实测结论（勿回退到「设 locale」的老路）：
 *   1) MSVC 的 `path::string()` 宽→窄转换依赖**系统 ACP**（Win32 层，走
 *      WideCharToMultiByte 的 CP_ACP），**不受 C++ locale / C 运行库本地化设置影响**：
 *      `LC_ALL=C` 下中文路径仍能成功转换（字节为 GBK），只有 ACP 之外的字符
 *      （emoji、生僻字）才抛 std::system_error(1113 ERROR_NO_UNICODE_TRANSLATION)。
 *      `path::u8string()` 则恒成功。故 locale 设置既不能修复、也不会加重该转换风险。
 *   2) 曾据此在 main 首行做「C 运行库本地化 + C++ 全局 locale 强制切换」，
 *      实测两者对 path::string() 均无作用；而全局 locale 强制切换会把进程级数字
 *      格式化切成带千分位（日志里 8080 → 8,080、文件名 log_2,026-11-25.txt），
 *      属真实数据污染，已整体移除（T3 修复轮）。
 *   3) 配置层曾用 `to_native_narrow`（ACP/GBK 字节）存储，而静态层用窄字节构造 path
 *      （UTF-8 语义）→ round-trip 丢字符 → `fs::is_directory` 判为不存在 →
 *      「web_root 目录缺失」+ 静态资源全 403/404。修复即本文件：配置层改存 UTF-8。
 *
 * 网关对非 ASCII 路径的防线不是 locale 设置，而是：本文件的 UTF-8 通道
 * （to_utf8 / path_from_utf8）+ 各调用点的 try/catch + main 顶层兜底。
 *
 * 本头文件为 inline，无需改动 CMakeLists.txt。
 */
#pragma once

#include <filesystem>
#include <string>

namespace gateway {

/**
 * @brief path → UTF-8 字符串（不抛异常；配置存储 / 日志显示 / 错误页统一用它）
 *
 * 标准保证 u8string() 是宽 → UTF-8，不依赖进程 locale，也不会因代码页缺字失败。
 */
inline std::string to_utf8(const std::filesystem::path& p) {
    try {
#if defined(__cpp_lib_char8_t)
        const std::u8string u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
        return p.u8string();
#endif
    } catch (...) {
        // 极端坏路径：返回空串由调用方降级显示，绝不让异常外泄。
        return std::string();
    }
}

/**
 * @brief UTF-8 字符串 → path（不抛异常）
 *
 * 走标准保证的 u8 通道（`path(u8string)`），与 to_utf8 严格互逆；
 * 失败时退回窄构造，再失败返回空 path（调用方按「路径不存在」降级）。
 */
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

/**
 * @brief path → 本地窄字符串（不抛异常；**仅**用于交给操作系统进程接口的场合）
 *
 * 正常路径走 path::string()（native/ACP 语义，CreateProcess 等系统接口需要）；
 * 一旦发生代码页转换失败，回退到 UTF-8，保证进程不因该路径字符而崩溃（C7）。
 * 注意：**不要**把它的结果当作配置字段存储 —— 配置层一律 to_utf8。
 */
inline std::string to_native_narrow(const std::filesystem::path& p) {
    try {
        return p.string();
    } catch (...) {
        return to_utf8(p);
    }
}

} // namespace gateway
