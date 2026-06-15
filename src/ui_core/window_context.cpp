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
    m_scene->set_size(w, h);
    m_scene->on_resume();  // 触发场景更新
}

void window_context::on_close() {
    m_scene->on_exit();
}

} // namespace ui