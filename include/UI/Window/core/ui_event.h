#pragma once

#include "ui_types.h"
#include <string>
#include <functional>

namespace ui {

    // UI 事件类型枚举
    enum class ui_event_type {
        none,

        // 鼠标事件
        mouse_button_down,
        mouse_button_up,
        mouse_motion,
        mouse_wheel,
        mouse_enter,
        mouse_leave,

        // 键盘事件
        key_down,
        key_up,
        text_input,

        // 焦点事件
        focus_gain,
        focus_loss,

        // 窗口事件
        window_resize,
        window_close,

        // 自定义事件
        custom
    };

    // 鼠标按钮枚举
    enum class ui_mouse_button {
        left = 1,
        middle = 2,
        right = 3,
        x1 = 4,
        x2 = 5
    };

    // 修饰键标志
    enum class ui_key_mod : int {
        none = 0,
        shift = 1 << 0,
        ctrl = 1 << 1,
        alt = 1 << 2,
        super = 1 << 3,
        caps_lock = 1 << 4,
        num_lock = 1 << 5
    };

    // 键盘按键码
    enum class ui_key_code {
        unknown = 0,
        enter, escape, backspace, tab, space,
        up, down, left, right,
        insert, delete_key, home, end, page_up, page_down,
        a, b, c, d, e, f, g, h, i, j, k, l, m,
        n, o, p, q, r, s, t, u, v, w, x, y, z,
        num0, num1, num2, num3, num4,
        num5, num6, num7, num8, num9,
        f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12,
        left_shift, right_shift, left_control, right_control,
        left_alt, right_alt
    };

    // 鼠标数据
    struct ui_mouse_data {
        int x = 0;
        int y = 0;
        int button = 0;         // 1=左键, 2=中键, 3=右键
        int wheel_x = 0;        // 鼠标滚轮水平方向
        int wheel_y = 0;        // 鼠标滚轮垂直方向
        bool pressed = false;   // 按下状态
    };

    // 键盘数据
    struct ui_key_data {
        int key_code = 0;       // 虚拟键码
        int scan_code = 0;      // 扫描码
        int modifiers = 0;      // 修饰键（shift, ctrl, alt 等）
        bool repeat = false;    // 是否为重复按键
    };

    // 文本输入数据
    struct ui_text_input_data {
        std::string text;       // 输入的文本
    };

    // 窗口数据
    struct ui_window_data {
        int width = 0;
        int height = 0;
    };

    // UI 事件结构
    struct ui_event {
        ui_event_type type = ui_event_type::none;

        // 鼠标数据
        ui_mouse_data mouse;

        // 键盘数据
        ui_key_data key;

        // 文本输入
        ui_text_input_data text_input;

        // 窗口数据
        ui_window_data window;

        // 自定义数据
        void* user_data = nullptr;

        ui_event() = default;

        explicit ui_event(ui_event_type t) : type(t) {}

        // 工厂方法：创建鼠标按下事件
        static ui_event create_mouse_down(int x, int y, int button) {
            ui_event e(ui_event_type::mouse_button_down);
            e.mouse.x = x;
            e.mouse.y = y;
            e.mouse.button = button;
            e.mouse.pressed = true;
            return e;
        }

        // 工厂方法：创建鼠标释放事件
        static ui_event create_mouse_up(int x, int y, int button) {
            ui_event e(ui_event_type::mouse_button_up);
            e.mouse.x = x;
            e.mouse.y = y;
            e.mouse.button = button;
            e.mouse.pressed = false;
            return e;
        }

        // 工厂方法：创建鼠标移动事件
        static ui_event create_mouse_move(int x, int y) {
            ui_event e(ui_event_type::mouse_motion);
            e.mouse.x = x;
            e.mouse.y = y;
            return e;
        }

        // 工厂方法：创建鼠标滚轮事件
        static ui_event create_mouse_wheel(int x, int y, int wheel_x, int wheel_y) {
            ui_event e(ui_event_type::mouse_wheel);
            e.mouse.x = x;
            e.mouse.y = y;
            e.mouse.wheel_x = wheel_x;
            e.mouse.wheel_y = wheel_y;
            return e;
        }

        // 工厂方法：创建键盘按下事件（完整参数）
        static ui_event create_key_down(int key_code, int scan_code, int modifiers, bool repeat) {
            ui_event e(ui_event_type::key_down);
            e.key.key_code = key_code;
            e.key.scan_code = scan_code;
            e.key.modifiers = modifiers;
            e.key.repeat = repeat;
            return e;
        }

        // 工厂方法：创建键盘按下事件（简化参数）
        static ui_event create_key_down(ui_key_code key, bool repeat = false) {
            ui_event e(ui_event_type::key_down);
            e.key.key_code = static_cast<int>(key);
            e.key.repeat = repeat;
            return e;
        }

        // 工厂方法：创建键盘释放事件（完整参数）
        static ui_event create_key_up(int key_code, int scan_code, int modifiers) {
            ui_event e(ui_event_type::key_up);
            e.key.key_code = key_code;
            e.key.scan_code = scan_code;
            e.key.modifiers = modifiers;
            return e;
        }

        // 工厂方法：创建键盘释放事件（简化参数）
        static ui_event create_key_up(ui_key_code key) {
            ui_event e(ui_event_type::key_up);
            e.key.key_code = static_cast<int>(key);
            return e;
        }

        // 工厂方法：创建文本输入事件
        static ui_event create_text_input(const std::string& text) {
            ui_event e(ui_event_type::text_input);
            e.text_input.text = text;
            return e;
        }

        // 工厂方法：创建窗口大小改变事件
        static ui_event create_window_resize(int width, int height) {
            ui_event e(ui_event_type::window_resize);
            e.window.width = width;
            e.window.height = height;
            return e;
        }

        // 工厂方法：创建焦点获得事件
        static ui_event create_focus_gain() {
            return ui_event(ui_event_type::focus_gain);
        }

        // 工厂方法：创建焦点失去事件
        static ui_event create_focus_loss() {
            return ui_event(ui_event_type::focus_loss);
        }

        // 工厂方法：创建窗口关闭事件
        static ui_event create_window_close() {
            return ui_event(ui_event_type::window_close);
        }
    };

    // 事件处理器类型
    using ui_event_handler = std::function<bool(const ui_event&)>;

    // 事件分发器
    class ui_event_dispatcher {
    public:
        // 分发事件到控件列表
        template<typename ControlContainer>
        static bool dispatch_to_controls(ControlContainer& controls, const ui_event& e) {
            for (auto it = controls.rbegin(); it != controls.rend(); ++it) {
                if ((*it)->handle_event(const_cast<ui_event&>(e))) {
                    return true;
                }
            }
            return false;
        }
    };

}
