#pragma once

#ifdef _WIN32

#include "../adapter/ui_window_adapter.h"
#include "../backend/rhi/rhi_ui_context.h"
#include "../../../rhi/directx12/dx12_context.h"
#include "../../../rhi/directx12/dx12_device.h"
#include "../../../rhi/window/rhi_utils.h"
#include <memory>
#include <functional>

namespace ui {

    class dx12_window_adapter : public ui_window_adapter_base<win::window> {
    public:
        using base_type = ui_window_adapter_base<win::window>;

        dx12_window_adapter(win::window* window, bool owns_window = false)
            : base_type(window, owns_window), m_dx12_context(nullptr) {}

        ~dx12_window_adapter() override {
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

            m_dx12_context = new rhi::directx12::dx12_context();

            HWND hwnd = static_cast<HWND>(m_window->get_native_window_handle());
            if (!hwnd) {
                print(MES::_err, "<DX12_Window_Adapter> 获取窗口句柄失败");
                delete m_dx12_context;
                m_dx12_context = nullptr;
                return false;
            }

            int width = m_window->get_width();
            int height = m_window->get_height();

            if (!m_dx12_context->initialize_with_window(hwnd, width, height)) {
                print(MES::_err, "<DX12_Window_Adapter> 初始化DX12上下文失败");
                delete m_dx12_context;
                m_dx12_context = nullptr;
                return false;
            }

            m_ui_context = std::make_unique<rhi_ui_context>();

            ui_config ui_cfg;
            ui_cfg.width = width;
            ui_cfg.height = height;
            ui_cfg.title = m_window->get_title();
            ui_cfg.vsync = config.enable_vsync;
            ui_cfg.clear_color = config.clear_color;

            if (!m_ui_context->initialize(ui_cfg)) {
                m_ui_context.reset();
                m_dx12_context->shutdown();
                delete m_dx12_context;
                m_dx12_context = nullptr;
                return false;
            }

            m_initialized = true;
            print(MES::_inf, "<DX12_Window_Adapter> DirectX 12窗口适配器初始化成功");
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            m_ui_context.reset();

            if (m_dx12_context) {
                m_dx12_context->shutdown();
                delete m_dx12_context;
                m_dx12_context = nullptr;
            }

            m_initialized = false;
            print(MES::_inf, "<DX12_Window_Adapter> DirectX 12窗口适配器已关闭");
        }

        void begin_frame() override {
            if (!m_initialized) return;

            m_ui_context->begin_frame();
        }

        void end_frame() override {
            if (!m_initialized) return;
            m_ui_context->end_frame();
        }

        void render_ui() override {
            if (!m_initialized) return;

            m_ui_context->present();

            m_dx12_context->present();
        }

        void on_resize(int width, int height) override {
            if (m_ui_context) {
                m_ui_context->set_size(width, height);
            }
            if (m_dx12_context) {
                m_dx12_context->resize(width, height);
            }
        }

        rhi::directx12::dx12_context* get_dx12_context() const {
            return m_dx12_context;
        }

        void begin_3d_scene() {
            if (!m_initialized) return;

            print(MES::_inf, "<DX12_Window_Adapter> 开始3D场景渲染");
        }

        void end_3d_scene() {
            if (!m_initialized) return;

            print(MES::_inf, "<DX12_Window_Adapter> 结束3D场景渲染");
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

        static std::unique_ptr<dx12_window_adapter> create(win::window* window, bool owns_window = false) {
            return std::make_unique<dx12_window_adapter>(window, owns_window);
        }

    private:
        rhi::directx12::dx12_context* m_dx12_context;
    };

    inline std::unique_ptr<dx12_window_adapter> create_dx12_adapter(win::window* window, bool owns_window = false) {
        return dx12_window_adapter::create(window, owns_window);
    }

}

#else

#include "../adapter/ui_window_adapter.h"
#include <memory>

namespace ui {

    class dx12_window_adapter : public ui_window_adapter_base<win::window> {
    public:
        using base_type = ui_window_adapter_base<win::window>;

        dx12_window_adapter(win::window* window, bool owns_window = false)
            : base_type(window, owns_window) {}

        bool initialize(const ui_window_adapter_config& config = {}) override {
            print(MES::_err, "<DX12_Window_Adapter> DirectX 12仅在Windows平台可用");
            return false;
        }

        void shutdown() override {}

        void begin_frame() override {}
        void end_frame() override {}
        void render_ui() override {}

        void on_resize(int width, int height) override {}

        static std::unique_ptr<dx12_window_adapter> create(win::window* window, bool owns_window = false) {
            return std::make_unique<dx12_window_adapter>(window, owns_window);
        }
    };

    inline std::unique_ptr<dx12_window_adapter> create_dx12_adapter(win::window* window, bool owns_window = false) {
        return dx12_window_adapter::create(window, owns_window);
    }

}

#endif
