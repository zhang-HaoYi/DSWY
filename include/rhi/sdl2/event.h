#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include"../window/event.h"
#include"../window/event_manager.h"
#include"init.h"
#include <string>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace sdl2 {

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
            case win::event_type::drop_file:
                if (m_drop_file_callback) {
                    m_drop_file_callback(static_cast<win::drop_file_event&>(event));
                }
                break;
            case win::event_type::drop_text:
                if (m_drop_text_callback) {
                    m_drop_text_callback(static_cast<win::drop_text_event&>(event));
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

        // 处理SDL事件
        void process_sdl_events() {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                switch (event.type) {
                case SDL_QUIT:
                {
                    win::quit_event quit_event;
                    dispatch(quit_event);
                    win::g_event_manager.dispatch_event(quit_event);
                    break;
                }
                case SDL_WINDOWEVENT:
                    switch (event.window.event) {
                    case SDL_WINDOWEVENT_MOVED:
                    {
                        win::window_move_event move_event(event.window.data1, event.window.data2);
                        dispatch(move_event);
                        win::g_event_manager.dispatch_event(move_event);
                        break;
                    }
                    case SDL_WINDOWEVENT_RESIZED:
                    case SDL_WINDOWEVENT_SIZE_CHANGED:
                    {
                        win::window_resize_event resize_event(event.window.data1, event.window.data2);
                        dispatch(resize_event);
                        win::g_event_manager.dispatch_event(resize_event);
                        break;
                    }
                    case SDL_WINDOWEVENT_CLOSE:
                    {
                        win::window_close_event close_event;
                        dispatch(close_event);
                        win::g_event_manager.dispatch_event(close_event);
                        break;
                    }
                    case SDL_WINDOWEVENT_ENTER:
                        win::g_event_manager.set_mouse_in_window(true);
                        break;
                    case SDL_WINDOWEVENT_LEAVE:
                        win::g_event_manager.set_mouse_in_window(false);
                        break;
                    default:
                        break;
                    }
                    break;
                case SDL_KEYDOWN:
                {
                    win::key_down_event key_down_event(
                        event.key.keysym.sym,
                        event.key.keysym.scancode,
                        event.key.keysym.mod,
                        event.key.repeat != 0
                    );
                    dispatch(key_down_event);
                    win::g_event_manager.dispatch_event(key_down_event);
                    win::g_event_manager.set_key_state(event.key.keysym.scancode, true);
                    break;
                }
                case SDL_KEYUP:
                {
                    win::key_up_event key_up_event(
                        event.key.keysym.sym,
                        event.key.keysym.scancode,
                        event.key.keysym.mod
                    );
                    dispatch(key_up_event);
                    win::g_event_manager.dispatch_event(key_up_event);
                    win::g_event_manager.set_key_state(event.key.keysym.scancode, false);
                    break;
                }
                case SDL_TEXTINPUT:
                {
                    win::text_input_event text_input_event(event.text.text);
                    dispatch(text_input_event);
                    win::g_event_manager.dispatch_event(text_input_event);
                    break;
                }
                case SDL_MOUSEMOTION:
                {
                    win::mouse_motion_event mouse_motion_event(
                        event.motion.x,
                        event.motion.y,
                        event.motion.xrel,
                        event.motion.yrel
                    );
                    dispatch(mouse_motion_event);
                    win::g_event_manager.dispatch_event(mouse_motion_event);
                    win::g_event_manager.set_mouse_state(event.motion.x, event.motion.y);
                    break;
                }
                case SDL_MOUSEBUTTONDOWN:
                {
                    win::mouse_button button = static_cast<win::mouse_button>(event.button.button);
                    win::mouse_button_down_event mouse_button_down_event(
                        event.button.x,
                        event.button.y,
                        button,
                        event.button.clicks
                    );
                    dispatch(mouse_button_down_event);
                    win::g_event_manager.dispatch_event(mouse_button_down_event);
                    win::g_event_manager.set_mouse_button_state(button, true);
                    break;
                }
                case SDL_MOUSEBUTTONUP:
                {
                    win::mouse_button button = static_cast<win::mouse_button>(event.button.button);
                    win::mouse_button_up_event mouse_button_up_event(
                        event.button.x,
                        event.button.y,
                        button,
                        event.button.clicks
                    );
                    dispatch(mouse_button_up_event);
                    win::g_event_manager.dispatch_event(mouse_button_up_event);
                    win::g_event_manager.set_mouse_button_state(button, false);
                    break;
                }
                case SDL_MOUSEWHEEL:
                {
                    win::mouse_wheel_event mouse_wheel_event(event.wheel.x, event.wheel.y);
                    dispatch(mouse_wheel_event);
                    win::g_event_manager.dispatch_event(mouse_wheel_event);
                    break;
                }
                case SDL_DROPFILE:
                {
                    win::drop_file_event drop_file_event(event.drop.file);
                    dispatch(drop_file_event);
                    win::g_event_manager.dispatch_event(drop_file_event);
                    SDL_free(event.drop.file);
                    break;
                }
                case SDL_DROPTEXT:
                {
                    win::drop_text_event drop_text_event(event.drop.file);
                    dispatch(drop_text_event);
                    win::g_event_manager.dispatch_event(drop_text_event);
                    SDL_free(event.drop.file);
                    break;
                }
                default:
                    break;
                }
            }
            win::g_event_manager.update_key_states();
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

} // namespace sdl2