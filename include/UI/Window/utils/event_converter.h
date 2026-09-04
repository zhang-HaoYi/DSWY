#pragma once

// RHI 事件到 UI 事件的转换器
// 用于将 RHI 层的事件转换为 UI 层事件

#include "../core/ui_event.h"
#include "../../../rhi/window/event.h"

namespace ui {

    // RHI 事件转换器
    class rhi_event_converter {
    public:
        // 从 RHI 鼠标按下事件转换
        static ui_event convert_mouse_down(const win::mouse_button_down_event& e) {
            return ui_event::create_mouse_down(e.get_x(), e.get_y(), static_cast<int>(e.get_button()));
        }

        // 从 RHI 鼠标释放事件转换
        static ui_event convert_mouse_up(const win::mouse_button_up_event& e) {
            return ui_event::create_mouse_up(e.get_x(), e.get_y(), static_cast<int>(e.get_button()));
        }

        // 从 RHI 鼠标移动事件转换
        static ui_event convert_mouse_move(const win::mouse_motion_event& e) {
            return ui_event::create_mouse_move(e.get_x(), e.get_y());
        }

        // 从 RHI 鼠标滚轮事件转换
        static ui_event convert_mouse_wheel(const win::mouse_wheel_event& e) {
            return ui_event::create_mouse_wheel(e.get_x(), e.get_y(), e.get_wheel_x(), e.get_wheel_y());
        }

        // 从 RHI 键盘按下事件转换
        static ui_event convert_key_down(const win::key_down_event& e) {
            return ui_event::create_key_down(e.get_keycode(), e.get_scancode(), e.get_mod(), e.is_repeat());
        }

        // 从 RHI 键盘释放事件转换
        static ui_event convert_key_up(const win::key_up_event& e) {
            return ui_event::create_key_up(e.get_keycode(), e.get_scancode(), e.get_mod());
        }

        // 从 RHI 文本输入事件转换
        static ui_event convert_text_input(const win::text_input_event& e) {
            return ui_event::create_text_input(e.get_text());
        }

        // 从 RHI 窗口大小改变事件转换
        static ui_event convert_window_resize(const win::window_resize_event& e) {
            return ui_event::create_window_resize(e.get_width(), e.get_height());
        }

        // 从 RHI 事件类型判断并转换
        static ui_event convert(const win::event& e) {
            switch (e.get_type()) {
                case win::event_type::mouse_button_down:
                    return convert_mouse_down(static_cast<const win::mouse_button_down_event&>(e));

                case win::event_type::mouse_button_up:
                    return convert_mouse_up(static_cast<const win::mouse_button_up_event&>(e));

                case win::event_type::mouse_motion:
                    return convert_mouse_move(static_cast<const win::mouse_motion_event&>(e));

                case win::event_type::mouse_wheel:
                    return convert_mouse_wheel(static_cast<const win::mouse_wheel_event&>(e));

                case win::event_type::key_down:
                    return convert_key_down(static_cast<const win::key_down_event&>(e));

                case win::event_type::key_up:
                    return convert_key_up(static_cast<const win::key_up_event&>(e));

                case win::event_type::text_input:
                    return convert_text_input(static_cast<const win::text_input_event&>(e));

                case win::event_type::window_resized:
                    return convert_window_resize(static_cast<const win::window_resize_event&>(e));

                default:
                    return ui_event();
            }
        }

        // 批量转换事件
        static std::vector<ui_event> convert_batch(const std::vector<std::unique_ptr<win::event>>& rhi_events) {
            std::vector<ui_event> ui_events;
            ui_events.reserve(rhi_events.size());

            for (const auto& e : rhi_events) {
                ui_events.push_back(convert(*e));
            }

            return ui_events;
        }
    };

}
