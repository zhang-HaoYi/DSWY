#pragma once

#include "../../core/ui_context.h"
#include "../../core/ui_device.h"
#include "rhi_ui_renderer.h"
#include "rhi_ui_device.h"
#include "rhi_ui_font_impl.h"
#include "../../../../rhi/active_device.h"
#include <memory>
#include <functional>
#include <chrono>

namespace ui {

    using rhi_ui_font = rhi_ui_font_impl;

    /**
     * @class rhi_ui_context
     * @brief RHI（渲染硬件接口）UI 上下文实现
     * 
     * 继承自 ui_context，基于 OpenGL 实现 UI 渲染的后端上下文。
     * 管理渲染器（rhi_ui_renderer）、设备（rhi_ui_device）的生命周期，
     * 提供帧循环（begin_frame / end_frame / present）、事件分发、
     * 窗口属性管理等核心功能。
     * 
     * 支持两种初始化方式：
     * - 自建窗口：initialize()
     * - 接入外部原生窗口：initialize_from_native()
     * 
     * @note Phase 4 完成前使用 OpenGL 直接渲染，present() 仅调用 glFlush()
     *       确保命令提交到 GPU，实际的 swap 操作由外部窗口管理。
     */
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

        /**
         * @brief 提交当前帧到 GPU
         * 
         * 优先通过 RHI 抽象接口提交（跨后端），无 RHI 设备时降级到 glFlush。
         * 
         * @note 若接入外部窗口，实际的缓冲区交换 (SwapBuffers) 由外部管理，
         *       本方法仅负责提交渲染命令，不执行 swap 操作。
         */
        void present() override {
            auto* dev = rhi::get_active_device();
            if (dev) {
                // 通过 RHI command_buffer 统一提交流程
                auto cmd = dev->create_command_pool()->create_command_buffer();
                cmd->submit_and_wait();
            } else {
                // 降级到传统 OpenGL 提交
                glFlush();
            }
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

        // ===== Phase 1 新增：窗口属性（RHI 存根）=====
        void set_position(int x, int y) override { /* RHI 暂不支持 */ }
        void get_position(int& x, int& y) const override { x = 0; y = 0; }
        void set_min_size(int w, int h) override { /* RHI 暂不支持 */ }
        void set_max_size(int w, int h) override { /* RHI 暂不支持 */ }
        void set_fullscreen(bool enable) override { /* RHI 暂不支持 */ }
        void set_opacity(float opacity) override { /* RHI 暂不支持 */ }
        float get_opacity() const override { return 1.0f; }
        void set_always_on_top(bool enable) override { /* RHI 暂不支持 */ }
        void set_borderless(bool enable) override { /* RHI 暂不支持 */ }
        uint32_t get_native_window_id() const override { return 0; }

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

        /** @brief 外部窗口句柄，由 initialize_from_native() 传入 */
        void* m_external_window;
        /** @brief 外部设备/上下文句柄，由 initialize_from_native() 传入，可为 nullptr */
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
