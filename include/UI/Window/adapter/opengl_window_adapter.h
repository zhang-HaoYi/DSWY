#pragma once

#include "../adapter/ui_window_adapter.h"
#include "../backend/rhi/rhi_ui_context.h"
#include "../core/font_manager.h"
#include "../../../rhi/context.h"
#include "../../../rhi/active_device.h"
#include "../../../rhi/device.h"
#include "../../../rhi/opengl/opengl_backend.h"  // rhi::create_gl_context()（GL 细节封闭在后端头内）
#include "../../../rhi/sdl2/window.h"
#include "../../../rhi/window/rhi_utils.h"
#include "../../../message/print.hpp"
#include <memory>
#include <functional>

namespace ui {

    // T4：窗口适配器仅经 rhi::context / rhi::command_buffer 抽象路径，
    // 不直接包含任何 GL 头或裸 GL 调用；GL 上下文创建由 RHI 后端工厂完成。
    class opengl_window_adapter : public ui_window_adapter_base<win::window> {
    public:
        using base_type = ui_window_adapter_base<win::window>;

        opengl_window_adapter(win::window* window, bool owns_window = false)
            : base_type(window, owns_window), m_gl_context(nullptr) {}

        ~opengl_window_adapter() override {
            if (m_initialized) shutdown();
        }

        bool initialize(const ui_window_adapter_config& config = {}) override {
            if (m_initialized) return true;
            if (!m_window) return false;
            m_config = config;

            m_gl_context = rhi::create_gl_context();
            rhi::window_attachment attachment = rhi::window_attachment::from_window(m_window);
            if (!m_gl_context || !m_gl_context->initialize_with_attachment(attachment)) {
                m_gl_context.reset();
                return false;
            }

            // T5 RHI 桥接：GL 上下文就绪后发布活跃 RHI 设备，供 rhi_ui_renderer
            // 与中央单视图纹理/着色器路径共用（同 dx12_window_adapter 口径）。
            try {
                m_rhi_device = m_gl_context->get_device();
                if (m_rhi_device) rhi::set_active_device(m_rhi_device.get());
            } catch (...) {
                m_rhi_device.reset();
            }

            auto ui_ctx = std::make_unique<rhi_ui_context>();
            if (m_rhi_device) ui_ctx->set_rhi_device(m_rhi_device.get());
            m_rhi_ui_context = ui_ctx.get();
            m_ui_context = std::move(ui_ctx);

            ui_config ui_cfg;
            ui_cfg.width = m_window->get_width();
            ui_cfg.height = m_window->get_height();
            ui_cfg.title = m_window->get_title();
            ui_cfg.vsync = config.enable_vsync;
            ui_cfg.clear_color = config.clear_color;
            m_clear_color = config.clear_color;

            bool ui_ok = false;
            if (auto* sdl_win = dynamic_cast<sdl2::window*>(m_window)) {
                m_rhi_ui_context->set_external_sdl_semantics(true);
                ui_ok = m_ui_context->initialize_from_native(
                    static_cast<void*>(sdl_win->get_window()),
                    static_cast<void*>(sdl_win->get_gl_context()));
            } else {
                ui_ok = m_ui_context->initialize(ui_cfg);
            }
            if (!ui_ok) {
                m_ui_context.reset();
                m_rhi_ui_context = nullptr;
                rhi::set_active_device(nullptr);
                m_rhi_device.reset();
                m_gl_context->shutdown();
                m_gl_context.reset();
                return false;
            }
            m_ui_context->set_size(ui_cfg.width, ui_cfg.height);
            m_ui_context->set_title(ui_cfg.title);
            m_ui_context->set_vsync(ui_cfg.vsync);
            m_ui_context->set_clear_color(ui_cfg.clear_color);
            font_manager::instance().set_device(m_ui_context->get_device());
            m_initialized = true;
            return true;
        }

        void shutdown() override {
            if (!m_initialized) return;
            m_ui_context.reset();
            m_rhi_ui_context = nullptr;
            rhi::set_active_device(nullptr);
            m_rhi_device.reset();
            if (m_gl_context) {
                m_gl_context->shutdown();
                m_gl_context.reset();
            }
            if (m_owns_window && m_window) {
                delete m_window;
                m_window = nullptr;
            }
            m_initialized = false;
        }

        void begin_frame() override {
            if (!m_initialized) return;
            m_gl_context->make_current();
            m_ui_context->begin_frame();
            // 外部窗口模式下 rhi_ui_context::begin_frame 不清屏：在帧初经 RHI 清屏，
            // 置于 begin_frame 之后使渲染器帧标记置位，后续首个 flush 不再重复清屏。
            if (m_rhi_ui_context) {
                auto* renderer = dynamic_cast<rhi_ui_renderer*>(m_rhi_ui_context->get_renderer());
                if (renderer) renderer->clear(m_clear_color);
            }
        }

        void end_frame() override {
            if (!m_initialized) return;
            m_ui_context->end_frame();
        }

        void render_ui() override {
            if (!m_initialized) return;
            m_ui_context->present();
            // present() 只提交命令，不含缓冲区交换；由平台窗口 swap_buffers 上屏
            if (m_window) m_window->swap_buffers();
            m_gl_context->done_current();
        }

        void on_resize(int width, int height) override {
            if (m_ui_context) m_ui_context->set_size(width, height);
        }

        int get_width() const override {
            if (m_rhi_ui_context && m_rhi_ui_context->get_width() > 0) {
                return m_rhi_ui_context->get_width();
            }
            return base_type::get_width();
        }

        int get_height() const override {
            if (m_rhi_ui_context && m_rhi_ui_context->get_height() > 0) {
                return m_rhi_ui_context->get_height();
            }
            return base_type::get_height();
        }

        // 兼容 ui_canvas_bridge 的原生上下文访问（抽象 rhi::context，不引入 GL 头）
        rhi::context* get_gl_context() const {
            return m_gl_context.get();
        }

        void begin_3d_scene() {
            if (!m_initialized) return;
            m_gl_context->make_current();
        }

        void end_3d_scene() {
            // 深度态由 view_renderer 经 RHI 动态状态设置/恢复
        }

        void render_ui_overlay() {
            if (!m_initialized) return;
            auto* renderer = m_ui_context->get_renderer();
            if (renderer) {
                renderer->reset_stats();
                renderer->begin_batch();
            }
        }

        void finish_ui_overlay() {
            if (!m_initialized) return;
            m_ui_context->end_frame();
            m_ui_context->present();
        }

        static std::unique_ptr<opengl_window_adapter> create(win::window* window, bool owns_window = false) {
            return std::make_unique<opengl_window_adapter>(window, owns_window);
        }

    private:
        std::unique_ptr<rhi::context> m_gl_context;
        std::unique_ptr<rhi::device> m_rhi_device;
        rhi_ui_context* m_rhi_ui_context = nullptr;
        color m_clear_color = color(25, 25, 25, 255);
    };

    inline std::unique_ptr<opengl_window_adapter> create_opengl_adapter(win::window* window, bool owns_window = false) {
        return opengl_window_adapter::create(window, owns_window);
    }

}
