#pragma once

#ifdef _WIN32

#include "../adapter/ui_window_adapter.h"
#include "../backend/rhi/rhi_ui_context.h"
#include "../core/font_manager.h"
#include "../../../rhi/directx12/dx12_context.h"
#include "../../../rhi/directx12/dx12_device.h"
#include "../../../rhi/active_device.h"
#include "../../../rhi/sdl2/window.h"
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

            // ===== 关键修复：DX12 不再走「无 device 的直接 GL 渲染器」路径 =====
            // 旧实现调 rhi_ui_context::initialize(ui_cfg)，其内部渲染器硬编码编译
            // GLSL / glViewport 等裸 GL 调用，而 DX12 窗口没有当前 GL 上下文 ⇒ 访问违例
            // （demo 甚至用 SEH 吞掉）。现改为：创建 dx12_device 并注入 UI 上下文，
            // 渲染器进入 RHI-only 模式（原生 HLSL、按后端分派），彻底不触碰 GL。
            try {
                m_rhi_device = m_dx12_context->get_device();
            } catch (const std::exception& e) {
                print(MES::_err, std::string("<DX12_Window_Adapter> 创建 RHI 设备失败: ") + e.what());
                m_dx12_context->shutdown();
                delete m_dx12_context;
                m_dx12_context = nullptr;
                return false;
            }
            rhi::set_active_device(m_rhi_device.get());

            auto ui_ctx = std::make_unique<rhi_ui_context>();
            m_rhi_ui_context = ui_ctx.get();
            m_ui_context = std::move(ui_ctx);
            m_rhi_ui_context->set_rhi_device(m_rhi_device.get());

            // 外部窗口语义：SDL 窗口传入 SDL_Window*（事件路由/窗口属性可用）；
            // 非 SDL 窗口退回 HWND（未声明 SDL 语义 ⇒ SDL 分支不触发，安全空转）。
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
                // 干净失败：不崩溃、明确报错（里程碑 B；出图链路属里程碑 A）
                print(MES::_err, "<DX12_Window_Adapter> UI 渲染器 RHI 路径初始化失败（DX12 出图链路未接通或着色器编译失败）");
                m_ui_context.reset();
                m_rhi_ui_context = nullptr;
                rhi::set_active_device(nullptr);
                m_rhi_device.reset();
                m_dx12_context->shutdown();
                delete m_dx12_context;
                m_dx12_context = nullptr;
                return false;
            }

            m_ui_context->set_size(width, height);
            m_ui_context->set_title(m_window->get_title());
            m_ui_context->set_vsync(config.enable_vsync);
            m_ui_context->set_clear_color(config.clear_color);
            m_clear_color = config.clear_color;

            // 关键修复：注入 font_manager 设备（与 SDL2 适配器对齐）。
            // 缺失时控件 get_font() 恒为 nullptr ⇒ draw_text 退化为占位方块、字形不显示。
            font_manager::instance().set_device(m_ui_context->get_device());

            m_initialized = true;
            print(MES::_inf, "<DX12_Window_Adapter> DirectX 12窗口适配器初始化成功（RHI-only 模式）");
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            m_ui_context.reset();
            m_rhi_ui_context = nullptr;
            rhi::set_active_device(nullptr);
            m_rhi_device.reset();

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
        std::unique_ptr<rhi::device> m_rhi_device;   // DX12 RHI 设备（适配器持有，注入 UI 上下文）
        rhi_ui_context* m_rhi_ui_context = nullptr;  // RHI 专有接口裸指针（所有权在基类 m_ui_context）
        color m_clear_color = color(25, 25, 25, 255);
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
