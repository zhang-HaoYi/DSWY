#pragma once

#include "ui_types.h"
#include <string>
#include <functional>
#include <variant>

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

    // 事件数据 variant（S12: 替代联合体式结构，每个事件只携带相关数据）
    using ui_event_data = std::variant<
        std::monostate,
        ui_mouse_data,
        ui_key_data,
        ui_text_input_data,
        ui_window_data
    >;

    // UI 事件结构（S12: 使用 variant 替代联合体式存储）
    struct ui_event {
        ui_event_type type = ui_event_type::none;
        ui_event_data data;

        // 自定义数据
        void* user_data = nullptr;

        /** @brief Phase 2: 事件来源窗口的原生 ID（SDL_GetWindowID），0 表示未知 */
        uint32_t source_window_id = 0;

        ui_event() = default;
        explicit ui_event(ui_event_type t) : type(t) {}

        // ===== 类型安全访问器（S12: 替代直接字段访问）=====
        const ui_mouse_data* mouse() const { return std::get_if<ui_mouse_data>(&data); }
        ui_mouse_data* mouse() { return std::get_if<ui_mouse_data>(&data); }

        const ui_key_data* key() const { return std::get_if<ui_key_data>(&data); }
        ui_key_data* key() { return std::get_if<ui_key_data>(&data); }

        const ui_text_input_data* text() const { return std::get_if<ui_text_input_data>(&data); }
        ui_text_input_data* text() { return std::get_if<ui_text_input_data>(&data); }

        const ui_window_data* window() const { return std::get_if<ui_window_data>(&data); }
        ui_window_data* window() { return std::get_if<ui_window_data>(&data); }

        // ===== 工厂方法（S12: 简化，使用 variant）=====

        // 鼠标按下事件
        static ui_event mouse_down(int x, int y, int button, uint32_t win_id = 0) {
            ui_event e(ui_event_type::mouse_button_down);
            e.data = ui_mouse_data{x, y, button, 0, 0, true};
            e.source_window_id = win_id;
            return e;
        }

        // 鼠标释放事件
        static ui_event mouse_up(int x, int y, int button, uint32_t win_id = 0) {
            ui_event e(ui_event_type::mouse_button_up);
            e.data = ui_mouse_data{x, y, button, 0, 0, false};
            e.source_window_id = win_id;
            return e;
        }

        // 鼠标移动事件
        static ui_event mouse_move(int x, int y, uint32_t win_id = 0) {
            ui_event e(ui_event_type::mouse_motion);
            e.data = ui_mouse_data{x, y, 0, 0, 0, false};
            e.source_window_id = win_id;
            return e;
        }

        // 鼠标滚轮事件
        static ui_event mouse_wheel(int x, int y, int wheel_x, int wheel_y, uint32_t win_id = 0) {
            ui_event e(ui_event_type::mouse_wheel);
            e.data = ui_mouse_data{x, y, 0, wheel_x, wheel_y, false};
            e.source_window_id = win_id;
            return e;
        }

        // 键盘按下事件（简化版，使用 ui_key_code）
        static ui_event key_down(ui_key_code key, bool repeat = false, uint32_t win_id = 0) {
            ui_event e(ui_event_type::key_down);
            e.data = ui_key_data{static_cast<int>(key), 0, 0, repeat};
            e.source_window_id = win_id;
            return e;
        }

        // 键盘释放事件（简化版，使用 ui_key_code）
        static ui_event key_up(ui_key_code key, uint32_t win_id = 0) {
            ui_event e(ui_event_type::key_up);
            e.data = ui_key_data{static_cast<int>(key), 0, 0, false};
            e.source_window_id = win_id;
            return e;
        }

        // 文本输入事件
        static ui_event text_input(const std::string& text, uint32_t win_id = 0) {
            ui_event e(ui_event_type::text_input);
            e.data = ui_text_input_data{text};
            e.source_window_id = win_id;
            return e;
        }

        // 窗口大小改变事件
        static ui_event window_resize(int width, int height, uint32_t win_id = 0) {
            ui_event e(ui_event_type::window_resize);
            e.data = ui_window_data{width, height};
            e.source_window_id = win_id;
            return e;
        }

        // 焦点获得事件
        static ui_event focus_gain(uint32_t win_id = 0) {
            auto e = ui_event(ui_event_type::focus_gain);
            e.source_window_id = win_id;
            return e;
        }

        // 焦点失去事件
        static ui_event focus_loss(uint32_t win_id = 0) {
            auto e = ui_event(ui_event_type::focus_loss);
            e.source_window_id = win_id;
            return e;
        }

        // 窗口关闭事件
        static ui_event window_close(uint32_t win_id = 0) {
            auto e = ui_event(ui_event_type::window_close);
            e.source_window_id = win_id;
            return e;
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