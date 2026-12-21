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
     * @note Phase 4 完成前使用 OpenGL 直接渲染，present() 走 submit-and-wait 语义
     *       （有 RHI 设备走 command_buffer::submit_and_wait；无设备时经 gl_post
     *       投递 GL owner 并阻塞等待，关闭态/无 owner 原地 glFlush），确保命令提交
     *       到 GPU；实际的 swap 操作由外部窗口管理。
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
            // 若已注入外部 RHI 设备（如 DX12），走 RHI-only 路径；否则走直接 GL 路径。
            bool rend_ok = m_rhi_device
                ? m_renderer->initialize(m_width, m_height, m_rhi_device)
                : m_renderer->initialize(m_width, m_height);
            if (!rend_ok) {
                m_renderer.reset();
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
         * 优先通过 RHI 抽象接口提交（跨后端），无 RHI 设备时降级到 submit-and-wait
         * 语义的 gl_post 提交（关闭态/无 owner 原地 glFlush）。
         * 
         * @note 若接入外部窗口，实际的缓冲区交换 (SwapBuffers) 由外部管理，
         *       本方法仅负责提交渲染命令，不执行 swap 操作。
         */
        void present() override;

        ui_device* get_device() override { return m_device.get(); }
        ui_renderer* get_renderer() override { return m_renderer.get(); }

        int get_width() const override { return m_width; }
        int get_height() const override { return m_height; }
        float get_scale_factor() const override { return 1.0f; }
        const std::string& get_title() const override { return m_title; }

        void set_title(const std::string& title) override { m_title = title; }
        // 实现在 rhi_ui_context.cpp：外部 SDL 窗口存在时同步调用 SDL_SetWindowSize，
        // 由尺寸变化的 SDL_WINDOWEVENT_RESIZED 回投驱动场景重排（与 SDL2 后端行为对齐）。
        void set_size(int width, int height) override;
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

        ui_backend_type get_backend_type() const override {
            // 注入了外部 RHI 设备时以后端为准（如 DX12）；否则为 OpenGL。
            if (m_rhi_device &&
                m_rhi_device->get_backend_type() == rhi::backend_type::directx12) {
                return ui_backend_type::directx12;
            }
            return ui_backend_type::opengl;
        }

        float get_frame_time() const override { return m_frame_time; }
        float get_fps() const override { return m_fps; }
        float get_total_time() const override { return m_total_time; }

        const ui_config& get_config() const override { return m_config; }

        void set_clear_color(const color& c) override {
            m_clear_color = c;
            // 同步到渲染器：DX12 RHI-only 模式由 flush_batch_rhi 的
            // begin_ui_render_pass 消费（GL 路径忽略）
            if (m_renderer) {
                m_renderer->set_clear_color(c);
            }
        }
        color get_clear_color() const override { return m_clear_color; }

        // ===== Phase 1 新增：窗口属性（S4.5 补齐）=====
        // 实现对上层隐藏外部窗口句柄类型与 SDL 依赖细节：
        //   * 仅当外部句柄「确凿为 SDL_Window*」时（调用方先 set_external_sdl_semantics(true)，
        //     且 SDL 编译期可用）⇒ 窗口属性由 SDL API 下放到真实窗口，getter 以系统实际值为准；
        //   * 无外部窗口 / 非 SDL 句柄 / 未声明 SDL 语义 / SDL 不可用 ⇒ 仅记录缓存 + 安全空转
        //     （getter 读取缓存）。绝不把未知类型句柄强转 SDL_Window* 调 SDL，避免崩溃；
        //     「记录该缓存 + getter 读缓存」保证 setter 不崩溃、语义可回读。
        void set_position(int x, int y) override;
        void get_position(int& x, int& y) const override;
        void set_min_size(int w, int h) override;
        void set_max_size(int w, int h) override;
        void set_fullscreen(bool enable) override;
        void set_opacity(float opacity) override;
        float get_opacity() const override;
        void set_always_on_top(bool enable) override;
        void set_borderless(bool enable) override;
        void minimize() override;
        uint32_t get_native_window_id() const override;

        /** @brief 显式声明外部窗口句柄为 SDL_Window* 语义。
         *  initialize_from_native(void*) 只接收裸指针，无法判定真实类型；为避免把裸 HWND 等
         *  非 SDL 句柄强转 SDL_Window* 调 SDL 造成崩溃，仅当调用方链路确能稳定提供
         *  SDL_Window* 时，才应先 set_external_sdl_semantics(true) 启用 SDL 下发路径；
         *  默认 false ⇒ 一律「记录缓存 + 空转」，SDL 分支不触发。 */
        void set_external_sdl_semantics(bool is_sdl) { m_external_is_sdl = is_sdl; }

        /** @brief 注入外部 RHI 设备（如 DX12 适配器持有的 dx12_device）。
         *  必须在 initialize_from_native() 之前调用；置位后渲染器走 RHI-only 路径
         *  （按设备后端选 GLSL/HLSL 源码），不再触碰裸 GL。设备生命周期由调用方管理。 */
        void set_rhi_device(rhi::device* dev) { m_rhi_device = dev; }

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

        /** @brief 外部窗口句柄是否确为 SDL_Window*（保守默认 false ⇒ 视为非 SDL/未知）。
         *  详见 set_external_sdl_semantics()；默认路径不触发任何 SDL API。 */
        bool m_external_is_sdl = false;

        /** @brief 外部注入的 RHI 设备（如 DX12）；nullptr 表示走直接 GL 路径。
         *  生命周期由注入方（适配器）管理，本上下文仅持引用。 */
        rhi::device* m_rhi_device = nullptr;

        // ===== Phase 1 窗口属性缓存（S4.5 补齐）=====
        // 「记录缓存 + 无窗口安全空转」软实现依赖这些字段：
        //   setter 先写缓存（即使无窗口也可被 getter 读回）；有真实窗口时再由 .cpp
        //   通过 SDL API 下发到外部窗口，getter 有实窗时以系统实际值为准。
        int m_pos_x = -1;          // 窗口位置（-1 表示居中/未设置）
        int m_pos_y = -1;
        int m_min_w = 0;           // 最小尺寸（0 = 未约束）
        int m_min_h = 0;
        int m_max_w = 0;           // 最大尺寸（0 = 未约束）
        int m_max_h = 0;
        bool m_fullscreen = false; // 全屏态
        float m_opacity = 1.0f;    // 不透明度
        bool m_always_on_top = false;
        bool m_borderless = false;

        // 返回可按 SDL_Window* 使用的句柄；仅当调用方已声明 SDL 语义（m_external_is_sdl）
        // 且 SDL 编译期可用、句柄非空时返回非 nullptr，否则返回 nullptr ⇒ SDL 分支不触发。
        void* external_sdl_window() const;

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
