#include "ui/window/window_context.h"
#include "ui/window/window_manager.h"
#include "message/print.hpp"

namespace ui {

window_context::window_context(window_id id,
                                 std::unique_ptr<ui_window_adapter> adapter)
    : m_id(id)
    , m_adapter(std::move(adapter))
    , m_scene(std::make_unique<scene>())
{
    m_scene->bind_window(id);
    if (m_adapter) {
        int w = m_adapter->get_width();
        int h = m_adapter->get_height();
        m_scene->set_size(w, h);
    }
}

window_context::~window_context() {
    // 重要：先释放场景（含控件与自绘标题栏可能持有的纹理等 SDL 资源），
    // 再关闭底层渲染适配器。若先调用 m_adapter->shutdown()，其会销毁 device/renderer/
    // window 并调用 TTF/IMG/SDL Quit；而 m_scene 作为成员要到析构体之后才被析构，
    // 此时控件持有的纹理将访问已销毁的 renderer/device —— 即为“窗口句柄析构后仍
    // 访问已销毁上下文”的崩溃根因。先 reset 场景使 SDL 资源在 device/renderer 存活时释放。
    m_scene.reset();

    if (m_adapter) {
        m_adapter->shutdown();
    }
}

void window_context::push_event(const ui_event& e) {
    std::lock_guard<std::mutex> lock(m_event_mutex);
    m_event_queue.push_back(e);
}

void window_context::push_event(ui_event&& e) {
    std::lock_guard<std::mutex> lock(m_event_mutex);
    m_event_queue.push_back(std::move(e));
}

void window_context::drain_events() {
    std::deque<ui_event> local;
    {
        std::lock_guard<std::mutex> lock(m_event_mutex);
        local.swap(m_event_queue);
    }
    for (auto& e : local) {
        // 窗口 resize 事件：触发布局重算
        if (e.type == ui_event_type::window_resize) {
            if (auto* wd = e.window()) {
                on_resize(wd->width, wd->height);
            }
            continue;
        }
        m_scene->handle_event(e);
    }
}

void window_context::set_title(const std::string& title) {
    if (m_adapter && m_adapter->get_ui_context()) {
        m_adapter->get_ui_context()->set_title(title);
    }
}

void window_context::set_size(int w, int h) {
    if (m_adapter && m_adapter->get_ui_context()) {
        m_adapter->get_ui_context()->set_size(w, h);
    }
    m_scene->set_size(w, h);
    // 标题栏宽度跟随窗口（高度固定）
    if (auto* tb = m_scene->get_titlebar()) {
        tb->set_bounds(rect(0, 0, w, tb->height()));
    }
}

void window_context::set_position(int x, int y) {
    if (m_adapter && m_adapter->get_ui_context()) {
        m_adapter->get_ui_context()->set_position(x, y);
    }
}

void window_context::set_opacity(float opacity) {
    if (m_adapter && m_adapter->get_ui_context()) {
        m_adapter->get_ui_context()->set_opacity(opacity);
    }
}

void window_context::set_borderless(bool enable) {
    if (m_adapter && m_adapter->get_ui_context()) {
        m_adapter->get_ui_context()->set_borderless(enable);
    }
}

void window_context::set_fullscreen(bool enable) {
    if (m_adapter && m_adapter->get_ui_context()) {
        m_adapter->get_ui_context()->set_fullscreen(enable);
    }
}

void window_context::minimize() {
    if (m_adapter && m_adapter->get_ui_context()) {
        m_adapter->get_ui_context()->minimize();
    }
}

void window_context::render() {
    if (!m_adapter) return;
    auto* renderer = m_adapter->get_ui_context()
        ? m_adapter->get_ui_context()->get_renderer() : nullptr;
    if (!renderer) return;

    m_adapter->begin_frame();
    m_scene->render(renderer);
    m_adapter->end_frame();
    m_adapter->render_ui();
}

void window_context::on_resize(int w, int h) {
    // 先更新适配器（含渲染器 viewport/projection），再更新场景（布局/声明式重排）。
    // 顺序重要：渲染器投影必须先于布局回填，否则控件 bounds 与渲染坐标系不匹配。
    if (m_adapter) {
        m_adapter->on_resize(w, h);
    }
    m_scene->on_resize(w, h);
}

void window_context::on_close() {
    m_scene->on_exit();
    // 实际关闭窗口：从 window_manager 注册表中移除
    // 这会使 window_count() 减少，主循环可据此判断退出
    window_manager::get().close_window(m_id);
}

} // namespace ui