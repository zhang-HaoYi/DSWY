/**
 * @file phone_pipe.hpp
 * @brief 手机管理（phone）共享支持头（header-only）：依赖查找 / 显示几何探针 / ffmpeg 解码管线
 *
 * 本头是 examples/手机管理 交付物的自包含运行支撑，由原 tests/communication/adb/adb_demo.cpp
 * 与 adb_decode_pipe.hpp 的能力整理而来，并做了三处交付级改造：
 *
 * 1. 依赖可执行文件查找顺序（adb / ffmpeg 等统一口径）
 *    显式路径（--adb / --ffmpeg）> 程序所在目录（file 模块 get_executable_path）/bin/<名称>/<exe>
 *    > 程序所在目录/res/bin/<名称>/<exe>（兼容旧布局）> 环境变量 > PATH。
 *    程序位置一律由 file::get_executable_path() 提供，不依赖当前工作目录。
 *
 * 2. 显示几何探针在网络设备下的可用性修复（用户报告的「网络连接下屏幕方向探针不可用」）
 *    根因有二，均已在 display_watcher 内修正：
 *    - 设备侧命令**非零退出**（部分 ROM 不支持 dumpsys window displays）此前被当成会话故障，
 *      直接关闭常驻 shell 并退避重开，于是探针永久失效；现在非零退出只记错误、保留会话，
 *      并立刻走多源回退；
 *    - 网络链路（serial 含 ':'）上 dumpsys 明显变慢，2s ack 超时会被判失败；现在默认
 *      4000ms、网络设备 8000ms，且首次超时重试一次再退避。
 *    多源回退链：dumpsys window displays(cur=WxH) → wm size + dumpsys input(SurfaceOrientation)
 *    → 保留上一次已知几何（不把可用几何清成 0x0）。
 *
 * 3. 显示尺寸（--show <分辨率>）
 *    display_spec 支持 720p / 1080p 两种常规分辨率（横竖由程序的帧朝向自适应）与 X:Y 显式尺寸；
 *    该尺寸只作用于**显示**：帧解码后等比缩放到该尺寸再显示，采集尺寸仍按设备几何自适应。
 *
 * H.26x 解码仍走 ffmpeg 子进程：NAL payload 写入 stdin，stdout 按 W*H*3 切 rawvideo bgr24 帧。
 */

#pragma once

#include "communication/adb/detail/transport.hpp"
#include "communication/adb/envelope_view.hpp"
#include "communication/process_pipe.hpp"
#include "file/path.hpp"
#include "message/console.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace phone {

namespace fs = std::filesystem;

// -----------------------------------------------------------------------------
// 基础工具
// -----------------------------------------------------------------------------

/**
 * @brief 控制台按 UTF-8 输出（启动时调用一次）
 * @details 走 message 模块的控制台管理：MES::get_console() 初始化时设置代码页 CP_UTF8、
 *          打开 ANSI 虚拟终端处理并执行 setlocale(LC_ALL, "zh_CN.UTF-8")。
 *          这是本程序控制台能正确显示中文的前提——UTF-8 源文件里的中文字面量若直接
 *          std::cout，Windows 控制台会按 ANSI(GBK) 解释而显示成乱码。
 *          路径侧的编码安全由本头的 path_to_utf8 / path_from_utf8 保证（显式 UTF-8，
 *          不依赖 CRT locale），因此这里的 locale 设置不会影响非 ASCII 路径解析。
 */
inline void enable_utf8_console() {
    MES::get_console().set_console_utf8();
}

/// 环境变量读取（不存在返回空串）
inline std::string env_or_empty(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

#if defined(_WIN32)
/// 环境变量名（ASCII）→ 宽字符
inline std::wstring to_wide_name(const char* name) {
    std::wstring wide;
    for (const char* p = name; p != nullptr && *p != '\0'; ++p) {
        wide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    }
    return wide;
}

/// 宽字符 → UTF-8 文本（失败返回空串，不抛异常）
inline std::string wide_to_utf8(const wchar_t* wide) {
    if (wide == nullptr || *wide == L'\0') return std::string();
    const int len = ::WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return std::string();
    std::string out(static_cast<std::size_t>(len - 1), '\0');
    const int written = ::WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), len, nullptr, nullptr);
    if (written <= 1) return std::string();
    out.resize(static_cast<std::size_t>(written - 1));
    return out;
}
#endif

/**
 * @brief 环境变量读取（UTF-8 语义）
 * @details Windows 下 std::getenv 给的是 ANSI(GBK) 字节，非 ASCII 路径直接当 UTF-8 用会
 *          变成非法序列。这里统一走 message 的控制台编码约定：先按 UTF-8 解释失败时由
 *          path_from_utf8 回退 ANSI 解码，行为与库侧 adb_path 解析保持一致。
 */
inline std::string env_utf8(const char* name) {
#if defined(_WIN32)
    // 宽字符环境变量 → UTF-8（与 MES 控制台同一编码约定，不经 CRT locale）
    const wchar_t* raw = _wgetenv(to_wide_name(name).c_str());
    if (raw == nullptr) return std::string();
    return wide_to_utf8(raw);
#else
    return env_or_empty(name);
#endif
}

/**
 * @brief 文件系统路径 → UTF-8 文本
 * @details 裸 path.string() 在 Windows 上给的是 ANSI 字节，控制台已切 UTF-8 时会乱码；
 *          这里统一转 UTF-8。编码转换只在一处实现，供所有依赖查找日志复用。
 */
inline std::string path_to_utf8(const fs::path& path) {
    if (path.empty()) return std::string();
#if defined(_WIN32)
    return wide_to_utf8(path.wstring().c_str());
#else
    return path.string();
#endif
}

/// UTF-8 文本 → path（Windows 下按 UTF-8 严格解码，失败回退 ANSI，绝不抛异常）
inline fs::path path_from_utf8(const std::string& text) {
    if (text.empty()) return fs::path();
    try {
#if defined(_WIN32)
        if (!text.empty()) {
            const int len = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                                  static_cast<int>(text.size()), nullptr, 0);
            if (len > 0) {
                std::wstring wide(static_cast<std::size_t>(len), L'\0');
                ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                      static_cast<int>(text.size()), wide.data(), len);
                return fs::path(wide);
            }
        }
        // 非法 UTF-8：按系统 ANSI 代码页显式解码（与库侧 adb 路径解析同口径）
        const int acp_len = ::MultiByteToWideChar(CP_ACP, 0, text.data(),
                                                  static_cast<int>(text.size()), nullptr, 0);
        if (acp_len <= 0) return fs::path();
        std::wstring acp_wide(static_cast<std::size_t>(acp_len), L'\0');
        ::MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()),
                              acp_wide.data(), acp_len);
        return fs::path(acp_wide);
#else
        return fs::path(text);
#endif
    } catch (...) {
        return fs::path();
    }
}

/// 是否普通文件
inline bool is_regular_file_path(const fs::path& path) {
    std::error_code ec;
    return !path.empty() && fs::is_regular_file(path, ec) && !ec;
}

// -----------------------------------------------------------------------------
// 1. 依赖可执行文件查找
//
// 查找顺序（adb / ffmpeg 等一切外部依赖统一遵守）：
//   1) 显式路径（调用方 --adb / --ffmpeg 传入）：非法即失败，不回退；
//   2) 程序位置（file 模块提供）/bin/<名称>/<exe>；
//   3) 程序位置/res/bin/<名称>/<exe>（兼容仓库既有 res/bin 布局）；
//   4) 环境变量（adb: MYLIB_ADB_PATH，ffmpeg: MYLIB_FFMPEG_PATH）；
//   5) PATH。
// 程序位置取 file::get_executable_path()，与当前工作目录无关。
// -----------------------------------------------------------------------------

/// 一次依赖查找的结果（origin 用于启动日志，说明「从哪一级命中的」）
struct tool_lookup {
    std::string path;
    std::string origin;
    std::string error;

    bool ok() const { return !path.empty(); }
};

/// 程序同级候选：<exe_dir>/bin/<dir_name>/<exe_name> 与 <exe_dir>/res/bin/<dir_name>/<exe_name>
/// @param dir_name 依赖子目录名（如 ADB、FFMPEG）；同时尝试其小写形式
inline std::vector<std::pair<fs::path, std::string>> exe_relative_candidates(
    const std::string& dir_name, const std::string& exe_name) {
    std::vector<std::pair<fs::path, std::string>> out;
    const fs::path exe = file::get_executable_path();
    if (exe.empty()) return out;
    const fs::path exe_dir = exe.parent_path();
    if (exe_dir.empty()) return out;

    std::vector<std::string> names{dir_name};
    std::string lower = dir_name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower != dir_name) names.push_back(lower);

    for (const auto& name : names) {
        out.emplace_back(exe_dir / "bin" / name / exe_name,
                         "程序目录 bin/" + name + "/" + exe_name);
        out.emplace_back(exe_dir / "res" / "bin" / name / exe_name,
                         "程序目录 res/bin/" + name + "/" + exe_name);
    }
    return out;
}

/// PATH 目录项（Windows ';'，POSIX ':'）
inline std::vector<fs::path> path_entries() {
    std::vector<fs::path> entries;
#if defined(_WIN32)
    const wchar_t* raw = _wgetenv(L"PATH");
    if (raw == nullptr) return entries;
    const std::wstring text(raw);
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find(L';', start);
        const std::size_t stop = end == std::wstring::npos ? text.size() : end;
        std::wstring item = text.substr(start, stop - start);
        if (item.size() >= 2 && item.front() == L'"' && item.back() == L'"') {
            item = item.substr(1, item.size() - 2);
        }
        if (!item.empty()) entries.emplace_back(item);
        if (end == std::wstring::npos) break;
        start = stop + 1;
    }
#else
    const char* raw = std::getenv("PATH");
    if (raw == nullptr) return entries;
    const std::string text(raw);
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find(':', start);
        const std::size_t stop = end == std::string::npos ? text.size() : end;
        const std::string item = text.substr(start, stop - start);
        if (!item.empty()) entries.emplace_back(item);
        if (end == std::string::npos) break;
        start = stop + 1;
    }
#endif
    return entries;
}

/**
 * @brief 按统一顺序查找一个外部依赖可执行文件
 * @param explicit_path 显式路径（空 = 不指定）
 * @param dir_name 程序同级子目录名（如 "ADB"）
 * @param exe_names 候选文件名（按顺序尝试，如 {"adb.exe","adb"}）
 * @param env_var 环境变量名（空 = 跳过该级）
 */
inline tool_lookup find_tool(const std::string& explicit_path, const std::string& dir_name,
                             const std::vector<std::string>& exe_names, const std::string& env_var) {
    tool_lookup result;

    // 1) 显式路径：非法即失败，不回退（避免「配错了却静默用了别的 adb」）
    if (!explicit_path.empty()) {
        const fs::path path = path_from_utf8(explicit_path);
        if (!is_regular_file_path(path)) {
            result.error = "显式路径不存在或不是普通文件: " + explicit_path;
            return result;
        }
        result.path = explicit_path;
        result.origin = "显式参数";
        return result;
    }

    // 2/3) 程序所在目录：bin/<名称>/ 与 res/bin/<名称>/
    for (const auto& exe_name : exe_names) {
        for (const auto& item : exe_relative_candidates(dir_name, exe_name)) {
            if (is_regular_file_path(item.first)) {
                result.path = path_to_utf8(item.first);
                result.origin = item.second;
                return result;
            }
        }
    }

    // 4) 环境变量
    if (!env_var.empty()) {
        const std::string env = env_utf8(env_var.c_str());
        if (!env.empty()) {
            if (is_regular_file_path(path_from_utf8(env))) {
                result.path = env;
                result.origin = "环境变量 " + env_var;
                return result;
            }
            result.error = "环境变量 " + env_var + " 指向的路径无效: " + env;
            return result;
        }
    }

    // 5) PATH
    for (const auto& dir : path_entries()) {
        for (const auto& exe_name : exe_names) {
            const fs::path candidate = dir / exe_name;
            if (is_regular_file_path(candidate)) {
                result.path = path_to_utf8(candidate);
                result.origin = "PATH";
                return result;
            }
        }
    }

    if (result.error.empty()) {
        result.error = "未在「程序目录 bin/" + dir_name + "」/「res/bin/" + dir_name +
                       "」/ 环境变量 / PATH 中找到可执行文件";
    }
    return result;
}

// -----------------------------------------------------------------------------
// 2. 显示几何（横竖屏）
//
// 采集侧根因：screenrecord --size 在进程生命周期内固定，设备旋转后系统把内容缩放后
// 信箱化塞进旧尺寸。因此采集尺寸取设备当前显示几何的同比例等比缩小版；设备旋转后由
// 调用方重启屏幕流换尺寸。显示侧只按帧真实宽高比调整窗口，不在画布里补黑边。
// -----------------------------------------------------------------------------

/// 设备当前显示几何（宽高为像素）
struct display_geometry {
    int width = 0;
    int height = 0;

    bool valid() const noexcept { return width > 0 && height > 0; }

    bool operator==(const display_geometry& other) const noexcept {
        return width == other.width && height == other.height;
    }
    bool operator!=(const display_geometry& other) const noexcept { return !(*this == other); }

    std::string to_string() const { return std::to_string(width) + "x" + std::to_string(height); }
};

/// 解析 dumpsys window displays 的当前显示尺寸
/// @details 首选 cur=WxH；回退 init=WxH + mDisplayRotation=ROTATION_N；都没有返回 {0,0}
inline display_geometry parse_display_geometry(const std::string& dump) {
    auto parse_after = [&dump](const char* key, int& out_w, int& out_h) -> bool {
        const std::size_t key_len = std::strlen(key);
        std::size_t pos = dump.find(key);
        while (pos != std::string::npos) {
            const bool at_boundary =
                pos == 0 || std::isspace(static_cast<unsigned char>(dump[pos - 1])) != 0 ||
                dump[pos - 1] == '(' || dump[pos - 1] == ',' || dump[pos - 1] == ']';
            if (at_boundary) break;
            pos = dump.find(key, pos + 1);
        }
        if (pos == std::string::npos) return false;
        std::size_t i = pos + key_len;
        std::size_t j = i;
        while (j < dump.size() && std::isdigit(static_cast<unsigned char>(dump[j])) != 0) ++j;
        if (j == i) return false;
        const int w = std::atoi(dump.substr(i, j - i).c_str());
        if (j >= dump.size() || dump[j] != 'x') return false;
        const std::size_t k = j + 1;
        std::size_t m = k;
        while (m < dump.size() && std::isdigit(static_cast<unsigned char>(dump[m])) != 0) ++m;
        if (m == k) return false;
        const int h = std::atoi(dump.substr(k, m - k).c_str());
        if (w <= 0 || h <= 0) return false;
        out_w = w;
        out_h = h;
        return true;
    };

    display_geometry geometry;
    if (parse_after("cur=", geometry.width, geometry.height)) {
        return geometry;
    }
    int physical_w = 0;
    int physical_h = 0;
    if (parse_after("init=", physical_w, physical_h)) {
        int rotation = 0;
        static constexpr const char* k_rotation_key = "mDisplayRotation=ROTATION_";
        const std::size_t rotation_pos = dump.find(k_rotation_key);
        if (rotation_pos != std::string::npos) {
            rotation = std::atoi(dump.c_str() + rotation_pos + std::strlen(k_rotation_key));
        }
        if (rotation == 90 || rotation == 270) return display_geometry{physical_h, physical_w};
        return display_geometry{physical_w, physical_h};
    }
    return display_geometry{};
}

/// 解析 wm size：优先 Override size（显示覆盖），否则 Physical size
inline bool parse_wm_size(const std::string& text, int& out_w, int& out_h) {
    const std::size_t found = text.find("x");
    if (found == std::string::npos) return false;

    auto take_last_pair = [&text](std::size_t& cursor, int& w, int& h) -> bool {
        // 向后找「数字 x 数字」
        for (std::size_t i = cursor; i < text.size(); ++i) {
            if (std::isdigit(static_cast<unsigned char>(text[i])) == 0) continue;
            std::size_t j = i;
            while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j])) != 0) ++j;
            if (j >= text.size() || (text[j] != 'x' && text[j] != 'X')) continue;
            std::size_t m = j + 1;
            while (m < text.size() && std::isdigit(static_cast<unsigned char>(text[m])) != 0) ++m;
            if (m == j + 1) continue;
            w = std::atoi(text.substr(i, j - i).c_str());
            h = std::atoi(text.substr(j + 1, m - j - 1).c_str());
            cursor = m;
            return w > 0 && h > 0;
        }
        return false;
    };

    // Override size 优先（部分设备会把显示区覆盖成更小尺寸）
    const std::size_t override_pos = text.find("Override size:");
    if (override_pos != std::string::npos) {
        std::size_t cursor = override_pos;
        int w = 0;
        int h = 0;
        if (take_last_pair(cursor, w, h)) {
            out_w = w;
            out_h = h;
            return true;
        }
    }
    std::size_t cursor = 0;
    int w = 0;
    int h = 0;
    if (take_last_pair(cursor, w, h)) {
        out_w = w;
        out_h = h;
        return true;
    }
    return false;
}

/// 解析 dumpsys input 的 SurfaceOrientation（AOSP 0/1/2/3 = 0°/90°/180°/270°）
/// @return 0..3，未命中返回 -1
inline int parse_surface_orientation(const std::string& text) {
    const std::size_t pos = text.find("SurfaceOrientation:");
    if (pos == std::string::npos) return -1;
    std::size_t i = pos + std::strlen("SurfaceOrientation:");
    while (i < text.size() && !std::isdigit(static_cast<unsigned char>(text[i])) &&
           text[i] != '-') {
        ++i;
    }
    if (i >= text.size()) return -1;
    const int value = std::atoi(text.c_str() + i);
    if (value < 0 || value > 3) return -1;
    return value;
}

/// 采集长边上限（像素）：与观看程序旧默认 720x1280 同量级，保住软编帧率
inline constexpr int k_capture_long_side = 1280;

/// 按设备显示几何选采集尺寸：同朝向、同比例的等比缩小版本（长边 <= k_capture_long_side）
inline display_geometry capture_size_for_display(const display_geometry& geometry) {
    if (!geometry.valid()) return display_geometry{0, 0};
    const int long_side = std::max(geometry.width, geometry.height);
    const double scale =
        long_side > k_capture_long_side ? static_cast<double>(k_capture_long_side) / long_side : 1.0;
    int width = static_cast<int>(std::lround(geometry.width * scale));
    int height = static_cast<int>(std::lround(geometry.height * scale));
    width -= width % 2; // screenrecord 要求偶数宽高
    height -= height % 2;
    if (width < 2) width = 2;
    if (height < 2) height = 2;
    return display_geometry{width, height};
}

/// 帧尺寸 / 显示框（像素）
struct frame_box {
    int width = 0;
    int height = 0;
};

/// 按帧真实宽高比等比缩放到 (budget_w, budget_h) 内（不放大超过 1:1）
inline frame_box fit_frame_box(int frame_w, int frame_h, int budget_w, int budget_h) {
    if (frame_w <= 0 || frame_h <= 0) return frame_box{frame_w, frame_h};
    if (budget_w <= 0 || budget_h <= 0) return frame_box{frame_w, frame_h};
    const double scale = std::min(1.0, std::min(static_cast<double>(budget_w) / frame_w,
                                            static_cast<double>(budget_h) / frame_h));
    return frame_box{std::max(1, static_cast<int>(std::lround(frame_w * scale))),
                     std::max(1, static_cast<int>(std::lround(frame_h * scale)))};
}

/// 显示预算：主屏可用区域的 85%（非 Windows 平台固定 1280x800）
inline frame_box screen_budget() {
#if defined(_WIN32)
    const int screen_w = ::GetSystemMetrics(SM_CXSCREEN);
    const int screen_h = ::GetSystemMetrics(SM_CYSCREEN);
    if (screen_w > 0 && screen_h > 0) {
        return frame_box{std::max(320, (screen_w * 85) / 100), std::max(240, (screen_h * 85) / 100)};
    }
#endif
    return frame_box{1280, 800};
}

// -----------------------------------------------------------------------------
// 3. 显示尺寸（--show <分辨率>）
//
// 只作用于显示：解码后的帧等比缩放到该尺寸再显示；采集尺寸仍按设备几何自适应。
// 支持的写法：
//   720p        —— 1280x720，横竖由帧朝向自适应（竖屏帧 => 720x1280）
//   1080p       —— 1920x1080，横竖同上
//   <X>:<Y>     —— 显式显示尺寸（如 1000:600），帧等比缩放进该框，不拉伸变形
// -----------------------------------------------------------------------------

struct display_spec {
    bool set = false;         ///< 是否指定了 --show
    bool preset = false;      ///< true = 720p/1080p 预设（随帧朝向自适应）
    int long_side = 0;        ///< 预设：长边像素
    int short_side = 0;       ///< 预设：短边像素
    int width = 0;            ///< 显式尺寸宽
    int height = 0;           ///< 显式尺寸高
    std::string text;         ///< 用户原始输入（日志用）

    /// 按帧朝向解析出显示框
    frame_box box_for_frame(int frame_w, int frame_h) const {
        if (!set) return frame_box{frame_w, frame_h};
        if (preset) {
            const bool landscape = frame_w >= frame_h;
            return landscape ? frame_box{long_side, short_side}
                             : frame_box{short_side, long_side};
        }
        return frame_box{width, height};
    }

    std::string describe() const {
        if (!set) return "未指定（按帧原始比例缩放到屏幕预算内）";
        if (preset) return text + "（长边 " + std::to_string(long_side) + "，横竖随帧自适应）";
        return text + "（" + std::to_string(width) + "x" + std::to_string(height) + "）";
    }
};

/**
 * @brief 解析 --show 的分辨率参数
 * @param text 720p | 1080p | <X>:<Y>（也接受 <X>x<Y>）
 * @param out 解析结果
 * @param err 失败原因
 */
inline bool parse_display_spec(const std::string& text, display_spec& out, std::string& err) {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    out = display_spec{};
    out.set = true;
    out.text = text;

    if (lower == "720p") {
        out.preset = true;
        out.long_side = 1280;
        out.short_side = 720;
        return true;
    }
    if (lower == "1080p") {
        out.preset = true;
        out.long_side = 1920;
        out.short_side = 1080;
        return true;
    }

    const std::size_t sep = lower.find_first_of(":x");
    if (sep == std::string::npos) {
        err = "无法识别的分辨率: " + text + "（可用 720p / 1080p / <宽>:<高>）";
        return false;
    }
    const std::string left = lower.substr(0, sep);
    const std::string right = lower.substr(sep + 1);
    auto to_positive = [](const std::string& s, int& value) -> bool {
        if (s.empty()) return false;
        for (char ch : s) {
            if (std::isdigit(static_cast<unsigned char>(ch)) == 0) return false;
        }
        const long parsed = std::strtol(s.c_str(), nullptr, 10);
        if (parsed < 16 || parsed > 16384) return false;
        value = static_cast<int>(parsed);
        return true;
    };
    int w = 0;
    int h = 0;
    if (!to_positive(left, w) || !to_positive(right, h)) {
        err = "分辨率非法: " + text + "（宽高需为 16..16384 的正整数，格式 <宽>:<高>）";
        return false;
    }
    out.preset = false;
    out.width = w;
    out.height = h;
    return true;
}

// -----------------------------------------------------------------------------
// 4. 显示几何探针（多源回退）
//
// 修复「网络连接下屏幕方向探针不可用」：
// - 设备侧命令非零退出不再被当成会话故障（部分 ROM 不支持 dumpsys window displays）；
// - 网络设备（serial 含 ':'）使用更长的 ack 超时；
// - 主源失败时回退 wm size + dumpsys input；
// - 全部失败时保留上一次已知几何，不把可用几何清成 0x0。
// -----------------------------------------------------------------------------

/// 轮询周期自适应上限：连续失败时逐步拉长，避免在慢链路上继续加压
inline constexpr int k_probe_max_interval_ms = 8000;

/// 探针结果
struct geometry_probe_result {
    display_geometry geometry;
    std::string source;  ///< 命中的来源（dumpsys window displays / wm size+SurfaceOrientation）
    std::string error;   ///< 失败原因（成功时为空）

    bool ok() const { return geometry.valid(); }
};

/// serial 是否网络设备（adb connect host:port）
inline bool is_network_serial(const std::string& serial) {
    return serial.find(':') != std::string::npos;
}

/// 探针 ack 超时：网络链路明显更慢（且屏幕流同时占用同一 adb server），给足预算
/// @details 超时过小会让 dumpsys 在链路抖动时被判失败——这正是「网络连接下屏幕方向探针
///          不可用」的直接诱因之一。本地 6s、网络 15s；真正卡死由下面的失败计数与退避兜住。
inline int probe_ack_timeout_ms(const std::string& serial) {
    return is_network_serial(serial) ? 15000 : 6000;
}

/// 运行一次 adb 命令并收集 stdout（有界等待；失败/超时返回已收到的字节）
inline std::string run_adb_capture(const std::string& executable,
                                   const std::vector<std::string>& args, int timeout_ms) {
    if (executable.empty()) return {};
    comm::ProcessPipe pipe(executable, args);
    pipe.set_max_buffer_size(4u * 1024u * 1024u);
    if (!pipe.start().ok()) return {};
    std::string out;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1, timeout_ms));
    while (std::chrono::steady_clock::now() < deadline) {
        std::string chunk = pipe.read_output(50);
        if (!chunk.empty()) out += chunk;
        if (!pipe.is_running()) {
            out += pipe.read_output(0);
            break;
        }
    }
    pipe.stop();
    return out;
}

/// 一次性查询显示几何（含多源回退；阻塞）
inline geometry_probe_result query_display_geometry(const std::string& adb_path,
                                                    const std::string& serial,
                                                    int timeout_ms = 0) {
    geometry_probe_result result;
    if (adb_path.empty()) {
        result.error = "adb 路径为空";
        return result;
    }
    const int budget = timeout_ms > 0 ? timeout_ms : probe_ack_timeout_ms(serial);

    std::vector<std::string> prefix;
    if (!serial.empty()) {
        prefix.emplace_back("-s");
        prefix.emplace_back(serial);
    }

    auto shell_args = [&prefix](const std::vector<std::string>& command) {
        std::vector<std::string> args = prefix;
        args.emplace_back("shell");
        args.insert(args.end(), command.begin(), command.end());
        return args;
    };

    // 1) dumpsys window displays（首选：直接给出当前显示区域 cur=）
    const std::string window_dump =
        run_adb_capture(adb_path, shell_args({"dumpsys", "window", "displays"}), budget);
    result.geometry = parse_display_geometry(window_dump);
    if (result.geometry.valid()) {
        result.source = "dumpsys window displays";
        return result;
    }

    // 2) wm size + dumpsys input（回退：物理尺寸 + SurfaceOrientation）
    int panel_w = 0;
    int panel_h = 0;
    const std::string size_dump = run_adb_capture(adb_path, shell_args({"wm", "size"}), budget);
    if (!parse_wm_size(size_dump, panel_w, panel_h)) {
        result.error = "dumpsys window displays 未给出 cur=，wm size 也无法解析";
        return result;
    }
    const std::string input_dump =
        run_adb_capture(adb_path, shell_args({"dumpsys", "input"}), budget);
    const int orientation = parse_surface_orientation(input_dump);
    if (orientation == 1 || orientation == 3) {
        result.geometry = display_geometry{panel_h, panel_w};
    } else {
        result.geometry = display_geometry{panel_w, panel_h};
    }
    result.source = orientation >= 0 ? "wm size + dumpsys input(SurfaceOrientation)"
                                     : "wm size（朝向未知，按 0°）";
    return result;
}

/**
 * @brief 后台轮询设备显示几何：横竖屏切换 / 尺寸覆盖变化时 latest() 跟着变
 * @details 用一条常驻 adb shell（shell 协议 + ack 哨兵）执行 dumpsys，不每轮新建 adb 进程。
 *          失败处理分两类（这是「网络连接下探针不可用」的修复核心）：
 *          - 设备侧命令非零退出：只记错误并走多源回退，**不关闭**会话；
 *          - 会话级故障（进程退出 / ack 超时）：关闭并按 1s/2s/4s/5s 退避重开。
 *          任何一次探针失败都保留上一次已知几何。
 */
class display_watcher {
public:
    display_watcher() = default;
    ~display_watcher() { stop(); }
    display_watcher(const display_watcher&) = delete;
    display_watcher& operator=(const display_watcher&) = delete;

    bool start(const std::string& adb_path, const std::string& serial, int interval_ms = 900) {
        stop();
        if (adb_path.empty()) return false;
        adb_path_ = adb_path;
        serial_ = serial;
        interval_ms_ = std::max(200, interval_ms);
        ack_timeout_ms_ = probe_ack_timeout_ms(serial);
        // 网络设备（adb connect host:port）在 screenrecord 运行期间只接受新建的 adb 连接，
        // 常驻 shell 会被判失效（实测 192.168.0.190:35553）。这类设备从一开始就用
        // 一次性 adb 进程轮询：一次性查询实测稳定（171~226 ms），且不会刷失败日志。
        use_persistent_shell_ = !is_network_serial(serial);
        if (!use_persistent_shell_) {
            std::cout << "[phone] 网络设备显示几何探针使用一次性 adb 轮询（常驻 shell 在串流期间"
                         "会被设备判失效）\n";
        }
        stop_.store(false);
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() {
        stop_.store(true);
        if (thread_.joinable()) thread_.join();
        shell_.close();
    }

    /**
     * @brief 等待常驻 shell 建立并完成首次探针（有界）
     * @details 必须在启动屏幕流**之前**调用：实测该设备在 screenrecord 运行期间，
     *          新建的 adb 连接会被判成 adb.e: device offline（新连接失败），
     *          因此探针连接必须先于串流建立并常驻复用，不能等串流跑起来再连。
     * @param timeout_ms 等待上限
     * @return true = 会话已就绪（无论首探是否拿到几何）
     */
    bool wait_ready(int timeout_ms) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(std::max(1, timeout_ms));
        while (std::chrono::steady_clock::now() < deadline) {
            if (polls_.load() > 0) return true;
            if (stop_.load()) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return polls_.load() > 0;
    }

    display_geometry latest() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return geometry_;
    }

    std::uint64_t hits() const { return hits_.load(); }
    std::uint64_t polls() const { return polls_.load(); }
    std::uint64_t shell_restarts() const { return shell_restarts_.load(); }
    std::uint64_t shell_starts() const { return shell_starts_.load(); }
    std::uint64_t failures() const { return failures_.load(); }
    std::uint64_t fallbacks() const { return fallbacks_.load(); }
    std::uint64_t command_errors() const { return command_errors_.load(); }
    /// 常驻会话失效后由一次性 adb 兜底取到几何的次数（诊断用）
    std::uint64_t nonpersistent_hits() const { return nonpersistent_hits_.load(); }

    std::string last_error() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return last_error_;
    }
    std::string last_source() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return last_source_;
    }

private:
    using steady_clock = std::chrono::steady_clock;

    void sleep_ms(int total_ms) const {
        for (int slept = 0; slept < total_ms && !stop_.load(); slept += 50) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(50, total_ms - slept)));
        }
    }

    /// 退避序列：1s → 2s → 4s → 8s → 10s 封顶（设备串流期间连不上时不要高频重连）
    static int next_backoff_ms(int current_ms) {
        if (current_ms <= 0) return 1000;
        return std::min(current_ms * 2, 10000);
    }

    void set_error(const std::string& text) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_error_ = text;
    }

    /// 一次合并探针：主源 + 回退源作为一批命令发出（共用一次 ack 与超时预算）
    /// @return false 表示会话级故障（进程退出等），调用方重开会话；单条命令超时不算故障
    /// @details 修复点：以前对 dumpsys / wm size / dumpsys input 各做一次 run_batch，
    ///          每次都要一个完整 ack 预算；在屏幕流占用同一 adb server 的慢链路上，
    ///          任一子命令超时就会让库打印「shell ack 超时且重试耗尽」并丢弃整个会话，
    ///          探针于是长期不可用。合并成一批后只占用一次预算，且设备侧不支持的
    ///          子命令只会让整批 ack 退出码非零，不会杀掉会话。
    bool probe_once() {
        std::vector<std::vector<std::string>> batch{
            {"dumpsys", "window", "displays"},
            {"wm", "size"},
            {"dumpsys", "input"},
        };
        auto ran = shell_.run_batch(batch, ack_timeout_ms_);
        if (!ran.ok()) {
            failures_.fetch_add(1);
            if (is_session_error(ran.error())) {
                // 实测（网络真机）：screenrecord 运行期间常驻 shell 会话会失效，
                // 但「另起一个一次性 adb 进程」查询仍然稳定（171~226 ms / 30 KB）。
                // 因此这里不放弃，先用一次性进程补一次几何，再让调用方重开会话。
                const geometry_probe_result one_shot =
                    query_display_geometry(adb_path_, serial_, probe_ack_timeout_ms(serial_));
                if (one_shot.ok()) {
                    nonpersistent_hits_.fetch_add(1);
                    accept(one_shot.geometry, "一次性 adb（" + one_shot.source + "）");
                    set_error("常驻会话失效，已用一次性 adb 取到几何: " + ran.error_string());
                } else {
                    set_error("显示几何探针会话故障: " + ran.error_string());
                }
                return false;
            }
            // 非零退出（某些 ROM 不支持 dumpsys window displays）：整批输出仍可能是好的，
            // 因此不直接判失败，交给下面的解析按来源逐级降级。
            command_errors_.fetch_add(1);
        }

        const std::string text = ran.ok() ? ran.value() : std::string();
        if (!text.empty()) {
            // 1) 主源：dumpsys window displays 的 cur=WxH
            const display_geometry window_geometry = parse_display_geometry(text);
            if (window_geometry.valid()) {
                accept(window_geometry, "dumpsys window displays");
                return true;
            }
            // 2) 回退：wm size + dumpsys input(SurfaceOrientation)
            fallbacks_.fetch_add(1);
            int panel_w = 0;
            int panel_h = 0;
            if (parse_wm_size(text, panel_w, panel_h)) {
                const int orientation = parse_surface_orientation(text);
                const display_geometry geometry =
                    (orientation == 1 || orientation == 3) ? display_geometry{panel_h, panel_w}
                                                           : display_geometry{panel_w, panel_h};
                accept(geometry, orientation >= 0 ? "wm size + SurfaceOrientation"
                                                  : "wm size（朝向未知，按 0°）");
                return true;
            }
        }

        // 3) 全部失败：保留上一次已知几何，只记录原因
        failures_.fetch_add(1);
        if (!ran.ok()) {
            set_error("dumpsys/wm 查询失败: " + ran.error_string());
        } else {
            set_error("dumpsys window displays 与 wm size 均无法解析");
        }
        return true;
    }

    static bool is_session_error(comm::adb::adb_error error) {
        return error == comm::adb::adb_error::shell_not_running ||
               error == comm::adb::adb_error::shell_ack_timeout ||
               error == comm::adb::adb_error::shell_restart_failed ||
               error == comm::adb::adb_error::process_io_failed;
    }

    void accept(const display_geometry& geometry, const std::string& source) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            geometry_ = geometry;
            last_source_ = source;
            last_error_.clear();
        }
        hits_.fetch_add(1);
    }

    void run() {
        namespace adb_detail = comm::adb::detail;

        comm::adb::adb_config config;
        config.adb_path = adb_path_;
        config.serial = serial_;
        config.shell_ack_timeout_ms = ack_timeout_ms_;
        // 本类自己负责「关闭 + 退避重开」；库内自动重启会隐藏会话抖动
        config.max_shell_restarts = 0;
        // dumpsys 输出只有几十 KB；收紧上限，异常堆积时尽快失败
        config.max_output_bytes = 1u << 20;

        int backoff_ms = 0;
        while (!stop_.load()) {
            if (!use_persistent_shell_) {
                // 一次性模式：不建常驻会话，每轮直接起一个 adb 进程
                const auto poll_started = steady_clock::now();
                polls_.fetch_add(1);
                const geometry_probe_result one_shot =
                    query_display_geometry(adb_path_, serial_, ack_timeout_ms_);
                if (one_shot.ok()) {
                    nonpersistent_hits_.fetch_add(1);
                    accept(one_shot.geometry, "一次性 adb（" + one_shot.source + "）");
                    failure_streak_ = 0;
                } else {
                    failures_.fetch_add(1);
                    ++failure_streak_;
                    set_error("一次性 adb 探针失败: " + one_shot.error);
                }
                const int interval = failure_streak_ > 0
                                         ? std::min(k_probe_max_interval_ms,
                                                    interval_ms_ + std::min(failure_streak_, 8) * 900)
                                         : interval_ms_;
                const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                            steady_clock::now() - poll_started)
                                            .count();
                sleep_ms(std::max(0, interval - static_cast<int>(elapsed_ms)));
                continue;
            }
            if (!transport_) {
                auto created = adb_detail::adb_transport::create(config);
                if (!created.ok()) {
                    set_error("创建 adb 传输层失败: " + created.error_string());
                    backoff_ms = next_backoff_ms(backoff_ms);
                    sleep_ms(backoff_ms);
                    continue;
                }
                transport_ = std::make_unique<adb_detail::adb_transport>(std::move(created.value()));
            }

            if (!shell_.running()) {
                auto opened = transport_->open_shell();
                if (!opened.ok()) {
                    set_error("打开常驻 adb shell 失败: " + opened.error_string());
                    shell_.close();
                    shell_restarts_.fetch_add(1);
                    backoff_ms = next_backoff_ms(backoff_ms);
                    sleep_ms(backoff_ms);
                    continue;
                }
                shell_ = std::move(opened.value());
                shell_starts_.fetch_add(1);
                backoff_ms = 0;
            }

            const auto poll_started = steady_clock::now();
            polls_.fetch_add(1);

            // 一次性模式：常驻 shell 在该设备上已证明不可用（串流期间设备只接受
            // 新建的 adb 连接），改用每轮一次性的 adb 进程，避免反复重建会话刷失败日志。
            if (!use_persistent_shell_) {
                const geometry_probe_result one_shot =
                    query_display_geometry(adb_path_, serial_, ack_timeout_ms_);
                if (one_shot.ok()) {
                    nonpersistent_hits_.fetch_add(1);
                    accept(one_shot.geometry, "一次性 adb（" + one_shot.source + "）");
                } else {
                    failures_.fetch_add(1);
                    set_error("一次性 adb 探针失败: " + one_shot.error);
                }
                sleep_ms(interval_ms_);
                continue;
            }

            const std::uint64_t hits_before = hits_.load();
            const bool healthy = probe_once();
            if (!healthy) {
                // 常驻会话失效：切到一次性模式（不再重建会话），后续轮询不受影响
                shell_restarts_.fetch_add(1);
                shell_.close();
                use_persistent_shell_ = false;
                persistent_failures_ = 0;
                std::cout << "[phone] 常驻 adb shell 在串流期间不可用，显示几何探针切换为"
                             "一次性 adb 进程轮询（" << adb_path_ << "）\n";
                continue;
            }

            // 轮询周期自适应：连续拿不到几何就逐步拉长间隔（上限 k_probe_max_interval_ms），
            // 一旦恢复立即回到目标周期，避免慢链路被固定 900ms 的轮询反复压满。
            if (hits_.load() > hits_before) {
                failure_streak_ = 0;
                backoff_ms = 0;
            } else {
                ++failure_streak_;
            }
            int interval = interval_ms_;
            if (failure_streak_ > 0) {
                const int grown = interval_ms_ + std::min(failure_streak_, 8) * 900;
                interval = std::min(k_probe_max_interval_ms, grown);
            }

            const std::uint64_t polls = polls_.load();
            if (polls % 10 == 0) {
                std::lock_guard<std::mutex> lock(mutex_);
                std::cout << "[phone] display_watcher: polls=" << polls
                          << " hits=" << hits_.load() << " fallbacks=" << fallbacks_.load()
                          << " cmd_errors=" << command_errors_.load()
                          << " shell_restarts=" << shell_restarts_.load()
                          << " interval_ms=" << interval
                          << " geometry=" << (geometry_.valid() ? geometry_.to_string() : "?")
                          << " source=" << (last_source_.empty() ? "?" : last_source_) << "\n";
            }

            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        steady_clock::now() - poll_started)
                                        .count();
            sleep_ms(std::max(0, interval - static_cast<int>(elapsed_ms)));
        }

        shell_.close();
        transport_.reset();
    }

    std::string adb_path_;
    std::string serial_;
    int interval_ms_ = 900;
    int ack_timeout_ms_ = 6000;
    int failure_streak_ = 0;
    /// 是否使用常驻 shell 轮询（false = 每轮一次性 adb 进程）
    /// 网络真机在 screenrecord 运行期间会让常驻 shell 失效，此时切到一次性模式最稳。
    bool use_persistent_shell_ = true;
    int persistent_failures_ = 0;
    mutable std::mutex mutex_;
    display_geometry geometry_;
    std::string last_error_;
    std::string last_source_;
    std::unique_ptr<comm::adb::detail::adb_transport> transport_;
    comm::adb::detail::shell_session shell_;
    std::atomic<std::uint64_t> hits_{0};
    std::atomic<std::uint64_t> polls_{0};
    std::atomic<std::uint64_t> shell_starts_{0};
    std::atomic<std::uint64_t> shell_restarts_{0};
    std::atomic<std::uint64_t> failures_{0};
    std::atomic<std::uint64_t> fallbacks_{0};
    std::atomic<std::uint64_t> command_errors_{0};
    std::atomic<std::uint64_t> nonpersistent_hits_{0}; ///< 一次性 adb 兜底命中次数
    std::atomic<bool> stop_{true};
    std::thread thread_;
};
// -----------------------------------------------------------------------------
// 5. ffmpeg 定位（解码 H.26x 用）
//
// 查找顺序与 adb 一致：显式 --ffmpeg > 程序目录 bin/FFMPEG > 程序目录 res/bin/FFMPEG
//                     > 环境变量 MYLIB_FFMPEG_PATH > PATH。
// 注意：仓库内置的精简版 ffmpeg 只有 rawvideo 解复用器、没有复用器，用它输出 rawvideo
// 会立刻报错退出，因此 Windows 下额外用一次 -muxers 低成本探测，挑真正能解码的那个。
// -----------------------------------------------------------------------------

/// 按统一顺序定位 ffmpeg（不做可用性探测）
inline tool_lookup find_ffmpeg_any(const std::string& explicit_path) {
#if defined(_WIN32)
    const std::vector<std::string> names{"ffmpeg.exe", "ffmpeg"};
#else
    const std::vector<std::string> names{"ffmpeg", "ffmpeg.exe"};
#endif
    return find_tool(explicit_path, "FFMPEG", names, "MYLIB_FFMPEG_PATH");
}

// -----------------------------------------------------------------------------
// 6. 子进程管道（ffmpeg 三管道直连）
//
// comm::ProcessPipe 启动 ffmpeg 子进程时 start() 会挂起，故 Windows 直连
// CreateProcessW 三管道：stdout/stderr 各一个读线程 + stdin 一个限长写线程，
// 写无进展超过 write_timeout_ms 判超时；stop() 先关 stdin 再 TerminateProcess 兜底，
// 全路径有界，不会挂死。POSIX 沿用 comm::ProcessPipe。
// -----------------------------------------------------------------------------
#if defined(_WIN32)
namespace detail {

inline std::wstring to_wide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) {
        const int m = ::MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (m <= 0) return std::wstring();
        std::wstring out(static_cast<std::size_t>(m), L'\0');
        ::MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), out.data(), m);
        return out;
    }
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

/// Windows 命令行参数引用（CommandLineToArgvW 规则：反斜杠在引号前才翻倍）
inline std::wstring quote_arg(const std::wstring& arg) {
    if (arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            backslashes = 0;
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(ch);
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

class child_pipe {
public:
    child_pipe() = default;
    ~child_pipe() { stop(); }
    child_pipe(const child_pipe&) = delete;
    child_pipe& operator=(const child_pipe&) = delete;

    void set_write_timeout_ms(int ms) { write_timeout_ms_ = ms; }

    bool start(const std::string& exe, const std::vector<std::string>& args) {
        if (running_) return true;
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr;
        auto close_all = [&] {
            for (HANDLE* h : {&in_r, &in_w, &out_r, &out_w, &err_r, &err_w}) {
                if (*h) { ::CloseHandle(*h); *h = nullptr; }
            }
        };
        if (!::CreatePipe(&in_r, &in_w, &sa, 255 * 1024)) { close_all(); return false; }
        if (!::CreatePipe(&out_r, &out_w, &sa, 1024 * 1024)) { close_all(); return false; }
        if (!::CreatePipe(&err_r, &err_w, &sa, 64 * 1024)) { close_all(); return false; }
        ::SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

        std::wstring cmd = quote_arg(to_wide(exe));
        for (const auto& a : args) {
            cmd.push_back(L' ');
            cmd += quote_arg(to_wide(a));
        }
        std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
        cmd_buf.push_back(L'\0');
        const std::wstring exe_w = to_wide(exe);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in_r;
        si.hStdOutput = out_w;
        si.hStdError = err_w;
        PROCESS_INFORMATION pi{};
        const BOOL ok = ::CreateProcessW(exe_w.c_str(), cmd_buf.data(), nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        ::CloseHandle(in_r);
        ::CloseHandle(out_w);
        ::CloseHandle(err_w);
        if (!ok) {
            ::CloseHandle(in_w);
            ::CloseHandle(out_r);
            ::CloseHandle(err_r);
            start_error_ = static_cast<int>(::GetLastError());
            return false;
        }
        ::CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        in_w_ = in_w;
        out_r_ = out_r;
        err_r_ = err_r;
        running_ = true;
        stop_.store(false);
        out_thread_ = std::thread([this] { pump_read(out_r_, out_buf_, out_mutex_, 64ull << 20); });
        err_thread_ = std::thread([this] { pump_read(err_r_, err_buf_, err_mutex_, 8ull << 10); });
        write_thread_ = std::thread([this] { pump_write(); });
        return true;
    }

    int start_error() const { return start_error_; }

    /// 追加一个 NAL 到写队列（有界；满则丢最旧，并计入 dropped）
    void feed(const std::string& nal) {
        if (!running_ || write_failed_ || write_timeout_) return;
        std::lock_guard<std::mutex> lock(wq_mutex_);
        constexpr std::size_t k_max_queue_bytes = 24ull << 20;
        if (queued_bytes_ + nal.size() > k_max_queue_bytes && !wq_.empty()) {
            queued_bytes_ -= wq_.front().size();
            wq_.pop_front();
            ++feed_dropped_;
        }
        queued_bytes_ += nal.size();
        wq_.push_back(nal);
        wq_cv_.notify_one();
    }

    /// 取走 stdout 已到的全部字节（非阻塞）
    std::string take_output() {
        std::string out;
        std::lock_guard<std::mutex> lock(out_mutex_);
        out.swap(out_buf_);
        return out;
    }

    bool alive() {
        if (!running_ || write_failed_ || write_timeout_) return false;
        if (writing_.load()) {
            const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count();
            if (now_ms - last_progress_ms_.load() > write_timeout_ms_) {
                write_timeout_ = true;
                return false;
            }
        }
        if (process_) {
            return ::WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
        }
        return false;
    }
    bool write_failed() const { return write_failed_; }
    bool write_timeout() const { return write_timeout_; }
    int write_error() const { return write_error_.load(); }
    std::uint64_t feed_dropped() const { return feed_dropped_; }
    int write_timeout_ms() const { return write_timeout_ms_; }

    std::string stderr_tail() {
        std::lock_guard<std::mutex> lock(err_mutex_);
        std::string out = err_buf_;
        err_buf_.clear();
        return out;
    }

    void stop() {
        if (!running_) return;
        running_ = false;
        stop_.store(true);
        wq_cv_.notify_all();
        if (write_thread_.joinable()) {
            // 写线程可能阻塞在 WriteFile：先取消同步 I/O 再 join，保证有界
            ::CancelSynchronousIo(static_cast<HANDLE>(write_thread_.native_handle()));
            write_thread_.join();
        }
        if (process_) {
            if (::WaitForSingleObject(process_, 1500) == WAIT_TIMEOUT) {
                ::TerminateProcess(process_, 1);
                ::WaitForSingleObject(process_, 1000);
            }
            ::CloseHandle(process_);
            process_ = nullptr;
        }
        if (out_thread_.joinable()) out_thread_.join();
        if (err_thread_.joinable()) err_thread_.join();
        if (out_r_) { ::CloseHandle(out_r_); out_r_ = nullptr; }
        if (err_r_) { ::CloseHandle(err_r_); err_r_ = nullptr; }
        {
            std::lock_guard<std::mutex> lock(wq_mutex_);
            wq_.clear();
            queued_bytes_ = 0;
        }
        {
            std::lock_guard<std::mutex> lock(out_mutex_);
            out_buf_.clear();
        }
    }

private:
    static void pump_read(HANDLE h, std::string& buf, std::mutex& m, std::size_t cap) {
        std::vector<char> chunk(64 * 1024);
        for (;;) {
            DWORD got = 0;
            if (!::ReadFile(h, chunk.data(), static_cast<DWORD>(chunk.size()), &got, nullptr) || got == 0) break;
            std::lock_guard<std::mutex> lock(m);
            if (buf.size() + got > cap) buf.clear(); // 异常堆积时丢弃旧数据，保新帧
            buf.append(chunk.data(), got);
        }
    }

    bool write_all(const std::string& data) {
        // 分小块阻塞写（16KB < 管道缓冲），每块成功即刷新进度
        constexpr std::size_t k_chunk = 16u * 1024u;
        std::size_t off = 0;
        while (off < data.size()) {
            if (stop_.load()) return false;
            const DWORD n = static_cast<DWORD>(std::min<std::size_t>(k_chunk, data.size() - off));
            DWORD written = 0;
            if (!::WriteFile(in_w_, data.data() + off, n, &written, nullptr) || written == 0) {
                write_error_ = static_cast<int>(::GetLastError());
                return false;
            }
            off += written;
            last_progress_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
        }
        return true;
    }

    void pump_write() {
        for (;;) {
            std::string data;
            {
                std::unique_lock<std::mutex> lock(wq_mutex_);
                wq_cv_.wait(lock, [this] { return stop_.load() || !wq_.empty(); });
                if (stop_.load()) break;
                data = std::move(wq_.front());
                wq_.pop_front();
                queued_bytes_ -= data.size();
            }
            writing_.store(true);
            last_progress_ms_.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
            const bool ok = write_all(data);
            writing_.store(false);
            if (!ok) break;
        }
        if (in_w_) {
            ::CloseHandle(in_w_); // 关 stdin = 给 ffmpeg EOF，触发正常收尾
            in_w_ = nullptr;
        }
    }

    HANDLE process_ = nullptr;
    HANDLE in_w_ = nullptr;
    HANDLE out_r_ = nullptr;
    HANDLE err_r_ = nullptr;
    std::thread out_thread_;
    std::thread err_thread_;
    std::thread write_thread_;
    std::mutex out_mutex_;
    std::mutex err_mutex_;
    std::string out_buf_;
    std::string err_buf_;
    std::mutex wq_mutex_;
    std::condition_variable wq_cv_;
    std::deque<std::string> wq_;
    std::size_t queued_bytes_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<bool> write_failed_{false};
    std::atomic<bool> write_timeout_{false};
    std::atomic<bool> writing_{false};
    std::atomic<long long> last_progress_ms_{0};
    std::uint64_t feed_dropped_ = 0;
    int write_timeout_ms_ = 3000;
    int start_error_ = 0;
    std::atomic<int> write_error_{0};
    bool running_ = false;
};

/// 探查 ffmpeg 是否带 rawvideo 输出 muxer（内置精简版可能只有解复用器）
inline bool ffmpeg_has_rawvideo_muxer(const std::string& exe) {
    child_pipe probe;
    probe.set_write_timeout_ms(500);
    if (!probe.start(exe, {"-hide_banner", "-muxers"})) return false;
    std::string out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool found = false;
    while (std::chrono::steady_clock::now() < deadline) {
        out += probe.take_output();
        if (out.find("rawvideo") != std::string::npos) {
            found = true;
            break;
        }
        if (!probe.alive()) {
            out += probe.take_output();
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    probe.stop();
    if (!found) out += probe.stderr_tail();
    return found || out.find("rawvideo") != std::string::npos;
}
} // namespace detail
#endif // _WIN32

/**
 * @brief 解析 ffmpeg 路径（可解码版）
 * @param explicit_path 显式路径（空 = 按统一顺序查找）
 * @return 命中信息；Windows 下跳过没有 rawvideo 复用器的候选
 */
inline tool_lookup resolve_ffmpeg(const std::string& explicit_path = "") {
    if (!explicit_path.empty()) {
        // 显式指定时不挑版本：探测失败也把错误留到解码阶段暴露
        return find_ffmpeg_any(explicit_path);
    }

    std::vector<std::pair<std::string, std::string>> candidates;
    for (const auto& item : exe_relative_candidates("FFMPEG", "ffmpeg.exe")) {
        if (is_regular_file_path(item.first)) candidates.emplace_back(path_to_utf8(item.first), item.second);
    }
    const std::string env = env_utf8("MYLIB_FFMPEG_PATH");
    if (!env.empty() && is_regular_file_path(path_from_utf8(env))) {
        candidates.emplace_back(env, "环境变量 MYLIB_FFMPEG_PATH");
    }
    for (const auto& dir : path_entries()) {
        for (const char* name : {"ffmpeg.exe", "ffmpeg"}) {
            const fs::path candidate = dir / name;
            if (is_regular_file_path(candidate)) {
                candidates.emplace_back(path_to_utf8(candidate), "PATH");
                break;
            }
        }
    }

    tool_lookup result;
    if (candidates.empty()) {
        result.error =
            "未在「程序目录 bin/FFMPEG」/「res/bin/FFMPEG」/ 环境变量 MYLIB_FFMPEG_PATH / PATH "
            "中找到 ffmpeg";
        return result;
    }
#if defined(_WIN32)
    for (const auto& candidate : candidates) {
        if (detail::ffmpeg_has_rawvideo_muxer(candidate.first)) {
            result.path = candidate.first;
            result.origin = candidate.second;
            return result;
        }
    }
#endif
    result.path = candidates.front().first;
    result.origin = candidates.front().second;
    return result;
}

// -----------------------------------------------------------------------------
// 7. H.26x 解码管线：ffmpeg 子进程 stdin 喂 NAL，stdout 收 rawvideo bgr24
// -----------------------------------------------------------------------------
class h26x_pipeline {
public:
    explicit h26x_pipeline(std::string log_tag = "phone") : log_tag_(std::move(log_tag)) {}
    ~h26x_pipeline() { stop(); }
    h26x_pipeline(const h26x_pipeline&) = delete;
    h26x_pipeline& operator=(const h26x_pipeline&) = delete;

    bool start(const std::string& ffmpeg_path, comm::adb::codec c, int width, int height) {
        frame_bytes_ = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u;
        const std::string demuxer = (c == comm::adb::codec::h265) ? "hevc" : "h264";
        std::vector<std::string> args{
            "-hide_banner", "-loglevel", "error",
            "-f", demuxer, "-i", "pipe:0",
            "-an", "-f", "rawvideo", "-pix_fmt", "bgr24", "-"};
        if (demuxer == "h264") {
            // 裸 h264 流不需要测码率：把探测压到最小，避免 5s analyzeduration 白等
            args.insert(args.begin() + 3, {"-analyzeduration", "0", "-probesize", "32"});
        }
#if defined(_WIN32)
        write_timeout_ms_ = 3000;
        pipe_.set_write_timeout_ms(write_timeout_ms_);
        if (!pipe_.start(ffmpeg_path, args)) {
            std::cout << "[" << log_tag_ << "] ffmpeg 启动失败: " << ffmpeg_path
                      << "（CreateProcessW GetLastError=" << pipe_.start_error() << "）\n";
            return false;
        }
#else
        pipe_ = comm::ProcessPipe(ffmpeg_path, args);
        pipe_.set_max_buffer_size(64u * 1024u * 1024u);
        if (!pipe_.start().ok()) {
            std::cout << "[" << log_tag_ << "] ffmpeg 启动失败: " << ffmpeg_path << "\n";
            return false;
        }
#endif
        started_ = true;
        return true;
    }

    bool started() const { return started_; }
    bool alive() {
#if defined(_WIN32)
        return started_ && pipe_.alive();
#else
        return started_ && pipe_.is_running() && write_failures_ < 8;
#endif
    }
    std::size_t frame_bytes() const { return frame_bytes_; }
    bool write_timeout() const {
#if defined(_WIN32)
        return pipe_.write_timeout();
#else
        return false;
#endif
    }
    int write_timeout_ms() const {
#if defined(_WIN32)
        return pipe_.write_timeout_ms();
#else
        return 0;
#endif
    }
    int write_error() const {
#if defined(_WIN32)
        return pipe_.write_error();
#else
        return 0;
#endif
    }

    /// 写入一个 NAL（payload 含起始码）
    void feed(const std::string& nal) {
        if (!alive()) return;
#if defined(_WIN32)
        pipe_.feed(nal);
#else
        if (pipe_.write(nal) < 0) {
            ++write_failures_;
        }
#endif
    }

    /// 非阻塞收帧：每得到一整帧回调一次（指针仅在回调内有效）
    int drain(const std::function<void(const std::uint8_t*)>& on_frame) {
        if (!started_) return 0;
#if defined(_WIN32)
        raw_ += pipe_.take_output();
#else
        for (;;) {
            std::string chunk = pipe_.read_output(0);
            if (chunk.empty()) break;
            raw_ += chunk;
        }
#endif
        int frames = 0;
        while (raw_.size() - raw_pos_ >= frame_bytes_) {
            on_frame(reinterpret_cast<const std::uint8_t*>(raw_.data()) + raw_pos_);
            raw_pos_ += frame_bytes_;
            ++frames;
        }
        if (raw_pos_ >= (8u << 20)) {
            raw_.erase(0, raw_pos_);
            raw_pos_ = 0;
        }
        if (raw_.size() - raw_pos_ > frame_bytes_ * 8) {
            raw_.clear();
            raw_pos_ = 0;
        }
        return frames;
    }

    void stop() {
        if (!started_) return;
        started_ = false;
        pipe_.stop();
        raw_.clear();
        raw_pos_ = 0;
    }

    std::string stderr_tail() {
#if defined(_WIN32)
        return pipe_.stderr_tail();
#else
        return pipe_.read_error(0);
#endif
    }

private:
#if defined(_WIN32)
    detail::child_pipe pipe_;
#else
    comm::ProcessPipe pipe_;
#endif
    std::string log_tag_;
    std::size_t frame_bytes_ = 0;
    std::string raw_;
    std::size_t raw_pos_ = 0;
    int write_failures_ = 0;
    int write_timeout_ms_ = 0;
    bool started_ = false;
};

} // namespace phone

