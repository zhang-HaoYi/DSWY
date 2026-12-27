/**
 * @file screenshot_scheme.h
 * @brief 系统截图方案枚举与抓取范围定义
 *
 * 定义 CV::capture::screenshot 分支共用的 capture_scheme 六值枚举与
 * capture_scope 抓取范围。枚举六值固定为 gdi / gdi_plus / bitblt /
 * dx12 / opengl / vulkan，三种系统方案各有独立实现路径；
 * dx12 / opengl / vulkan 在 CV 截图库独立构建时软失败返回 unsupported。
 * 抓取范围与 scheme 正交：全屏或指定窗口句柄，窗口抓取直接取窗口图像。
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
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


namespace CV::capture::screenshot {

// 截图方案：六值齐全，蛇形小写；系统三值独立实现。
enum class capture_scheme {
    gdi,        // GDI 屏幕 DC + BitBlt
    gdi_plus,   // GDI+ Bitmap::FromHBITMAP / 逐像素抓
    bitblt,     // 内存 DC + BitBlt（不经过 GDI+）
    dx12,       // DX12 present 帧抓取（独立构建下 unsupported）
    opengl,     // OpenGL present 帧抓取（独立构建下 unsupported）
    vulkan,     // Vulkan present 帧抓取（独立构建下 unsupported）
};

// 窗口句柄的跨平台不透明类型：Windows 下即 HWND（void* 兼容），
// 非 Windows 下为 void*，接口始终存在、调用返回 unsupported。
using window_handle = void*;

// 抓取范围：与 scheme 正交，指定窗口或全屏。
struct capture_scope {
    enum class kind {
        full_screen,    // 全屏抓取
        window,         // 指定窗口抓取（直接取窗口图像，不先抓全屏再裁剪）
    };

    kind scope_kind = kind::full_screen;
    window_handle handle = nullptr;     // scope_kind==window 时为目标窗口句柄

    // 便捷构造：全屏
    static capture_scope full() noexcept {
        capture_scope scope;
        scope.scope_kind = kind::full_screen;
        scope.handle = nullptr;
        return scope;
    }

    // 便捷构造：指定窗口
    static capture_scope for_window(window_handle handle) noexcept {
        capture_scope scope;
        scope.scope_kind = kind::window;
        scope.handle = handle;
        return scope;
    }
};

// 将 scheme 转为稳定字符串名（蛇形小写），用于日志与注册表键映射。
DSWY_API const char* to_string(capture_scheme scheme) noexcept;

// 由字符串名解析 scheme；未知字符串返回 false。
DSWY_API bool parse_scheme(const char* name, capture_scheme& out_scheme) noexcept;

// scheme 对应的注册表键（加 screenshot. 前缀防冲突）。
DSWY_API const char* registry_key(capture_scheme scheme) noexcept;

}  // namespace CV::capture::screenshot
