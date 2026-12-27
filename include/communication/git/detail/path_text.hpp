/**
 * @file path_text.hpp
 * @brief git 子模块内部「UTF-8 文本 ↔ std::filesystem::path」唯一转换入口
 * @details 根因同 adb 侧 path_text：std::filesystem::path(窄串) 的窄→宽转换跟随
 *          C locale，进程内一旦有人调用 setlocale(LC_ALL, "zh_CN.UTF-8")，非 ASCII
 *          且非 UTF-8 的路径会在窄串→宽串时抛 filesystem_error，调用点没有
 *          try/catch 就会 std::terminate。
 *
 *          因此 git 子模块内所有 path 构造都必须经过本入口：
 *          1. 先按 UTF-8 严格解码（MB_ERR_INVALID_CHARS）；
 *          2. 失败则按 CP_ACP 显式解码（与 locale 无关的 ANSI 语义）；
 *          3. 两者都失败返回空 path，由调用方按无效参数返回 invalid_argument；
 *          4. 全程 try/catch，绝不把异常抛给调用方。
 *
 *          约束：src/communication/git 目录内禁止出现窄串直接构造
 *          std::filesystem::path 的写法，统一走 from_utf8()；
 *          路径 → 文本统一走 to_utf8()（禁止裸 .string()）。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace comm::git::detail::path_text {

#ifdef _WIN32
/// 多字节 → 宽字符（显式代码页；失败返回 false，不抛异常）
inline bool wide_from_multibyte(const std::string& text, UINT code_page, DWORD flags,
                                std::wstring& out) {
    if (text.empty()) {
        out.clear();
        return true;
    }
    const int len = ::MultiByteToWideChar(code_page, flags, text.c_str(),
                                          static_cast<int>(text.size()), nullptr, 0);
    if (len <= 0) {
        return false;
    }
    out.assign(static_cast<std::size_t>(len), L'\0');
    const int written = ::MultiByteToWideChar(code_page, flags, text.c_str(),
                                              static_cast<int>(text.size()), out.data(), len);
    if (written <= 0) {
        out.clear();
        return false;
    }
    out.resize(static_cast<std::size_t>(written));
    return true;
}

/// 宽字符 → UTF-8（失败返回空串）
inline std::string utf8_from_wide(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int len = ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                          static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                          nullptr);
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(len), '\0');
    const int written = ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                              static_cast<int>(wide.size()), out.data(), len,
                                              nullptr, nullptr);
    if (written <= 0) {
        return {};
    }
    out.resize(static_cast<std::size_t>(written));
    return out;
}
#endif

/**
 * @brief UTF-8 文本 → 文件系统路径（永不抛异常；无法解码返回空 path）
 * @param utf8 UTF-8 文本；非法 UTF-8 时按 CP_ACP（系统 ANSI 代码页）显式解码
 */
inline std::filesystem::path from_utf8(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    try {
#ifdef _WIN32
        std::wstring wide;
        // 1) 严格 UTF-8
        if (wide_from_multibyte(utf8, CP_UTF8, MB_ERR_INVALID_CHARS, wide)) {
            return std::filesystem::path(wide);
        }
        // 2) 非法 UTF-8：按 CP_ACP 显式解码（不让 CRT 按当前 locale 猜编码）
        if (wide_from_multibyte(utf8, CP_ACP, 0, wide)) {
            return std::filesystem::path(wide);
        }
        // 3) 两条都失败：无效路径
        return {};
#else
        return std::filesystem::path(utf8);
#endif
    } catch (const std::exception&) {
        return {};
    }
}

/// 文件系统路径 → UTF-8 文本（永不抛异常；失败返回空串）
inline std::string to_utf8(const std::filesystem::path& path) {
    if (path.empty()) {
        return {};
    }
    try {
#ifdef _WIN32
        return utf8_from_wide(path.wstring());
#else
        return path.string();
#endif
    } catch (const std::exception&) {
        return {};
    }
}

} // namespace comm::git::detail::path_text
