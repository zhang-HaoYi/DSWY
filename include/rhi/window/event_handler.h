#pragma once

#include "event.h"

namespace win {

    // 事件处理器类
    class event_handler : public event_listener {
    private:
        event_callback m_callback;

    public:
        event_handler(event_callback cb) : m_callback(cb) {}

        bool on_event(event& event) override {
            return m_callback(event);
        }
    };

} // namespace win