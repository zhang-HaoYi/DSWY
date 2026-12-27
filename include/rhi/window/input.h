#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "event.h"
#include "event_manager.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace win {

    // 键盘工具类
    class keyboard {
    public:
        // 检查按键是否按下
        static bool is_pressed(int key) {
            return g_event_manager.is_key_pressed(key);
        }

        // 检查按键是否刚刚按下
        static bool is_just_pressed(int key) {
            return g_event_manager.is_key_just_pressed(key);
        }

        // 检查按键是否刚刚释放
        static bool is_just_released(int key) {
            return g_event_manager.is_key_just_released(key);
        }

        // 检查Shift键是否按下
        static bool is_shift_pressed() {
            return is_pressed(304) || is_pressed(303); // SDL_SCANCODE_LSHIFT || SDL_SCANCODE_RSHIFT
        }

        // 检查Ctrl键是否按下
        static bool is_ctrl_pressed() {
            return is_pressed(306) || is_pressed(305); // SDL_SCANCODE_LCTRL || SDL_SCANCODE_RCTRL
        }

        // 检查Alt键是否按下
        static bool is_alt_pressed() {
            return is_pressed(308) || is_pressed(307); // SDL_SCANCODE_LALT || SDL_SCANCODE_RALT
        }
    };

    // 鼠标工具类
    class mouse {
    public:
        // 获取鼠标位置
        static void get_position(int& x, int& y) {
            g_event_manager.get_mouse_position(x, y);
        }

        // 检查鼠标按钮是否按下
        static bool is_button_pressed(mouse_button button) {
            return g_event_manager.is_mouse_button_pressed(button);
        }

        // 检查鼠标是否在窗口内
        static bool is_in_window() {
            return g_event_manager.is_mouse_in_window();
        }

        // 检查左键是否按下
        static bool is_left_pressed() {
            return is_button_pressed(mouse_button::left);
        }

        // 检查中键是否按下
        static bool is_middle_pressed() {
            return is_button_pressed(mouse_button::middle);
        }

        // 检查右键是否按下
        static bool is_right_pressed() {
            return is_button_pressed(mouse_button::right);
        }

        // 检查X1键是否按下
        static bool is_x1_pressed() {
            return is_button_pressed(mouse_button::x1);
        }

        // 检查X2键是否按下
        static bool is_x2_pressed() {
            return is_button_pressed(mouse_button::x2);
        }
    };

} // namespace win