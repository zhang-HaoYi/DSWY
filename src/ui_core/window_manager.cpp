#include "ui/window/window_manager.h"
#include "ui/window/window_id.h"
#include "ui/window/adapter/ui_window_adapter.h"
#include "ui/window/adapter/sdl2_window_adapter.h"
#include "ui/window/theme.h"
#include "ui/window/core/font_manager.h"
#include "ui/window/backend/sdl2/sdl2_font.h"
#include "ui/window/backend/sdl2/sdl2_event_converter.h"
#include "ui/window/core/ui_types.h"
#include "UI/declarative/async.h"
#include "rhi/sdl2/window.h"
#include "message/print.hpp"
#include <parser/html/js_bridge.h>
#include <algorithm>

// SDL2 头文件（仅用于 process_events 的事件泵，事件转换由 sdl2_event_converter 处理）
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL2/SDL.h>

namespace ui {

window_manager& window_manager::get() {
    static window_manager instance;
    return instance;
}

// 后端适配器工厂钩子实现：由后端模块（mylib_ui_rhi 等）的静态注册器调用，
// 使 ui_core 不直接依赖 GLEW/HLSL 等后端实现（保持 SDL2 缺省路径零后端依赖）。
void window_manager::set_platform_adapter_factory(ui_backend_type type, platform_adapter_factory factory) {
    m_adapter_factories[type] = std::move(factory);
    print(MES::_log, "<WindowManager> 已注册后端适配器工厂: backend=" + std::to_string(static_cast<int>(type)));
}

bool window_manager::has_platform_adapter_factory(ui_backend_type type) const {
    return m_adapter_factories.find(type) != m_adapter_factories.end();
}

window_id window_manager::create_window(const ui_config& cfg) {
    // 生成窗口 ID
    window_id id("window_" + std::to_string(m_windows.size()));

    // ================================================================
    // 步骤1：创建原生 SDL 窗口（按 cfg.render_backend 选择渲染后端）
    // ================================================================
    // 关键：启用 IME 候选窗 UI（Windows 下 SDL2 默认不显示输入法候选窗，
    // 仅 composition 输入生效；必须在窗口创建前设置）
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");

    int pos_x = (cfg.x < 0) ? static_cast<int>(SDL_WINDOWPOS_CENTERED) : cfg.x;
    int pos_y = (cfg.y < 0) ? static_cast<int>(SDL_WINDOWPOS_CENTERED) : cfg.y;

    uint32_t sdl_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI;
    if (cfg.resizable)  sdl_flags |= SDL_WINDOW_RESIZABLE;
    if (cfg.borderless) sdl_flags |= SDL_WINDOW_BORDERLESS;
    if (cfg.fullscreen) sdl_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

    // 后端 → 原生窗口渲染模式映射（sdl2=软件/SDL_Renderer，opengl=GL 上下文）
    win::backend_rendering native_backend = win::backend_rendering::sdl2;
    if (cfg.render_backend == ui_backend_type::opengl) {
        native_backend = win::backend_rendering::opengl;
    }

    auto sdl_win = std::make_unique<sdl2::window>(
        cfg.title, cfg.width, cfg.height,
        pos_x, pos_y,
        sdl_flags,
        native_backend
    );

    // ================================================================
    // 步骤2：创建窗口适配器（接管窗口所有权），按后端分发
    // ================================================================
    std::unique_ptr<ui_window_adapter> adapter;
    if (cfg.render_backend != ui_backend_type::sdl2) {
        // GL/DX 等后端：走工厂钩子（由 mylib_ui_rhi 等后端模块注册）。
        // 未注册（未链接后端模块）时告警并回退 SDL2，保证窗口可用不崩溃。
        auto it = m_adapter_factories.find(cfg.render_backend);
        if (it == m_adapter_factories.end()) {
            print(MES::_war, "<WindowManager> render_backend 未注册（需链接对应后端模块），回退 SDL2 后端");
        } else {
            adapter = it->second(sdl_win.release(), true);
        }
    }
    if (!adapter) {
        // SDL2 后端（缺省，历史行为；亦作为后端失败时的兜底路径）
        adapter = std::make_unique<sdl2_window_adapter>(
            sdl_win.release(), true  // owns_window = true
        );
    }

    // 初始化适配器（内部创建 sdl2_context、device、event_forwarding）
    ui_window_adapter_config adapter_cfg;
    adapter_cfg.enable_vsync = cfg.vsync;
    if (cfg.clear_color.a > 0) {
        adapter_cfg.clear_color = cfg.clear_color;
    }
    if (!adapter->initialize(adapter_cfg)) {
        print(MES::_err, "<WindowManager> create_window 失败：适配器初始化出错");
        return window_id::invalid();
    }

    // ================================================================
    // 步骤3：创建窗口上下文并绑定适配器
    // ================================================================
    auto ctx = std::make_unique<window_context>(id, std::move(adapter));
    ctx->get_scene().set_size(cfg.width, cfg.height);

    // 窗口透明度（创建时设置）
    if (cfg.opacity < 1.0f) {
        ctx->set_opacity(cfg.opacity);
    }

    // 自定义标题栏（可选）
    if (cfg.custom_titlebar) {
        auto& tm = theme_manager::get();
        if (tm.themes().empty()) {
            tm.init();
        }
        const auto& wtheme = tm.active_window_theme();
        ctx->get_scene().init_titlebar(wtheme, cfg.title, ctx.get());
    }

    // ================================================================
    // 步骤4：注册窗口和事件映射
    // ================================================================
    uint64_t key = id.value();
    m_windows[key] = std::move(ctx);

    // 注册 native_id 映射（process_events 通过此映射将 SDL 事件路由到 window_context）
    uint32_t native_id = m_windows[key]->adapter()->get_ui_context()->get_native_window_id();
    m_native_id_map[native_id] = id;

    // 第一个窗口自动设为焦点
    if (m_windows.size() == 1) {
        m_focused = id;
    }

    print(MES::_log, "<WindowManager> 注册窗口 ID: " + id.name() +
          " (value=" + std::to_string(id.value()) +
          ", native_id=" + std::to_string(native_id) + ")");

    return id;
}

window_id window_manager::register_window(std::unique_ptr<ui_window_adapter> adapter, const std::string& name) {
    if (!adapter || !adapter->get_ui_context()) {
        print(MES::_err, "<WindowManager> register_window 失败：无效的适配器");
        return window_id::invalid();
    }

    window_id id(name.empty() ? ("window_" + std::to_string(m_windows.size())) : name);
    auto ctx = std::make_unique<window_context>(id, std::move(adapter));

    uint64_t key = id.value();
    m_windows[key] = std::move(ctx);

    // 注册 native_id 映射
    uint32_t native_id = m_windows[key]->adapter()->get_ui_context()->get_native_window_id();
    m_native_id_map[native_id] = id;

    print(MES::_log, "<WindowManager> 实际窗口注册 ID: " + id.name() +
          " (native=" + std::to_string(native_id) + ")");

    return id;
}

void window_manager::close_window(window_id id) {
    auto it = m_windows.find(id.value());
    if (it == m_windows.end()) return;

    // 从 native_id 映射中移除
    auto* adapter = it->second->adapter();
    if (adapter && adapter->get_ui_context()) {
        uint32_t native_id = adapter->get_ui_context()->get_native_window_id();
        m_native_id_map.erase(native_id);
    }

    m_windows.erase(it);
    print(MES::_log, "<WindowManager> 关闭窗口: " + id.name());
}

bool window_manager::is_valid(window_id id) const {
    return id.is_valid() && m_windows.count(id.value()) > 0;
}

window_context& window_manager::get_window(window_id id) {
    auto it = m_windows.find(id.value());
    if (it == m_windows.end()) {
        throw ui_error("WindowManager: 无效窗口 ID");
    }
    return *it->second;
}

const window_context& window_manager::get_window(window_id id) const {
    auto it = m_windows.find(id.value());
    if (it == m_windows.end()) {
        throw ui_error("WindowManager: 无效窗口 ID");
    }
    return *it->second;
}

window_context* window_manager::get_window_ptr(window_id id) {
    auto it = m_windows.find(id.value());
    return (it != m_windows.end()) ? it->second.get() : nullptr;
}

std::vector<window_id> window_manager::all_windows() const {
    std::vector<window_id> ids;
    ids.reserve(m_windows.size());
    for (const auto& [val, ctx] : m_windows) {
        ids.push_back(ctx->id());
    }
    return ids;
}

size_t window_manager::window_count() const {
    return m_windows.size();
}

void window_manager::process_events() {
    // P3-2: 懒初始化事件转换器（首次调用时创建）
    if (!m_event_converter) {
        m_event_converter = std::make_unique<sdl2_event_converter>();
    }

    // SDL_PollEvent / SDL_WaitEventTimeout 仍是唯一的 SDL 直接调用（仅在 .cpp 实现中）
    // 所有事件转换逻辑委托给 m_event_converter
    SDL_Event sdl_event;
    if (m_idle_wait) {
        // S3 非忙等模式：无事件时阻塞到 timeout_ms 让出 CPU（协调回投/帧驱动）。
        // 有事件则立即返回并持续路由，直到事件排空、超时，或本帧事件数达到上限。
        // event_limit 上限（默认 32）防止事件流持续不决时长时间滞留内层循环，
        // 从而保证本帧的 update()（含每帧 drain_ui_tasks 消费 UI 回投）与
        // render_all() 能及时返回执行，避免「帧饿死」。超过上限即 break 返回，
        // 剩余事件留待下一帧继续消费（不丢失）。
        int event_limit = m_idle_wait_max_events > 0 ? m_idle_wait_max_events : 32;
        while (SDL_WaitEventTimeout(&sdl_event, m_idle_wait_timeout_ms)) {
            route_native_event(&sdl_event);
            if (--event_limit <= 0) break;   // 已达单帧事件上限，让出本帧
        }
        return;
    }

    // 默认忙轮询（保持历史行为，不破坏现有调用）
    while (SDL_PollEvent(&sdl_event)) {
        route_native_event(&sdl_event);
    }
}

void window_manager::set_idle_wait(bool enable, int timeout_ms) {
    m_idle_wait = enable;
    if (timeout_ms > 0) {
        m_idle_wait_timeout_ms = timeout_ms;
    }
    print(MES::_log,
        std::string("<WindowManager> 空闲等待模式 ") +
        (enable ? "开启" : "关闭") + "; 超时(ms)=" + std::to_string(m_idle_wait_timeout_ms));
}

void window_manager::set_idle_wait_max_events(int max_events) {
    // 事件上限仅对非忙等模式生效且需为正数；非法值保持上次有效配置（不破坏状态）。
    if (max_events > 0) {
        m_idle_wait_max_events = max_events;
        print(MES::_log, std::string("<WindowManager> 空闲等待单帧事件上限=") +
                         std::to_string(m_idle_wait_max_events));
    }
}

void window_manager::route_native_event(const void* native_event) {
    if (!m_event_converter) return;

    uint32_t event_type = m_event_converter->get_event_type(native_event);

    // 退出事件：关闭所有窗口
    // 注意：使用快照迭代（all_windows 复制所有 ID），
    // 因为 on_close() 现在内部调用 close_window() 会修改 m_windows，
    // 直接迭代 m_windows 会导致迭代器失效
    if (m_event_converter->is_quit_event(event_type)) {
        auto snapshot = all_windows();
        for (auto id : snapshot) {
            if (auto* ctx = get_window_ptr(id)) {
                ctx->on_close();
            }
        }
        return;
    }

    // 特殊路由事件（如 SDL_TEXTINPUT 无 windowID）
    if (m_event_converter->needs_special_routing(event_type)) {
        ui_event ui_e = m_event_converter->handle_special_event(native_event, m_focused);
        if (ui_e.type == ui_event_type::none) return;

        if (!m_focused.is_valid()) return;

        // 全局事件回调拦截
        for (auto& cb : m_global_listeners) {
            if (cb(m_focused, ui_e)) return;
        }
        // 投递到焦点窗口
        auto it = m_windows.find(m_focused.value());
        if (it != m_windows.end()) {
            it->second->push_event(std::move(ui_e));
        }
        return;
    }

    // 常规事件：转换并路由
    ui_event ui_e;
    uint32_t native_id = 0;
    if (!m_event_converter->convert(native_event, ui_e, native_id)) return;

    // 查找目标窗口
    window_id target = find_window_by_native_id(native_id);
    if (!target.is_valid()) return;

    ui_e.source_window_id = native_id;

    // 全局事件回调拦截
    for (auto& cb : m_global_listeners) {
        if (cb(target, ui_e)) return;
    }

    // ★ 窗口关闭事件：特殊处理
    if (ui_e.type == ui_event_type::window_close) {
        if (auto* ctx = get_window_ptr(target)) {
            ctx->on_close();
        }
        return;
    }

    // 投递到目标窗口
    auto it = m_windows.find(target.value());
    if (it != m_windows.end()) {
        it->second->push_event(std::move(ui_e));
    }
}

void window_manager::update(float dt) {
    // S3：每帧先消费声明式 UI 回投（挂载/更新控件后再进入本帧更新与渲染路径）。
    // 独立调用 drain_ui_tasks() 亦可，此处保证「update 驱动的循环」也能自动消费。
    declarative::async::drain_ui_tasks();

    for (auto& [id, ctx] : m_windows) {
        ctx->drain_events();
        ctx->get_scene().update(dt);
        // 执行 JS 待处理任务（Promise 微任务等），无任务时 ~0 开销
        if (auto* js_ctx = ctx->js_context()) {
            js_ctx->execute_pending_jobs();
        }
    }
}

void window_manager::drain_ui_tasks() {
    declarative::async::drain_ui_tasks();
}

void window_manager::render_all() {
    for (auto& [id, ctx] : m_windows) {
        ctx->render();
    }
}

void window_manager::shutdown_all() {
    // P1-3: 在关闭窗口前显式释放 font_manager 缓存
    //       避免静态析构顺序问题（TTF_Quit 在 font_manager 析构之前被调用）
    font_manager::instance().clear();

    // 清除 SDL2 字体缓存（也是静态单例，需在 TTF_Quit 前释放）
    sdl2_font_cache::instance().clear();

    std::vector<window_id> ids;
    ids.reserve(m_windows.size());
    for (const auto& [val, ctx] : m_windows) {
        ids.push_back(ctx->id());
    }
    // 逆序关闭
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
        close_window(*it);
    }
}

void window_manager::add_global_event_listener(global_event_callback cb) {
    if (cb) {
        m_global_listeners.push_back(std::move(cb));
    }
}

window_id window_manager::find_window_by_native_id(uint32_t native_id) const {
    auto it = m_native_id_map.find(native_id);
    return (it != m_native_id_map.end()) ? it->second : window_id::invalid();
}

} // namespace ui