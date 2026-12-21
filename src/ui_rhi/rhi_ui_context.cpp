#include "../../include/UI/Window/backend/rhi/rhi_ui_context.h"
#include "../../include/rhi/device.h"
#include "../../include/rhi/command_queue.h"
#include "../../include/message/print.hpp"
#include "../../include/rhi/opengl/gl_post.h"

#include <cassert>

// 窗口属性补齐（S4.5）：有外部窗口且 SDL 可用时用 SDL 原生 API 下发；
// 否则走「记录缓存 + 安全空转」软实现。SDL 依赖仅在编译期可用时引入，
// 不在此处新增任何第三方平台 API 依赖（SDL 本就在项目依赖内）。
#ifdef MYLIB_SDL2_FOUND
    #ifndef SDL_MAIN_HANDLED
    #define SDL_MAIN_HANDLED
    #endif
    #include <SDL2/SDL.h>
#endif

#ifdef _WIN32
    #include <GL/glew.h>
#elif defined(__APPLE__)
    #include <OpenGL/gl3.h>
#else
    #include <GL/gl.h>
#endif

namespace ui {

// T4/F1 同线程自证（C8）：UI present 由窗口线程（GL context owner）驱动，调用结构
// 保持不变。只在开启执行器且有 owner 时断言；关闭态（RHI_GL_SUBMIT_EXECUTOR=0）
// 或无 owner 时不断言，保持旧路径逐位一致（C3）。
static void assert_ui_gl_owner_thread() {
    auto& ex = rhi::opengl::gl_submit_executor::instance();
    if (ex.enabled() && ex.has_owner() && !ex.is_owner_thread()) {
        print(MES::_err, "<UI_RHI> F1 契约破坏：present 不在 GL owner 线程");
        assert(false && "UI GL 入口必须运行在 GL owner 线程");
    }
}

// 返回可直接按 SDL_Window* 使用的外部窗口句柄。
// 结论：rhi_ui_context 由 initialize_from_native(void* window_handle, ...) 接入外部窗口，
// 但 void* 无法判定真实类型。因此仅当调用方链路确能保证传入 SDL_Window*，并先行
// set_external_sdl_semantics(true) 声明后，才可能返回该句柄。
// 取舍：宁可保守返回 nullptr（软实现仅记录缓存 + 空转），也绝不把裸 HWND 等未知句柄
// 强转 SDL_Window* 调 SDL 造成崩溃。见 rhi_ui_context.h 顶部注释。
void* rhi_ui_context::external_sdl_window() const {
    // 未显式声明 SDL 语义 ⇒ 视为非 SDL/未知，SDL 分支不触发（安全兜底）。
    if (!m_external_is_sdl) {
        return nullptr;
    }
#ifdef MYLIB_SDL2_FOUND
    return m_external_window;   // 仅当使用方按 SDL_Window* 接入并显式声明时安全
#else
    return nullptr;
#endif
}

// ========================================================================
// Phase 1 窗口属性（S4.5 补齐）—— 统一「记录缓存 + 有实窗时下放 SDL」模式
// ========================================================================
void rhi_ui_context::set_position(int x, int y) {
    m_pos_x = x;
    m_pos_y = y;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* w = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_SetWindowPosition(w,
            x < 0 ? SDL_WINDOWPOS_CENTERED : x,
            y < 0 ? SDL_WINDOWPOS_CENTERED : y);
    }
#endif
}

void rhi_ui_context::get_position(int& x, int& y) const {
    x = m_pos_x;
    y = m_pos_y;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* w = static_cast<SDL_Window*>(external_sdl_window())) {
        int rx = 0, ry = 0;
        SDL_GetWindowPosition(w, &rx, &ry);   // 有实窗时以系统实际位置为准
        x = rx;
        y = ry;
    }
#endif
}

void rhi_ui_context::set_min_size(int w, int h) {
    m_min_w = w;
    m_min_h = h;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_SetWindowMinimumSize(sdl_win, w, h);
    }
#endif
}

void rhi_ui_context::set_max_size(int w, int h) {
    m_max_w = w;
    m_max_h = h;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_SetWindowMaximumSize(sdl_win, w, h);
    }
#endif
}

void rhi_ui_context::set_fullscreen(bool enable) {
    m_fullscreen = enable;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_SetWindowFullscreen(sdl_win, enable ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        print(MES::_log, "<RHI_UI_Ctx> set_fullscreen(" + std::string(enable ? "on" : "off") + ") SDL 下发");
    } else {
        print(MES::_war, "<RHI_UI_Ctx> set_fullscreen(" + std::string(enable ? "on" : "off") + ") 无 SDL 外部窗口");
    }
#else
    print(MES::_war, "<RHI_UI_Ctx> set_fullscreen: SDL 不可用，仅记录状态");
#endif
}

void rhi_ui_context::set_opacity(float opacity) {
    // 夹取到合法区间 [0,1]，避免透传非法值损坏窗口
    m_opacity = opacity < 0.0f ? 0.0f : (opacity > 1.0f ? 1.0f : opacity);
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_SetWindowOpacity(sdl_win, m_opacity);
    }
#endif
}

float rhi_ui_context::get_opacity() const {
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        float real = m_opacity;
        if (SDL_GetWindowOpacity(sdl_win, &real) == 0) {
            return real;                          // 有实窗时读取系统实际值
        }
    }
#endif
    return m_opacity;                             // 无窗时返回缓存
}

void rhi_ui_context::set_always_on_top(bool enable) {
    m_always_on_top = enable;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_SetWindowAlwaysOnTop(sdl_win, enable ? SDL_TRUE : SDL_FALSE);
    }
#endif
}

void rhi_ui_context::set_borderless(bool enable) {
    m_borderless = enable;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        // SDL 语义相反：SetWindowBordered(SDL_FALSE) = 无边框
        SDL_SetWindowBordered(sdl_win, enable ? SDL_FALSE : SDL_TRUE);
    }
#endif
}

void rhi_ui_context::minimize() {
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_MinimizeWindow(sdl_win);
    }
    // 无外部窗口：最小化无意义，安全空转
#endif
}

uint32_t rhi_ui_context::get_native_window_id() const {
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        return SDL_GetWindowID(sdl_win);
    }
#endif
    return 0;   // 无外部窗口时无原生 ID
}

// set_size 实现：除更新缓存与渲染器投影外，关键差异点是同步真实窗口尺寸。
// 此前仅改渲染器（投影/viewport），OS 窗口纹丝不动 ⇒ 自绘标题栏边缘拖拽缩放时
// 内容在原窗口内变形，而非窗口随内容一起变（SDL2 后端经 SDL_SetWindowSize 正常）。
// 机制：SDL_SetWindowSize 在尺寸实际变化时回投 SDL_WINDOWEVENT_RESIZED →
// window_manager 路由 → window_context::on_resize → 场景重排，形成与 SDL2 相同的
// 响应链；同尺寸重复调用对 SDL 是 no-op，不会形成事件回环。
void rhi_ui_context::set_size(int width, int height) {
    m_width = width;
    m_height = height;
#ifdef MYLIB_SDL2_FOUND
    if (SDL_Window* sdl_win = static_cast<SDL_Window*>(external_sdl_window())) {
        SDL_SetWindowSize(sdl_win, width, height);
    } else {
        print(MES::_war, "<RHI_UI_Ctx> set_size(" + std::to_string(width) + "x" +
              std::to_string(height) + ") 无 SDL 外部窗口，仅更新渲染器");
    }
#endif
    if (m_renderer) {
        m_renderer->resize(width, height);
    }
}

// present() 实现：提交当前帧到 GPU
// 优先通过 RHI 抽象接口提交（跨后端），无 RHI 设备时降级到 glFlush
void rhi_ui_context::present() {
    assert_ui_gl_owner_thread();  // F1：present 的 GL 提交与 owner 同线程
    // RHI-only 模式（如 DX12，注入了外部设备）：渲染命令已在 flush_batch_rhi 中
    // 通过 submit_and_wait 提交，这里不再 glFlush（DX 无 GL 上下文，触碰即 AV）。
    if (m_rhi_device) {
        return;
    }
    auto* dev = rhi::get_active_device();
    if (dev) {
        // 通过 RHI command_buffer 统一提交流程
        auto cmd = dev->create_command_pool()->create_command_buffer();
        cmd->submit_and_wait();
    } else {
        // T4/A2：降级提交改走 submit-and-wait 语义——经 gl_post 投递到 GL 唯一执行线程
        // 并阻塞等待，返回时命令已提交（可见语义与旧路径一致）。关闭态 / 无 owner /
        // 当前即 owner 时原地 glFlush，逐位一致且无「无 owner 时闭包不执行」的缺口。
        auto do_flush = [] { glFlush(); };
        auto& ex = rhi::opengl::gl_submit_executor::instance();
        if (ex.enabled() && ex.has_owner()) {
            rhi::opengl::gl_post(do_flush);
        } else {
            do_flush();  // 无执行线程/关闭态：原地提交，自证见上
        }
    }
}

} // namespace ui
