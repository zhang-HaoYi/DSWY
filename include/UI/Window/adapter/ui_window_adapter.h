#pragma once

#include "../core/ui_context.h"
#include "../core/ui_event.h"
#include <memory>
#include <functional>

namespace ui {

    struct ui_window_adapter_config {
        bool share_context = true;
        bool enable_vsync = true;
        color clear_color = color(25, 25, 25, 255);
        bool enable_depth_test = false;
        bool enable_blending = true;
    };

    class ui_window_adapter {
    public:
        virtual ~ui_window_adapter() = default;

        virtual bool initialize(const ui_window_adapter_config& config = {}) = 0;
        virtual void shutdown() = 0;
        virtual bool is_initialized() const = 0;

        virtual ui_context* get_ui_context() = 0;
        virtual const ui_context* get_ui_context() const = 0;

        virtual void begin_frame() = 0;
        virtual void end_frame() = 0;
        virtual void render_ui() = 0;

        virtual int get_width() const = 0;
        virtual int get_height() const = 0;

        virtual void on_resize(int width, int height) = 0;

        using ui_event_callback = std::function<void(const ui_event&)>;
        virtual void set_event_callback(ui_event_callback callback) = 0;

        virtual void* get_native_window_handle() const = 0;
        virtual void* get_native_context_handle() const = 0;
    };

    template<typename WindowType>
    class ui_window_adapter_base : public ui_window_adapter {
    public:
        using window_type = WindowType;

        ui_window_adapter_base(window_type* window, bool owns_window = false)
            : m_window(window), m_owns_window(owns_window), m_initialized(false) {}

        ~ui_window_adapter_base() override {
            if (m_initialized) {
                shutdown();
            }
        }

        bool is_initialized() const override {
            return m_initialized;
        }

        ui_context* get_ui_context() override {
            return m_ui_context.get();
        }

        const ui_context* get_ui_context() const override {
            return m_ui_context.get();
        }

        int get_width() const override {
            return m_window ? m_window->get_width() : 0;
        }

        int get_height() const override {
            return m_window ? m_window->get_height() : 0;
        }

        void* get_native_window_handle() const override {
            return m_window ? m_window->get_native_window_handle() : nullptr;
        }

        void* get_native_context_handle() const override {
            return m_window ? m_window->get_native_context_handle() : nullptr;
        }

        void set_event_callback(ui_event_callback callback) override {
            m_event_callback = std::move(callback);
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }
            m_ui_context.reset();
            if (m_owns_window && m_window) {
                delete m_window;
                m_window = nullptr;
            }
            m_initialized = false;
        }

    protected:
        window_type* m_window = nullptr;
        bool m_owns_window = false;
        bool m_initialized = false;
        std::unique_ptr<ui_context> m_ui_context;
        ui_window_adapter_config m_config;
        ui_event_callback m_event_callback;

        void notify_event(const ui_event& event) {
            if (m_event_callback) {
                m_event_callback(event);
            }
        }
    };

}
