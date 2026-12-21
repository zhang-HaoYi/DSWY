#pragma once

#include "../adapter/ui_window_adapter.h"
#include "../backend/rhi/rhi_ui_context.h"
#include "../core/font_manager.h"
#include "../../../rhi/opengl/gl_context.h"
#include "../../../rhi/opengl/gl_submit_executor.h"

#include <cassert>
#include "../../../rhi/opengl/gl_device.h"
#include "../../../rhi/sdl2/window.h"
#include "../../../rhi/window/rhi_utils.h"
#include "../../../message/print.hpp"
#include <GL/glew.h>
#include <memory>
#include <functional>

namespace ui {

    class opengl_window_adapter : public ui_window_adapter_base<win::window> {
    public:
        using base_type = ui_window_adapter_base<win::window>;

    // T4/F1 同线程自证（C8）：窗口适配器的 GL 调用均在窗口线程（GL context owner）
    // 上完成（make_current 所在线程），调用结构保持不变。只在开启执行器且有 owner 时
    // 断言；关闭态（RHI_GL_SUBMIT_EXECUTOR=0）或无 owner 时不断言，保持旧路径逐位一致（C3）。
    void assert_ui_gl_owner_thread() const {
        auto& ex = rhi::opengl::gl_submit_executor::instance();
        if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
            print(MES::_err, "<UI_RHI> F1 契约破坏：窗口适配器 GL 入口不在 owner 线程");
            assert(false && "UI GL 入口必须运行在 GL owner 线程");
        }
    }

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

            // 基类 m_ui_context 是 unique_ptr<ui_context>，set_external_sdl_semantics 等
            // RHI 专有接口需经具体类型指针调用，故另存一份裸指针（所有权仍在基类）。
            auto ui_ctx = std::make_unique<rhi_ui_context>();
            m_rhi_ui_context = ui_ctx.get();
            m_ui_context = std::move(ui_ctx);

            ui_config ui_cfg;
            ui_cfg.width = m_window->get_width();
            ui_cfg.height = m_window->get_height();
            ui_cfg.title = m_window->get_title();
            ui_cfg.vsync = config.enable_vsync;
            ui_cfg.clear_color = config.clear_color;
            m_clear_color = config.clear_color;

            // 关键修复①：以「外部窗口语义」初始化 UI 上下文——传入 SDL_Window* 并声明
            // SDL 语义，使 get_native_window_id() 返回真实 SDL windowID。
            // 此前走 initialize(ui_cfg) 自建语义，native_id 恒为 0，SDL 事件按
            // windowID 路由全部失配（ESC/关闭/resize 不生效），且 present() 后无人
            // swap，画面停留在后缓冲 ⇒「黑屏一闪即超时退出」。
            bool ui_ok = false;
            if (auto* sdl_win = dynamic_cast<sdl2::window*>(m_window)) {
                m_rhi_ui_context->set_external_sdl_semantics(true);
                ui_ok = m_ui_context->initialize_from_native(
                    static_cast<void*>(sdl_win->get_window()),
                    static_cast<void*>(sdl_win->get_gl_context()));
            } else {
                // 非 SDL 平台窗口（如 GLFW）：退回自建语义（无事件路由增强）
                ui_ok = m_ui_context->initialize(ui_cfg);
            }
            if (!ui_ok) {
                m_ui_context.reset();
                m_rhi_ui_context = nullptr;
                m_gl_context->shutdown();
                delete m_gl_context;
                m_gl_context = nullptr;
                return false;
            }
            // initialize_from_native 不携带尺寸/标题/清屏色（接口只收裸句柄），此处补齐
            m_ui_context->set_size(ui_cfg.width, ui_cfg.height);
            m_ui_context->set_title(ui_cfg.title);
            m_ui_context->set_vsync(ui_cfg.vsync);
            m_ui_context->set_clear_color(ui_cfg.clear_color);

            // 关键修复：注入 font_manager 设备（与 SDL2 适配器对齐）。
            // 缺失时控件 get_font() 恒为 nullptr ⇒ draw_text 退化为占位方块、字形不显示。
            font_manager::instance().set_device(m_ui_context->get_device());

            m_initialized = true;
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            m_ui_context.reset();
            m_rhi_ui_context = nullptr;

            if (m_gl_context) {
                m_gl_context->shutdown();
                delete m_gl_context;
                m_gl_context = nullptr;
            }

            // 窗口所有权（与基类 ui_window_adapter_base::shutdown 语义一致）：
            // owns_window=true 时由适配器负责销毁原生窗口（如 window_manager::
            // create_window 路径）；demo 等外部 RAII 持有方走 owns_window=false，不受影响。
            if (m_owns_window && m_window) {
                delete m_window;
                m_window = nullptr;
            }

            m_initialized = false;
        }

        void begin_frame() override {
            if (!m_initialized) return;
            assert_ui_gl_owner_thread();  // F1：clear/深度态裸 GL 调用与 owner 同线程

            m_gl_context->make_current();

            if (m_config.enable_depth_test) {
                glDisable(GL_DEPTH_TEST);
            }

            // 关键修复②：外部窗口模式下 rhi_ui_context::begin_frame 不会 clear
            // （m_owns_context==false），由适配器负责清屏，否则后缓冲残留脏内容。
            glClearColor(m_clear_color.r / 255.0f, m_clear_color.g / 255.0f,
                         m_clear_color.b / 255.0f, m_clear_color.a / 255.0f);
            glClear(GL_COLOR_BUFFER_BIT);

            m_ui_context->begin_frame();
        }

        void end_frame() override {
            if (!m_initialized) return;
            m_ui_context->end_frame();
        }

        void render_ui() override {
            if (!m_initialized) return;
            assert_ui_gl_owner_thread();  // F1：present 前后裸 GL 调用与 owner 同线程

            m_ui_context->present();

            // 关键修复③：present() 只做 glFlush/submit（提交命令），不含缓冲区交换。
            // 由适配器调用平台窗口 swap_buffers()（SDL_GL_SwapWindow），画面才上屏。
            if (m_window) {
                m_window->swap_buffers();
            }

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

        // 修复轮 2 · ⑤（T4 人工验收「UI 不随窗口大小变化重排」根因修复）：
        // rhi 路径下原生 sdl2::window 的 w/h 只由它**自己**的 event_dispatcher
        // 回调更新，而 window_manager 自己泵 SDL 事件、从不调用
        // sdl2::window::process_events() ⇒ 基类 get_width()/get_height() 恒为
        // 窗口创建时的初始值（实测 1280x800 恒定）。
        // 窗口 resize 的实际链路 window_context::drain_events(window_resize)
        // → on_resize → 本适配器 on_resize → ui_context::set_size 已把新尺寸
        // 写进 UI 上下文（渲染器投影同源），故**优先取 UI 上下文尺寸**；
        // 上下文未就绪（初始化早期）时回退原生窗口缓存。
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

        rhi::opengl::gl_context* get_gl_context() const {
            return m_gl_context;
        }

        void begin_3d_scene() {
            if (!m_initialized) return;
            assert_ui_gl_owner_thread();  // F1：深度态裸 GL 调用与 owner 同线程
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
            assert_ui_gl_owner_thread();  // F1：overlay 收尾 GL 调用与 owner 同线程
            m_ui_context->end_frame();

            // 确保 GPU 完成渲染命令，避免 swap_buffers 时画面未就绪
            m_ui_context->present();
        }

        static std::unique_ptr<opengl_window_adapter> create(win::window* window, bool owns_window = false) {
            return std::make_unique<opengl_window_adapter>(window, owns_window);
        }

    private:
        rhi::opengl::gl_context* m_gl_context;
        rhi_ui_context* m_rhi_ui_context = nullptr;     // RHI 专有接口用裸指针（所有权在基类 m_ui_context）
        color m_clear_color = color(25, 25, 25, 255);   // 每帧清屏色（来自适配器 config）
    };

    inline std::unique_ptr<opengl_window_adapter> create_opengl_adapter(win::window* window, bool owns_window = false) {
        return opengl_window_adapter::create(window, owns_window);
    }

}
