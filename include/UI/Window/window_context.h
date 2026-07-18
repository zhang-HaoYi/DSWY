#pragma once

#include "window_id.h"
#include "scene.h"
#include "adapter/ui_window_adapter.h"
#include "core/ui_event.h"
#include <deque>
#include <mutex>
#include <memory>

namespace parser::html { class js_context; }

namespace ui {

/**
 * @brief 单窗口全状态容器
 *
 * 管理单个窗口的适配器、场景、事件队列、焦点状态。
 * 每个窗口实例持有独立的事件队列，由 window_manager 统一路由。
 */
class window_context {
public:
    window_context(window_id id,
                   std::unique_ptr<ui_window_adapter> adapter);
    ~window_context();

    // 禁止拷贝
    window_context(const window_context&) = delete;
    window_context& operator=(const window_context&) = delete;

    // === 标识 ===
    window_id id() const { return m_id; }

    // === 适配器 ===
    ui_window_adapter* adapter() { return m_adapter.get(); }
    const ui_window_adapter* adapter() const { return m_adapter.get(); }

    /** @brief 延迟绑定适配器（用于后端无关窗口创建后设置实际后端） */
    void set_adapter(std::unique_ptr<ui_window_adapter> adapter) {
        m_adapter = std::move(adapter);
        if (m_adapter) {
            m_scene->set_size(m_adapter->get_width(), m_adapter->get_height());
        }
    }

    // === Scene ===
    scene& get_scene() { return *m_scene; }
    const scene& get_scene() const { return *m_scene; }
    scene* scene_ptr() { return m_scene.get(); }

    // === JS 引擎 ===
    void set_js_context(std::shared_ptr<parser::html::js_context> ctx) { m_js_context = std::move(ctx); }
    parser::html::js_context* js_context() const { return m_js_context.get(); }

    // === 独立事件队列（线程安全）===
    void push_event(const ui_event& e);
    void push_event(ui_event&& e);
    void drain_events();    // 取出所有事件 → scene.handle_event()

    // === 焦点状态（窗口级隔离）===
    control::model* focused_control() const { return m_focused; }
    control::model* hovered_control() const { return m_hovered; }
    void set_focused_control(control::model* m) { m_focused = m; }
    void set_hovered_control(control::model* m) { m_hovered = m; }

    // === 窗口属性委托 ===
    void set_title(const std::string& title);
    void set_size(int w, int h);
    void set_position(int x, int y);
    void set_opacity(float opacity);
    void set_borderless(bool enable);
    void set_fullscreen(bool enable);
    void minimize();

    // === 渲染 ===
    void render();

    // === 生命周期 ===
    void on_resize(int w, int h);
    void on_close();

private:
    window_id m_id;
    std::unique_ptr<ui_window_adapter> m_adapter;
    std::unique_ptr<scene> m_scene;
    std::shared_ptr<parser::html::js_context> m_js_context;

    std::mutex m_event_mutex;
    std::deque<ui_event> m_event_queue;

    control::model* m_focused = nullptr;
    control::model* m_hovered = nullptr;
};

} // namespace ui