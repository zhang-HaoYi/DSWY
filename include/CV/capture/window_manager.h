/**
 * @file window_manager.h
 * @brief 窗口信息枚举与管理
 *
 * 基于 Win32 API 枚举可见窗口、按标题/类名/PID 查找窗口。
 * 迁移自 CV_frame/window_manager.h，归入 CV::capture 命名空间。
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
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include <string>
#include <vector>
#include <algorithm>
#include <windows.h>
#include "../../message/print.hpp"

namespace CV::capture {

// 窗口信息结构体
struct WindowInfo {
    HWND hwnd = nullptr;       // 窗口句柄
    std::string title;         // 窗口标题
    std::string class_name;    // 窗口类名
    DWORD pid = 0;             // 进程ID
    RECT rect{};               // 窗口位置和大小
    bool is_visible = false;   // 是否可见
};

// 窗口管理器
class WindowManager {
public:
    // 枚举所有可见窗口
    static std::vector<WindowInfo> enum_visible_windows() {
        std::vector<WindowInfo> windows;

        EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
            if (!IsWindowVisible(hwnd)) {
                return TRUE; // 跳过不可见窗口
            }

            // 跳过最小化窗口
            if (IsIconic(hwnd)) {
                return TRUE;
            }

            char title_buf[256];
            char class_buf[256];

            GetWindowTextA(hwnd, title_buf, sizeof(title_buf));
            GetClassNameA(hwnd, class_buf, sizeof(class_buf));

            // 跳过没有标题的窗口
            if (strlen(title_buf) == 0) {
                return TRUE;
            }

            WindowInfo info;
            info.hwnd = hwnd;
            info.title = title_buf;
            info.class_name = class_buf;
            info.pid = GetWindowThreadProcessId(hwnd, nullptr);
            GetWindowRect(hwnd, &info.rect);
            info.is_visible = true;

            auto* windows = reinterpret_cast<std::vector<WindowInfo>*>(lParam);
            windows->push_back(info);

            return TRUE;
        }, reinterpret_cast<LPARAM>(&windows));

        return windows;
    }

    // 根据窗口标题查找窗口
    static HWND find_window_by_title(const std::string& title) {
        HWND hwnd = FindWindowA(nullptr, title.c_str());
        if (hwnd && IsWindow(hwnd)) {
            return hwnd;
        }
        return nullptr;
    }

    // 根据窗口类名查找窗口
    static HWND find_window_by_class(const std::string& class_name) {
        HWND hwnd = FindWindowA(class_name.c_str(), nullptr);
        if (hwnd && IsWindow(hwnd)) {
            return hwnd;
        }
        return nullptr;
    }

    // 根据进程ID查找窗口
    static std::vector<WindowInfo> find_windows_by_pid(DWORD pid) {
        std::vector<WindowInfo> windows;
        auto all_windows = enum_visible_windows();

        for (const auto& window : all_windows) {
            if (window.pid == pid) {
                windows.push_back(window);
            }
        }

        return windows;
    }

    // 获取窗口的屏幕区域
    static RECT get_window_rect(HWND hwnd) {
        RECT rect;
        GetWindowRect(hwnd, &rect);
        return rect;
    }

    // 获取窗口的客户区域（屏幕坐标）
    static RECT get_client_rect(HWND hwnd) {
        RECT rect;
        GetClientRect(hwnd, &rect);

        // 转换客户区坐标到屏幕坐标
        POINT point = { 0, 0 };
        ClientToScreen(hwnd, &point);
        rect.left += point.x;
        rect.top += point.y;
        rect.right += point.x;
        rect.bottom += point.y;

        return rect;
    }

    // 设置窗口为前台窗口
    static bool bring_to_front(HWND hwnd) {
        if (!IsWindow(hwnd)) {
            return false;
        }

        // 确保窗口可见
        ShowWindow(hwnd, SW_RESTORE);

        // 设置为前台窗口
        return SetForegroundWindow(hwnd) != 0;
    }

    // 打印窗口信息
    static void print_window_info(const WindowInfo& info) {
        print(MES::_log, "  窗口: " + info.title);
        print(MES::_log, "    类名: " + info.class_name);
        print(MES::_log, "    位置: (" + std::to_string(info.rect.left) + ", " +
            std::to_string(info.rect.top) + ")");
        print(MES::_log, "    大小: " + std::to_string(info.rect.right - info.rect.left) +
            "x" + std::to_string(info.rect.bottom - info.rect.top));
        print(MES::_log, "    PID: " + std::to_string(info.pid));
    }

    // 打印所有窗口列表
    static void print_all_windows() {
        auto windows = enum_visible_windows();

        print(MES::_inf, "========== 可见窗口列表 ==========");
        print(MES::_log, "共找到 " + std::to_string(windows.size()) + " 个可见窗口");
        print(MES::_log, "");

        for (size_t i = 0; i < windows.size(); i++) {
            print(MES::_inf, "[" + std::to_string(i) + "] " + windows[i].title);
            print(MES::_log, "    类名: " + windows[i].class_name);
            print(MES::_log, "    大小: " + std::to_string(windows[i].rect.right - windows[i].rect.left) +
                "x" + std::to_string(windows[i].rect.bottom - windows[i].rect.top));
            print(MES::_log, "");
        }
    }

    // 从窗口标题搜索窗口（不区分大小写）
    static std::vector<WindowInfo> search_windows(const std::string& keyword) {
        std::vector<WindowInfo> results;
        auto windows = enum_visible_windows();

        // 转换为小写进行不区分大小写的搜索
        std::string keyword_lower = keyword;
        std::transform(keyword_lower.begin(), keyword_lower.end(), keyword_lower.begin(), ::tolower);

        for (const auto& window : windows) {
            std::string title_lower = window.title;
            std::transform(title_lower.begin(), title_lower.end(), title_lower.begin(), ::tolower);

            if (title_lower.find(keyword_lower) != std::string::npos) {
                results.push_back(window);
            }
        }

        return results;
    }
};

} // namespace CV::capture
