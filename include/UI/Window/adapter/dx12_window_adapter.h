#pragma once

#ifdef _WIN32

#include "../adapter/ui_window_adapter.h"
#include "../backend/rhi/rhi_ui_context.h"
#include "../core/font_manager.h"
#include "../../../rhi/context.h"
#include "../../../rhi/active_device.h"
#include "../../../rhi/device.h"
#include "../../../rhi/resources.h"
#include "../../../rhi/directx12/dx12_backend.h"  // rhi::create_dx12_context()（DX12 后端细节封闭在 rhi 内）
#include "../../../rhi/sdl2/window.h"
#include "../../../rhi/window/rhi_utils.h"
#include "../../../message/print.hpp"
#include <memory>
#include <functional>

namespace ui {

    // DX12 窗口适配器：与 opengl_window_adapter 同构，全部经 rhi 抽象路径
    // （rhi::context / rhi::device / rhi::swapchain），不出现任何 DX12 裸调用。
    class dx12_window_adapter : public ui_window_adapter_base<win::window> {
    public:
        using base_type = ui_window_adapter_base<win::window>;

        dx12_window_adapter(win::window* window, bool owns_window = false)
            : base_type(window, owns_window) {}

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

            int width = m_window->get_width();
            int height = m_window->get_height();

            // 1. 经 RHI 后端工厂创建 DX12 上下文，窗口关联走 context 抽象接口
            m_rhi_context = rhi::create_dx12_context();
            if (!m_rhi_context ||
                !m_rhi_context->attach_to_window(m_window->get_native_window_handle(),
                                                 static_cast<uint32_t>(width),
                                                 static_cast<uint32_t>(height))) {
                print(MES::_err, "<DX12_Window_Adapter> 初始化DX12上下文或绑定窗口失败");
                release_rhi();
                return false;
            }

            // 2. 取 RHI 设备并发布为活跃设备（UI 渲染器/字体/图集共用）
            try {
                m_rhi_device = m_rhi_context->get_device();
            } catch (const std::exception& e) {
                print(MES::_err, std::string("<DX12_Window_Adapter> 创建 RHI 设备失败: ") + e.what());
                release_rhi();
                return false;
            }
            if (!m_rhi_device) {
                print(MES::_err, "<DX12_Window_Adapter> 获取 RHI 设备失败");
                release_rhi();
                return false;
            }
            rhi::set_active_device(m_rhi_device.get());

            // 3. 经设备抽象创建交换链（present / resize 均走 swapchain 接口）
            m_swapchain = m_rhi_device->create_swapchain(
                m_window->get_native_window_handle(),
                rhi::extents2d{static_cast<uint32_t>(width), static_cast<uint32_t>(height)});
            if (!m_swapchain) {
                print(MES::_err, "<DX12_Window_Adapter> 创建 RHI 交换链失败");
                release_rhi();
                return false;
            }

            // 4. UI 上下文注入外部 RHI 设备，渲染器进入 RHI-only 模式
            auto ui_ctx = std::make_unique<rhi_ui_context>();
            m_rhi_ui_context = ui_ctx.get();
            m_ui_context = std::move(ui_ctx);
            m_rhi_ui_context->set_rhi_device(m_rhi_device.get());

            // 外部窗口语义：SDL 窗口传入 SDL_Window*（事件路由/窗口属性可用）；
            // 非 SDL 窗口退回 HWND（未声明 SDL 语义，SDL 分支不触发，安全空转）。
            bool ui_ok = false;
            if (auto* sdl_win = dynamic_cast<sdl2::window*>(m_window)) {
                m_rhi_ui_context->set_external_sdl_semantics(true);
                ui_ok = m_rhi_ui_context->initialize_from_native(
                    static_cast<void*>(sdl_win->get_window()), nullptr);
            } else {
                ui_ok = m_rhi_ui_context->initialize_from_native(
                    m_window->get_native_window_handle(), nullptr);
            }

            if (!ui_ok) {
                print(MES::_err, "<DX12_Window_Adapter> UI 渲染器 RHI 路径初始化失败");
                m_ui_context.reset();
                m_rhi_ui_context = nullptr;
                release_rhi();
                return false;
            }

            m_ui_context->set_size(width, height);
            m_ui_context->set_title(m_window->get_title());
            m_ui_context->set_vsync(config.enable_vsync);
            m_ui_context->set_clear_color(config.clear_color);

            // 注入 font_manager 设备（与另两个适配器一致），否则控件文字退化为占位方块
            font_manager::instance().set_device(m_ui_context->get_device());

            m_initialized = true;
            print(MES::_inf, "<DX12_Window_Adapter> DirectX 12窗口适配器初始化成功（RHI 抽象路径）");
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }
            m_ui_context.reset();
            m_rhi_ui_context = nullptr;
            release_rhi();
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
            if (m_swapchain) {
                uint32_t image_index = m_swapchain->acquire_next_image();
                m_swapchain->present(image_index);
            }
        }

        void on_resize(int width, int height) override {
            if (m_ui_context) {
                m_ui_context->set_size(width, height);
            }
            if (m_swapchain && width > 0 && height > 0) {
                m_swapchain->resize(static_cast<uint32_t>(width),
                                    static_cast<uint32_t>(height));
            }
        }

        rhi::context* get_rhi_context() const {
            return m_rhi_context.get();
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
        void release_rhi() {
            rhi::set_active_device(nullptr);
            m_swapchain.reset();
            m_rhi_device.reset();
            if (m_rhi_context) {
                m_rhi_context->shutdown();
                m_rhi_context.reset();
            }
        }

        std::unique_ptr<rhi::context> m_rhi_context;   // RHI 上下文（DX12 后端实例）
        std::unique_ptr<rhi::device> m_rhi_device;     // 适配器持有并注入 UI 上下文
        std::unique_ptr<rhi::swapchain> m_swapchain;   // 交换链抽象（present / resize）
        rhi_ui_context* m_rhi_ui_context = nullptr;    // 所有权在基类 m_ui_context
    };

    inline std::unique_ptr<dx12_window_adapter> create_dx12_adapter(win::window* window, bool owns_window = false) {
        return dx12_window_adapter::create(window, owns_window);
    }

}

#else

#include "../adapter/ui_window_adapter.h"
#include "../../../rhi/window/window.h"
#include "../../../message/print.hpp"
#include <memory>

namespace ui {

    class dx12_window_adapter : public ui_window_adapter_base<win::window> {
    public:
        using base_type = ui_window_adapter_base<win::window>;

        dx12_window_adapter(win::window* window, bool owns_window = false)
            : base_type(window, owns_window) {}

        bool initialize(const ui_window_adapter_config& config = {}) override {
            (void)config;
            print(MES::_err, "<DX12_Window_Adapter> DirectX 12仅在Windows平台可用");
            return false;
        }

        void shutdown() override {}

        void begin_frame() override {}
        void end_frame() override {}
        void render_ui() override {}

        void on_resize(int width, int height) override {
            (void)width;
            (void)height;
        }

        static std::unique_ptr<dx12_window_adapter> create(win::window* window, bool owns_window = false) {
            return std::make_unique<dx12_window_adapter>(window, owns_window);
        }
    };

    inline std::unique_ptr<dx12_window_adapter> create_dx12_adapter(win::window* window, bool owns_window = false) {
        return dx12_window_adapter::create(window, owns_window);
    }

}

#endif
