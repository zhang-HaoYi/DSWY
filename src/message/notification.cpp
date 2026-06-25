/**
 * @file notification.cpp
 * @brief 桌面通知跨平台实现
 *
 * 平台后端：
 * - Windows: Shell_NotifyIconW (Win32 系统托盘气泡通知)
 * - Linux:   notify-send 子进程 (libnotify CLI)
 * - macOS:   osascript 子进程 (AppleScript)
 *
 * 所有平台均采用"触发即忘"（fire-and-forget）模式,
 * Windows 在后台线程上运行，其他平台通过子进程调用。
 */

#include "message/notification.hpp"

#include <string>
#include <thread>
#include <chrono>

// ============================================================
//  Windows 实现：Shell_NotifyIconW
// ============================================================
#if defined(MYLIB_PLATFORM_WINDOWS)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>   // Shell_NotifyIconW, NOTIFYICONDATAW

// 兼容旧 SDK：NIF_SHOWTIP 在 Win10 RS5+ 引入
#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000040
#endif

namespace {

    constexpr wchar_t kNotifyClass[] = L"MyLib_Notification_Window";

    // 窗口类注册（单次）
    std::once_flag s_register_class;

    void register_notify_window_class() {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance   = GetModuleHandleW(nullptr);
        wc.lpszClassName = kNotifyClass;
        RegisterClassW(&wc);
    }

    // UTF-8 → UTF-16 转换
    std::wstring utf8_to_wide(std::string_view src) {
        if (src.empty()) return {};
        int len = MultiByteToWideChar(CP_UTF8, 0,
                                      src.data(), static_cast<int>(src.size()),
                                      nullptr, 0);
        if (len <= 0) return {};
        std::wstring dst(static_cast<size_t>(len), L'\0');
        MultiByteToWideChar(CP_UTF8, 0,
                            src.data(), static_cast<int>(src.size()),
                            dst.data(), len);
        return dst;
    }

    // 在后台线程上显示 Windows 通知
    bool show_notification_windows(const MES::notification_config& config) {
        std::call_once(s_register_class, register_notify_window_class);

        // 创建消息专用窗口（不显示在桌面上）
        HWND hwnd = CreateWindowExW(
            0, kNotifyClass, L"", WS_POPUP,
            0, 0, 0, 0,
            HWND_MESSAGE, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        if (!hwnd) return false;

        // 转换字符串
        std::wstring title_w = utf8_to_wide(config.title);
        std::wstring body_w  = utf8_to_wide(config.body);
        std::wstring app_w   = utf8_to_wide(config.app_name);

        // 填充通知数据
        NOTIFYICONDATAW nid = {};
        nid.cbSize           = sizeof(NOTIFYICONDATAW);
        nid.hWnd             = hwnd;
        nid.uID              = 1;
        nid.uFlags           = NIF_INFO | NIF_ICON | NIF_MESSAGE;
        nid.uCallbackMessage = WM_APP + 1;
        nid.hIcon            = LoadIconW(nullptr, reinterpret_cast<LPCWSTR>(IDI_APPLICATION));
        nid.dwInfoFlags      = NIIF_INFO | NIIF_LARGE_ICON;
        nid.uTimeout         = config.timeout_ms;

        // 应用名称放在 szTip 中（悬停时显示）
        wcscpy_s(nid.szTip, _countof(nid.szTip), app_w.c_str());
        // 通知标题和正文
        wcscpy_s(nid.szInfoTitle, _countof(nid.szInfoTitle), title_w.c_str());
        wcscpy_s(nid.szInfo, _countof(nid.szInfo), body_w.c_str());

        // 添加到系统托盘
        if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
            DestroyWindow(hwnd);
            return false;
        }

        // 短消息循环确保通知稳定显示
        DWORD start  = GetTickCount();
        DWORD linger = (config.timeout_ms > 0 ? config.timeout_ms : 5000) + 2000;
        MSG msg;
        while (GetTickCount() - start < linger) {
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) break;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            } else {
                // 无消息时短暂休眠，降低 CPU 占用
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }

        // 清理
        Shell_NotifyIconW(NIM_DELETE, &nid);
        DestroyWindow(hwnd);
        return true;
    }

}  // anonymous namespace

// ============================================================
//  Linux 实现：notify-send
// ============================================================
#elif defined(MYLIB_PLATFORM_LINUX)

#include <cstdlib>

namespace {

    // POSIX shell 转义：单引号包裹，内部单引号结束并转义
    std::string shell_escape(std::string_view s) {
        std::string result = "'";
        for (char c : s) {
            if (c == '\'') {
                result += "'\\''";  // 单引号用结束-转义-恢复模式
            } else {
                result += c;
            }
        }
        result += '\'';
        return result;
    }

    // urgency 枚举转字符串
    const char* urgency_to_str(MES::notification_config::urgency u) noexcept {
        using U = MES::notification_config::urgency;
        switch (u) {
            case U::low:      return "low";
            case U::normal:   return "normal";
            case U::critical: return "critical";
        }
        return "normal";
    }

    bool show_notification_linux(const MES::notification_config& config) {
        std::string cmd = "notify-send";

        // 紧急程度
        cmd += " -u ";
        cmd += urgency_to_str(config.level);

        // 超时（毫秒）
        cmd += " -t ";
        cmd += std::to_string(config.timeout_ms > 0 ? config.timeout_ms : 5000);

        // 应用名称
        cmd += " -a ";
        cmd += shell_escape(config.app_name);

        // 可选图标
        if (!config.icon_path.empty()) {
            cmd += " -i ";
            cmd += shell_escape(config.icon_path);
        }

        // 标题和正文
        cmd += ' ';
        cmd += shell_escape(config.title);
        cmd += ' ';
        cmd += shell_escape(config.body);

        int ret = std::system(cmd.c_str());
        return ret == 0;
    }

}  // anonymous namespace

// ============================================================
//  macOS 实现：osascript
// ============================================================
#elif defined(MYLIB_PLATFORM_MACOS)

#include <cstdlib>

namespace {

    // AppleScript 字符串转义：转义双引号和反斜杠
    std::string applescript_escape(std::string_view s) {
        std::string result;
        result.reserve(s.size() + 4);
        for (char c : s) {
            if (c == '"' || c == '\\') {
                result += '\\';
            }
            result += c;
        }
        return result;
    }

    bool show_notification_macos(const MES::notification_config& config) {
        // osascript -e 'display notification "body" with title "title"'
        std::string cmd = "osascript -e ";
        // 用单引号包裹 -e 参数，避免 shell 展开
        cmd += "'display notification \"";
        cmd += applescript_escape(config.body);
        cmd += "\" with title \"";
        cmd += applescript_escape(config.title);
        cmd += "\"'";

        int ret = std::system(cmd.c_str());
        return ret == 0;
    }

}  // anonymous namespace

// ============================================================
//  不支持平台
// ============================================================
#else

namespace {

    bool show_notification_unsupported(const MES::notification_config&) {
        return false;  // 当前平台不支持桌面通知
    }

}  // anonymous namespace

#endif

// ============================================================
//  notification_manager 实现
// ============================================================

namespace MES {

    // ---- 生命周期 ----

    notification_manager& notification_manager::instance() {
        static notification_manager inst;
        return inst;
    }

    notification_manager::~notification_manager() = default;

    // ---- 静默模式 ----

    void notification_manager::set_silent(bool silent) noexcept {
        silent_ = silent;
    }

    bool notification_manager::is_silent() const noexcept {
        return silent_;
    }

    // ---- 平台查询 ----

    bool notification_manager::is_available() noexcept {
#if defined(MYLIB_PLATFORM_WINDOWS)
        return true;  // Shell_NotifyIconW 在所有 Windows 版本上可用
#elif defined(MYLIB_PLATFORM_LINUX)
        // 简单探查 notify-send 是否在 PATH 中
        int ret = std::system("which notify-send > /dev/null 2>&1");
        return ret == 0;
#elif defined(MYLIB_PLATFORM_MACOS)
        return true;  // osascript 在所有 macOS 系统上可用
#else
        return false;
#endif
    }

    std::string_view notification_manager::backend_name() noexcept {
#if defined(MYLIB_PLATFORM_WINDOWS)
        return "Shell_NotifyIconW";
#elif defined(MYLIB_PLATFORM_LINUX)
        return "notify-send";
#elif defined(MYLIB_PLATFORM_MACOS)
        return "osascript";
#else
        return "unsupported";
#endif
    }

    // ---- 发送通知 ----

    bool notification_manager::notify(const notification_config& config) {
        if (silent_) return false;

#if defined(MYLIB_PLATFORM_WINDOWS)
        // Windows 需在后台线程运行消息循环
        std::thread t(show_notification_windows, config);
        t.detach();
        return true;
#elif defined(MYLIB_PLATFORM_LINUX)
        return show_notification_linux(config);
#elif defined(MYLIB_PLATFORM_MACOS)
        return show_notification_macos(config);
#else
        return show_notification_unsupported(config);
#endif
    }

    bool notification_manager::notify(
        std::string_view title,
        std::string_view body,
        notification_config::urgency urgency
    ) {
        notification_config config;
        config.title  = std::string(title);
        config.body   = std::string(body);
        config.level  = urgency;
        return notify(config);
    }

}  // namespace MES
