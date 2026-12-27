#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include"../window/event.h"
#include"../window/event_manager.h"
#include"init.h"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace glfw {

    class event_dispatcher : public win::event_dispatcher {
    public:
        event_dispatcher() {}
        
        void dispatch(win::event& event) override {
            switch (event.get_type()) {
            case win::event_type::window_resized:
                if (m_window_resize_callback) {
                    m_window_resize_callback(static_cast<win::window_resize_event&>(event));
                }
                break;
            case win::event_type::window_moved:
                if (m_window_move_callback) {
                    m_window_move_callback(static_cast<win::window_move_event&>(event));
                }
                break;
            case win::event_type::window_close:
                if (m_window_close_callback) {
                    m_window_close_callback(static_cast<win::window_close_event&>(event));
                }
                break;
            case win::event_type::key_down:
                if (m_key_down_callback) {
                    m_key_down_callback(static_cast<win::key_down_event&>(event));
                }
                break;
            case win::event_type::key_up:
                if (m_key_up_callback) {
                    m_key_up_callback(static_cast<win::key_up_event&>(event));
                }
                break;
            case win::event_type::text_input:
                if (m_text_input_callback) {
                    m_text_input_callback(static_cast<win::text_input_event&>(event));
                }
                break;
            case win::event_type::mouse_motion:
                if (m_mouse_motion_callback) {
                    m_mouse_motion_callback(static_cast<win::mouse_motion_event&>(event));
                }
                break;
            case win::event_type::mouse_button_down:
                if (m_mouse_button_down_callback) {
                    m_mouse_button_down_callback(static_cast<win::mouse_button_down_event&>(event));
                }
                break;
            case win::event_type::mouse_button_up:
                if (m_mouse_button_up_callback) {
                    m_mouse_button_up_callback(static_cast<win::mouse_button_up_event&>(event));
                }
                break;
            case win::event_type::mouse_wheel:
                if (m_mouse_wheel_callback) {
                    m_mouse_wheel_callback(static_cast<win::mouse_wheel_event&>(event));
                }
                break;
            case win::event_type::quit:
                if (m_quit_callback) {
                    m_quit_callback(static_cast<win::quit_event&>(event));
                }
                break;
            default:
                break;
            }
        }

        // 窗口事件回调
        void on_window_resize(std::function<void(win::window_resize_event&)> callback) override {
            m_window_resize_callback = callback;
        }

        void on_window_move(std::function<void(win::window_move_event&)> callback) override {
            m_window_move_callback = callback;
        }

        void on_window_close(std::function<void(win::window_close_event&)> callback) override {
            m_window_close_callback = callback;
        }

        // 键盘事件回调
        void on_key_down(std::function<void(win::key_down_event&)> callback) override {
            m_key_down_callback = callback;
        }

        void on_key_up(std::function<void(win::key_up_event&)> callback) override {
            m_key_up_callback = callback;
        }

        void on_text_input(std::function<void(win::text_input_event&)> callback) override {
            m_text_input_callback = callback;
        }

        // 鼠标事件回调
        void on_mouse_motion(std::function<void(win::mouse_motion_event&)> callback) override {
            m_mouse_motion_callback = callback;
        }

        void on_mouse_button_down(std::function<void(win::mouse_button_down_event&)> callback) override {
            m_mouse_button_down_callback = callback;
        }

        void on_mouse_button_up(std::function<void(win::mouse_button_up_event&)> callback) override {
            m_mouse_button_up_callback = callback;
        }

        void on_mouse_wheel(std::function<void(win::mouse_wheel_event&)> callback) override {
            m_mouse_wheel_callback = callback;
        }

        // 其他事件回调
        void on_quit(std::function<void(win::quit_event&)> callback) override {
            m_quit_callback = callback;
        }

        void on_drop_file(std::function<void(win::drop_file_event&)> callback) override {
            m_drop_file_callback = callback;
        }

        void on_drop_text(std::function<void(win::drop_text_event&)> callback) override {
            m_drop_text_callback = callback;
        }

    private:
        // 窗口事件回调
        std::function<void(win::window_resize_event&)> m_window_resize_callback;
        std::function<void(win::window_move_event&)> m_window_move_callback;
        std::function<void(win::window_close_event&)> m_window_close_callback;
        
        // 键盘事件回调
        std::function<void(win::key_down_event&)> m_key_down_callback;
        std::function<void(win::key_up_event&)> m_key_up_callback;
        std::function<void(win::text_input_event&)> m_text_input_callback;
        
        // 鼠标事件回调
        std::function<void(win::mouse_motion_event&)> m_mouse_motion_callback;
        std::function<void(win::mouse_button_down_event&)> m_mouse_button_down_callback;
        std::function<void(win::mouse_button_up_event&)> m_mouse_button_up_callback;
        std::function<void(win::mouse_wheel_event&)> m_mouse_wheel_callback;
        
        // 其他事件回调
        std::function<void(win::quit_event&)> m_quit_callback;
        std::function<void(win::drop_file_event&)> m_drop_file_callback;
        std::function<void(win::drop_text_event&)> m_drop_text_callback;
    };

} // namespace glfw