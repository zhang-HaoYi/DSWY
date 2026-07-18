#ifndef MYLIB_UI_WINDOW_MANAGER_H
#define MYLIB_UI_WINDOW_MANAGER_H

#include "window_id.h"
#include "window_context.h"
#include "core/ui_types.h"
#include "core/event_converter.h"
#include <unordered_map>
#include <vector>
#include <functional>
#include <memory>

namespace ui {

/**
 * @brief 窗口管理器全局单例
 *
 * 管理多个窗口的生命周期、事件路由、渲染循环。
 * 采用单事件泵架构：SDL_PollEvent 在主线程统一处理，
 * 按窗口 ID 路由到对应 window_context 的事件队列。
 */
class window_manager {
public:
    static window_manager& get();

    // === 窗口生命周期 ===
    window_id create_window(const ui_config& cfg);
    window_id register_window(std::unique_ptr<ui_window_adapter> adapter, const std::string& name = "");
    void close_window(window_id id);
    bool is_valid(window_id id) const;
    window_context& get_window(window_id id);
    const window_context& get_window(window_id id) const;
    window_context* get_window_ptr(window_id id);
    std::vector<window_id> all_windows() const;
    size_t window_count() const;

    // === 主循环集成（单事件泵 + 路由）===
    void process_events();      // SDL_PollEvent → 按 windowID 路由
    void update(float dt);      // drain_events + scene.update
    void render_all();          // 遍历所有窗口 render
    void shutdown_all();        // 逆序关闭

    // === 焦点管理 ===
    window_id focused_window() const { return m_focused; }
    void set_focus(window_id id) { m_focused = id; }

    // === 事件回调 ===
    using global_event_callback = std::function<bool(window_id source, const ui_event& e)>;
    void add_global_event_listener(global_event_callback cb);

    // === 窗口查找 ===
    window_id find_window_by_native_id(uint32_t native_id) const;

private:
    window_manager() = default;
    ~window_manager() = default;
    window_manager(const window_manager&) = delete;
    window_manager& operator=(const window_manager&) = delete;

    /// P3-2: 事件路由（通过 event_converter 抽象，不再直接依赖 SDL）
    void route_native_event(const void* native_event);

    std::unordered_map<uint64_t, std::unique_ptr<window_context>> m_windows;
    window_id m_focused;
    std::vector<global_event_callback> m_global_listeners;
    std::unordered_map<uint32_t, window_id> m_native_id_map;
    std::unique_ptr<event_converter> m_event_converter;  // P3-2: 事件转换器
};

} // namespace ui

#endif // MYLIB_UI_WINDOW_MANAGER_H