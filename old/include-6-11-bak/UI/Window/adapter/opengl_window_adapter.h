#pragma once

#include "../adapter/ui_window_adapter.h"
#include "../backend/rhi/rhi_ui_context.h"
#include "../../../rhi/opengl/gl_context.h"
#include "../../../rhi/opengl/gl_device.h"
#include "../../../rhi/window/rhi_utils.h"
#include <GL/glew.h>
#include <memory>
#include <functional>

namespace ui {

    class opengl_window_adapter : public ui_window_adapter_base<win::window> {
    public:
        using base_type = ui_window_adapter_base<win::window>;

        opengl_window_adapter(win::window* window, bool owns_window = false)
            : base_type(window, owns_window), m_gl_context(nullptr) {}

        ~opengl_window_adapter() override {
            if (m_initialized) {
                shutdown();
            }
        }

        bool initialize(const ui_window_adapter_config& config = {}) override {
            if (m_initialized) {
                return true;
            }

            if (!m_window) {
                return false;
            }

            m_config = config;

            m_gl_context = new rhi::opengl::gl_context();

            rhi::window_attachment attachment = rhi::window_attachment::from_window(m_window);
            if (!m_gl_context->initialize_with_attachment(attachment)) {
                delete m_gl_context;
                m_gl_context = nullptr;
                return false;
            }

            m_ui_context = std::make_unique<rhi_ui_context>();

            ui_config ui_cfg;
            ui_cfg.width = m_window->get_width();
            ui_cfg.height = m_window->get_height();
            ui_cfg.title = m_window->get_title();
            ui_cfg.vsync = config.enable_vsync;
            ui_cfg.clear_color = config.clear_color;

            if (!m_ui_context->initialize(ui_cfg)) {
                m_ui_context.reset();
                m_gl_context->shutdown();
                delete m_gl_context;
                m_gl_context = nullptr;
                return false;
            }

            m_initialized = true;
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            m_ui_context.reset();

            if (m_gl_context) {
                m_gl_context->shutdown();
                delete m_gl_context;
                m_gl_context = nullptr;
            }

            m_initialized = false;
        }

        void begin_frame() override {
            if (!m_initialized) return;

            m_gl_context->make_current();

            if (m_config.enable_depth_test) {
                glDisable(GL_DEPTH_TEST);
            }

            m_ui_context->begin_frame();
        }

        void end_frame() override {
            if (!m_initialized) return;
            m_ui_context->end_frame();
        }

        void render_ui() override {
            if (!m_initialized) return;

            m_ui_context->present();

            if (m_config.enable_depth_test) {
                glEnable(GL_DEPTH_TEST);
            }

            m_gl_context->done_current();
        }

        void on_resize(int width, int height) override {
            if (m_ui_context) {
                m_ui_context->set_size(width, height);
            }
        }

        rhi::opengl::gl_context* get_gl_context() const {
            return m_gl_context;
        }

        void begin_3d_scene() {
            if (!m_initialized) return;
            m_gl_context->make_current();

            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LESS);
        }

        void end_3d_scene() {
            if (!m_initialized) return;
            glDisable(GL_DEPTH_TEST);
        }

        void render_ui_overlay() {
            if (!m_initialized) return;

            glDisable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

            // 重置统计并开始批处理，不调用 clear() 避免清除已有内容
            auto* renderer = m_ui_context->get_renderer();
            if (renderer) {
                renderer->reset_stats();
                renderer->begin_batch();
            }
        }

        void finish_ui_overlay() {
            if (!m_initialized) return;
            m_ui_context->end_frame();

            // 确保 GPU 完成渲染命令，避免 swap_buffers 时画面未就绪
            m_ui_context->present();
        }

        static std::unique_ptr<opengl_window_adapter> create(win::window* window, bool owns_window = false) {
            return std::make_unique<opengl_window_adapter>(window, owns_window);
        }

    private:
        rhi::opengl::gl_context* m_gl_context;
    };

    inline std::unique_ptr<opengl_window_adapter> create_opengl_adapter(win::window* window, bool owns_window = false) {
        return opengl_window_adapter::create(window, owns_window);
    }

}
