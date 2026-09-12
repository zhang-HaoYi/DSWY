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
    void process_events();      // 事件泵 → 按 windowID 路由
    void update(float dt);      // drain_events + scene.update + JS jobs
    void render_all();          // 遍历所有窗口 render
    void shutdown_all();        // 逆序关闭

    // === 声明式回投挂接点（S3：无阻塞执行）===
    // 消费 declarative::async 的 UI 回投任务（在 UI 线程执行，建议每帧调用）。
    // 内部对应 update() 每帧也会调用；独立调用便于在自定义循环中聚焦消费。
    void drain_ui_tasks();

    // === 空闲等待（S3：主循环去忙等，默认关闭不破坏现有行为）===
    // enable=true  时 process_events 无事件改用 SDL_WaitEventTimeout(timeout_ms)
    //              让出 CPU（非忙等），timeout_ms 用于协调回投/帧驱动信号。
    // enable=false 时保持原有 SDL_PollEvent 忙轮询（默认值，向后兼容）。
    void set_idle_wait(bool enable, int timeout_ms = 4);
    bool idle_wait_enabled() const { return m_idle_wait; }

    // === 空闲等待事件上限（S3：防帧饿死，可配）===
    // 非忙等模式下，事件流持续不断时会长时间停留在 inner 事件循环，饿死本帧的
    // update()（含每帧 drain_ui_tasks 消费 UI 回投）与 render_all()。
    // max_events 为 process_events 单次调用的处理事件数上限：超过即返回，让调用
    // 方有机会执行 update/render，再于下一帧继续消费剩余事件。
    // 仅在空闲等待开启时生效；默认 SDL_PollEvent 忙轮询不做此改动（非回归）。
    void set_idle_wait_max_events(int max_events);
    int  idle_wait_max_events() const { return m_idle_wait_max_events; }

    // === 焦点管理 ===
    window_id focused_window() const { return m_focused; }
    void set_focus(window_id id) { m_focused = id; }

    // === 事件回调 ===
    using global_event_callback = std::function<bool(window_id source, const ui_event& e)>;
    void add_global_event_listener(global_event_callback cb);

    // === 窗口查找 ===
    window_id find_window_by_native_id(uint32_t native_id) const;

    // === 后端适配器工厂钩子（解耦 ui_core 与 GL/DX 等后端实现）===
    // create_window 按 ui_config.render_backend 分发；SDL2 为内置缺省路径，
    // opengl/directx12 等后端由各自模块（mylib_ui_rhi 等，WHOLE_ARCHIVE 链接）
    // 通过 set_platform_adapter_factory 注册工厂后启用。未注册时回退 SDL2 并告警。
    // platform_window 为 sdl2::window*（create_window 内创建，所有权随 owns_window 转移）。
    using platform_adapter_factory =
        std::function<std::unique_ptr<ui_window_adapter>(void* platform_window, bool owns_window)>;
    void set_platform_adapter_factory(ui_backend_type type, platform_adapter_factory factory);
    bool has_platform_adapter_factory(ui_backend_type type) const;

private:
    window_manager() = default;
    ~window_manager() = default;
    window_manager(const window_manager&) = delete;
    window_manager& operator=(const window_manager&) = delete;

    /// P3-2: 事件路由（通过 event_converter 抽象，不再直接依赖 SDL）
    void route_native_event(const void* native_event);

    std::unordered_map<ui_backend_type, platform_adapter_factory> m_adapter_factories;

    std::unordered_map<uint64_t, std::unique_ptr<window_context>> m_windows;
    window_id m_focused;
    std::vector<global_event_callback> m_global_listeners;
    std::unordered_map<uint32_t, window_id> m_native_id_map;
    std::unique_ptr<event_converter> m_event_converter;  // P3-2: 事件转换器

    // S3 空闲等待（默认关闭维持历史 PollEvent 忙轮询，不破坏现有调用）
    bool m_idle_wait = false;           // 是否启用 SDL_WaitEventTimeout 非忙等
    int  m_idle_wait_timeout_ms = 4;    // 无事件时让出 CPU 的超时（毫秒）
    int  m_idle_wait_max_events = 32;   // 非忙等下单帧最大事件处理数（防帧饿死，默认 32）
};

} // namespace ui

#endif // MYLIB_UI_WINDOW_MANAGER_H