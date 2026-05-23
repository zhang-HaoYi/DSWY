#pragma once

#include "../../core/ui_context.h"
#include "../../core/ui_device.h"
#include "rhi_ui_renderer.h"
#include "rhi_ui_device.h"
#include "rhi_ui_font_impl.h"
#include <memory>
#include <functional>
#include <chrono>

namespace ui {

    using rhi_ui_font = rhi_ui_font_impl;

    class rhi_ui_context : public ui_context {
    public:
        rhi_ui_context() 
            : m_initialized(false), m_owns_context(false), m_width(800), m_height(600), 
              m_vsync(true), m_should_close(false), m_frame_time(0), m_fps(0), m_total_time(0),
              m_external_window(nullptr), m_external_context(nullptr) {}

        ~rhi_ui_context() override {
            if (m_initialized) {
                shutdown();
            }
        }

        bool initialize(const ui_config& config) override {
            if (m_initialized) {
                return true;
            }

            m_owns_context = true;
            m_width = config.width;
            m_height = config.height;
            m_title = config.title;
            m_vsync = config.vsync;
            m_clear_color = config.clear_color;
            m_config = config;

            m_renderer = std::make_unique<rhi_ui_renderer>();
            if (!m_renderer->initialize(m_width, m_height)) {
                return false;
            }

            m_device = std::make_unique<rhi_ui_device>();
            m_device->set_renderer(m_renderer.get());

            m_start_time = std::chrono::high_resolution_clock::now();
            m_last_frame_time = m_start_time;

            m_initialized = true;
            return true;
        }

        bool initialize_from_native(void* window_handle, void* context_handle = nullptr) override {
            if (m_initialized) {
                return true;
            }

            if (!window_handle) {
                return false;
            }

            m_owns_context = false;
            m_external_window = window_handle;
            m_external_context = context_handle;

            m_title = "External Window";
            m_vsync = true;
            m_clear_color = {0, 0, 0, 0};

            m_renderer = std::make_unique<rhi_ui_renderer>();
            if (!m_renderer->initialize(m_width, m_height)) {
                return false;
            }

            m_device = std::make_unique<rhi_ui_device>();
            m_device->set_renderer(m_renderer.get());

            m_start_time = std::chrono::high_resolution_clock::now();
            m_last_frame_time = m_start_time;

            m_initialized = true;
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            m_renderer.reset();
            m_device.reset();
            
            m_external_window = nullptr;
            m_external_context = nullptr;
            m_initialized = false;
            m_owns_context = false;
        }

        bool is_initialized() const override { return m_initialized; }
        bool owns_window() const override { return m_owns_context; }

        void begin_frame() override {
            auto current_time = std::chrono::high_resolution_clock::now();
            m_frame_time = std::chrono::duration<float, std::milli>(current_time - m_last_frame_time).count();
            m_last_frame_time = current_time;

            m_fps = m_frame_time > 0 ? 1000.0f / m_frame_time : 0;
            m_total_time = std::chrono::duration<float>(current_time - m_start_time).count();

            m_renderer->begin_frame();
            if (m_owns_context) {
                m_renderer->clear(m_clear_color);
            }
        }

        void end_frame() override {
            m_renderer->end_frame();
        }

        void present() override {
            // 确保 OpenGL 命令被提交到 GPU，避免 swap 时画面未就绪
            glFlush();
        }

        ui_device* get_device() override { return m_device.get(); }
        ui_renderer* get_renderer() override { return m_renderer.get(); }

        int get_width() const override { return m_width; }
        int get_height() const override { return m_height; }
        float get_scale_factor() const override { return 1.0f; }
        const std::string& get_title() const override { return m_title; }

        void set_title(const std::string& title) override { m_title = title; }
        void set_size(int width, int height) override {
            m_width = width;
            m_height = height;
            if (m_renderer) {
                m_renderer->resize(width, height);
            }
        }
        void set_vsync(bool enabled) override { m_vsync = enabled; }

        bool should_close() const override { return m_should_close; }
        void set_should_close(bool close) { m_should_close = close; }

        void process_events() override {
        }

        void add_event_listener(ui_event_type type, ui_event_handler handler) override {
            m_event_handlers[type] = std::move(handler);
        }

        void remove_event_listener(ui_event_type type) override {
            m_event_handlers.erase(type);
        }

        void dispatch_event(const ui_event& event) {
            auto it = m_event_handlers.find(event.type);
            if (it != m_event_handlers.end()) {
                it->second(event);
            }
        }

        ui_backend_type get_backend_type() const override { return ui_backend_type::opengl; }

        float get_frame_time() const override { return m_frame_time; }
        float get_fps() const override { return m_fps; }
        float get_total_time() const override { return m_total_time; }

        const ui_config& get_config() const override { return m_config; }

        void set_clear_color(const color& c) override { m_clear_color = c; }
        color get_clear_color() const override { return m_clear_color; }

    private:
        bool m_initialized;
        bool m_owns_context;
        int m_width;
        int m_height;
        std::string m_title;
        bool m_vsync;
        bool m_should_close;
        color m_clear_color;
        ui_config m_config;

        void* m_external_window;
        void* m_external_context;

        std::unique_ptr<rhi_ui_renderer> m_renderer;
        std::unique_ptr<rhi_ui_device> m_device;

        std::unordered_map<ui_event_type, ui_event_handler> m_event_handlers;

        std::chrono::high_resolution_clock::time_point m_start_time;
        std::chrono::high_resolution_clock::time_point m_last_frame_time;
        float m_frame_time;
        float m_fps;
        float m_total_time;
    };

}
