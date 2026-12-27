#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file event_manager.h
 * @brief 事件管理系统 - 单例模式
 *
 * 提供事件的分发、监听和移除功能。采用单例模式全局唯一管理，
 * 支持基于事件类型的监听器注册、优先级排序、以及鼠标/键盘状态追踪。
 */

#include "event.h"
#include "../../config.hpp"
#include <unordered_map>
#include <vector>
#include <memory>
#include <algorithm>
#include <atomic>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace win {

    using listener_id = uint64_t;

    class DSWY_API event_manager {
    private:
        struct listener_info {
            event_callback callback;
            int priority = 0;
            listener_id id;
        };

        std::unordered_map<event_type, std::vector<listener_info>> m_listeners;
        // 每个事件类型的监听器是否需要重新排序（添加/移除后置脏标记）
        std::unordered_map<event_type, bool> m_listeners_dirty;
        std::vector<std::shared_ptr<event_listener>> m_event_objects;

        bool m_enabled = true;
        bool m_quit_requested = false;
        std::atomic<listener_id> m_next_listener_id{1};

        struct mouse_state {
            int x = 0;
            int y = 0;
            bool buttons[5] = { false };
            bool in_window = false;
        } m_mouse_state;

        struct keyboard_state {
            bool keys[512] = { false };
            bool previous_keys[512] = { false };
            bool text_input_enabled = false;
        } m_keyboard_state;

        event_manager() {
        }

    public:
        static event_manager& get_instance() {
            static event_manager instance;
            return instance;
        }

        event_manager(const event_manager&) = delete;
        event_manager& operator=(const event_manager&) = delete;

        void dispatch_event(event& event) {
            if (!m_enabled) return;

            auto it = m_listeners.find(event.get_type());
            if (it != m_listeners.end()) {
                std::vector<listener_info>& listeners = it->second;

                // 仅在监听器列表发生变化时排序（延迟排序优化）
                bool& dirty = m_listeners_dirty[event.get_type()];
                if (dirty) {
                    std::sort(listeners.begin(), listeners.end(),
                              [](const listener_info& a, const listener_info& b) {
                                  return a.priority > b.priority;
                              });
                    dirty = false;
                }

                for (auto& listener : listeners) {
                    if (listener.callback(event)) {
                        break;
                    }
                }
            }

            for (auto& obj : m_event_objects) {
                if (obj->on_event(event)) {
                    break;
                }
            }

            if (event.get_type() == event_type::quit) {
                m_quit_requested = true;
            }
        }

        listener_id add_listener(event_type type, event_callback callback, int priority = 0) {
            listener_id id = m_next_listener_id++;
            m_listeners[type].push_back({ callback, priority, id });
            m_listeners_dirty[type] = true; // 标记需要重新排序
            return id;
        }

        bool remove_listener(listener_id id) {
            for (auto& [type, listeners] : m_listeners) {
                auto it = std::remove_if(listeners.begin(), listeners.end(),
                    [id](const listener_info& info) {
                        return info.id == id;
                    });
                if (it != listeners.end()) {
                    listeners.erase(it, listeners.end());
                    m_listeners_dirty[type] = true; // 标记需要重新排序
                    return true;
                }
            }
            return false;
        }

        /**
         * @brief 按事件类型和回调函数移除监听器
         * @note 该方法使用 std::function::target_type() 来比较函数对象，
         *       存在以下局限性：
         *       - 只能移除通过相同类型（type-id）注册的回调
         *       - 不同编译单元或动态库中的相同函数可能返回不同的 type_id
         *       - lambda 表达式每次实例化都有不同的类型，因此无法通过本方法移除
         *       推荐优先使用 remove_listener() 按照 listener_id 移除。
         */
        void remove_listener_by_type(event_type type, event_callback callback) {
            auto it = m_listeners.find(type);
            if (it == m_listeners.end()) return;

            auto& listeners = it->second;
            listeners.erase(
                std::remove_if(listeners.begin(), listeners.end(),
                               [&callback](const listener_info& info) {
                                   return info.callback.target_type() == callback.target_type();
                               }),
                listeners.end()
            );
        }

        void add_event_listener(std::shared_ptr<event_listener> listener) {
            m_event_objects.push_back(listener);
        }

        void remove_event_listener(std::shared_ptr<event_listener> listener) {
            m_event_objects.erase(
                std::remove(m_event_objects.begin(), m_event_objects.end(), listener),
                m_event_objects.end()
            );
        }

        void set_enabled(bool enable) {
            m_enabled = enable;
        }

        bool is_quit_requested() const {
            return m_quit_requested;
        }

        void request_quit() {
            m_quit_requested = true;
        }

        void update_key_states() {
            for (int i = 0; i < 512; ++i) {
                m_keyboard_state.previous_keys[i] = m_keyboard_state.keys[i];
            }
        }

        void set_key_state(int key, bool pressed) {
            if (key >= 0 && key < 512) {
                m_keyboard_state.keys[key] = pressed;
            }
        }

        void set_mouse_state(int x, int y) {
            m_mouse_state.x = x;
            m_mouse_state.y = y;
        }

        void set_mouse_button_state(mouse_button button, bool pressed) {
            int index = static_cast<int>(button) - 1;
            if (index >= 0 && index < 5) {
                m_mouse_state.buttons[index] = pressed;
            }
        }

        void set_mouse_in_window(bool in_window) {
            m_mouse_state.in_window = in_window;
        }

        const mouse_state& get_mouse_state() const {
            return m_mouse_state;
        }

        const keyboard_state& get_keyboard_state() const {
            return m_keyboard_state;
        }

        bool is_key_pressed(int key) const {
            if (key >= 0 && key < 512) {
                return m_keyboard_state.keys[key];
            }
            return false;
        }

        bool is_key_just_pressed(int key) const {
            if (key >= 0 && key < 512) {
                return m_keyboard_state.keys[key] && !m_keyboard_state.previous_keys[key];
            }
            return false;
        }

        bool is_key_just_released(int key) const {
            if (key >= 0 && key < 512) {
                return !m_keyboard_state.keys[key] && m_keyboard_state.previous_keys[key];
            }
            return false;
        }

        bool is_mouse_button_pressed(mouse_button button) const {
            int index = static_cast<int>(button) - 1;
            if (index >= 0 && index < 5) {
                return m_mouse_state.buttons[index];
            }
            return false;
        }

        void get_mouse_position(int& x, int& y) const {
            x = m_mouse_state.x;
            y = m_mouse_state.y;
        }

        bool is_mouse_in_window() const {
            return m_mouse_state.in_window;
        }

        ~event_manager() {
            m_listeners.clear();
            m_event_objects.clear();
        }
    };

    extern DSWY_API event_manager& g_event_manager;

}