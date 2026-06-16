#include "ui/window/window_manager.h"
#include "ui/window/window_id.h"
#include "ui/window/adapter/ui_window_adapter.h"
#include "ui/window/theme.h"
#include "ui/window/core/font_manager.h"
#include "ui/window/backend/sdl2/sdl2_font.h"
#include "message/print.hpp"
#include <algorithm>

// SDL2 头文件（用于事件路由）
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL2/SDL.h>

namespace ui {

// SDL 键码转 ui_key_code（本地实现，避免直接依赖 sdl2_context）
static ui_key_code convert_sdl_keycode(int sdl_keycode) {
    switch (sdl_keycode) {
        case SDLK_RETURN: return ui_key_code::enter;
        case SDLK_ESCAPE: return ui_key_code::escape;
        case SDLK_BACKSPACE: return ui_key_code::backspace;
        case SDLK_TAB: return ui_key_code::tab;
        case SDLK_SPACE: return ui_key_code::space;
        case SDLK_UP: return ui_key_code::up;
        case SDLK_DOWN: return ui_key_code::down;
        case SDLK_LEFT: return ui_key_code::left;
        case SDLK_RIGHT: return ui_key_code::right;
        case SDLK_INSERT: return ui_key_code::insert;
        case SDLK_DELETE: return ui_key_code::delete_key;
        case SDLK_HOME: return ui_key_code::home;
        case SDLK_END: return ui_key_code::end;
        case SDLK_PAGEUP: return ui_key_code::page_up;
        case SDLK_PAGEDOWN: return ui_key_code::page_down;
        case SDLK_a: return ui_key_code::a;
        case SDLK_b: return ui_key_code::b;
        case SDLK_c: return ui_key_code::c;
        case SDLK_d: return ui_key_code::d;
        case SDLK_e: return ui_key_code::e;
        case SDLK_f: return ui_key_code::f;
        case SDLK_g: return ui_key_code::g;
        case SDLK_h: return ui_key_code::h;
        case SDLK_i: return ui_key_code::i;
        case SDLK_j: return ui_key_code::j;
        case SDLK_k: return ui_key_code::k;
        case SDLK_l: return ui_key_code::l;
        case SDLK_m: return ui_key_code::m;
        case SDLK_n: return ui_key_code::n;
        case SDLK_o: return ui_key_code::o;
        case SDLK_p: return ui_key_code::p;
        case SDLK_q: return ui_key_code::q;
        case SDLK_r: return ui_key_code::r;
        case SDLK_s: return ui_key_code::s;
        case SDLK_t: return ui_key_code::t;
        case SDLK_u: return ui_key_code::u;
        case SDLK_v: return ui_key_code::v;
        case SDLK_w: return ui_key_code::w;
        case SDLK_x: return ui_key_code::x;
        case SDLK_y: return ui_key_code::y;
        case SDLK_z: return ui_key_code::z;
        case SDLK_0: return ui_key_code::num0;
        case SDLK_1: return ui_key_code::num1;
        case SDLK_2: return ui_key_code::num2;
        case SDLK_3: return ui_key_code::num3;
        case SDLK_4: return ui_key_code::num4;
        case SDLK_5: return ui_key_code::num5;
        case SDLK_6: return ui_key_code::num6;
        case SDLK_7: return ui_key_code::num7;
        case SDLK_8: return ui_key_code::num8;
        case SDLK_9: return ui_key_code::num9;
        case SDLK_F1: return ui_key_code::f1;
        case SDLK_F2: return ui_key_code::f2;
        case SDLK_F3: return ui_key_code::f3;
        case SDLK_F4: return ui_key_code::f4;
        case SDLK_F5: return ui_key_code::f5;
        case SDLK_F6: return ui_key_code::f6;
        case SDLK_F7: return ui_key_code::f7;
        case SDLK_F8: return ui_key_code::f8;
        case SDLK_F9: return ui_key_code::f9;
        case SDLK_F10: return ui_key_code::f10;
        case SDLK_F11: return ui_key_code::f11;
        case SDLK_F12: return ui_key_code::f12;
        case SDLK_LSHIFT: return ui_key_code::left_shift;
        case SDLK_RSHIFT: return ui_key_code::right_shift;
        case SDLK_LCTRL: return ui_key_code::left_control;
        case SDLK_RCTRL: return ui_key_code::right_control;
        case SDLK_LALT: return ui_key_code::left_alt;
        case SDLK_RALT: return ui_key_code::right_alt;
        default: return ui_key_code::unknown;
    }
}

window_manager& window_manager::get() {
    static window_manager instance;
    return instance;
}

window_id window_manager::create_window(const ui_config& cfg) {
    // 生成窗口 ID
    window_id id("window_" + std::to_string(m_windows.size()));

    // 创建窗口上下文（无适配器，后续可通过 register_window 或 set_adapter 绑定）
    auto ctx = std::make_unique<window_context>(id, nullptr);

    // 设置场景尺寸（使用配置的宽高）
    ctx->get_scene().set_size(cfg.width, cfg.height);

    // 如果启用了自定义标题栏，初始化标题栏主题
    if (cfg.custom_titlebar) {
        const auto& wtheme = theme_manager::get().active_window_theme();
        ctx->get_scene().init_titlebar(wtheme, cfg.title);
    }

    uint64_t key = id.value();
    m_windows[key] = std::move(ctx);

    print(MES::_log, "<WindowManager> 注册窗口 ID: " + id.name() +
          " (value=" + std::to_string(id.value()) + ")");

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
    SDL_Event sdl_event;
    while (SDL_PollEvent(&sdl_event)) {
        route_sdl_event(&sdl_event);
    }
}

void window_manager::route_sdl_event(const void* sdl_event_ptr) {
    const SDL_Event& e = *static_cast<const SDL_Event*>(sdl_event_ptr);
    // 1. 确定目标 native_id
    uint32_t native_id = 0;
    if (e.type == SDL_WINDOWEVENT) {
        native_id = e.window.windowID;
    } else if (e.type == SDL_QUIT) {
        // 关闭所有窗口
        for (auto& [id, ctx] : m_windows) {
            ctx->on_close();
        }
        return;
    } else if (e.type >= SDL_KEYDOWN && e.type <= SDL_MOUSEWHEEL) {
        native_id = e.key.windowID;
    } else if (e.type == SDL_TEXTINPUT) {
        // SDL_TEXTINPUT 不直接携带 windowID，使用当前焦点窗口直接路由
        if (!m_focused.is_valid()) return;
        ui_event ui_e = ui_event::text_input(e.text.text, 0);
        ui_e.source_window_id = m_focused.value();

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

    window_id target = find_window_by_native_id(native_id);
    if (!target.is_valid()) return;

    // 2. 转换为 ui_event
    ui_event ui_e;
    bool has_event = true;

    switch (e.type) {
        case SDL_QUIT:
            ui_e = ui_event(ui_event_type::window_close);
            break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_RESIZED) {
                ui_e = ui_event::window_resize(e.window.data1, e.window.data2, native_id);
            } else if (e.window.event == SDL_WINDOWEVENT_CLOSE) {
                ui_e = ui_event::window_close(native_id);
            } else {
                has_event = false;
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            ui_e = ui_event::mouse_down(e.button.x, e.button.y, e.button.button, native_id);
            break;
        case SDL_MOUSEBUTTONUP:
            ui_e = ui_event::mouse_up(e.button.x, e.button.y, e.button.button, native_id);
            break;
        case SDL_MOUSEMOTION:
            ui_e = ui_event::mouse_move(e.motion.x, e.motion.y, native_id);
            break;
        case SDL_MOUSEWHEEL:
            {
                int mx = 0, my = 0;
                SDL_GetMouseState(&mx, &my);
                ui_e = ui_event::mouse_wheel(mx, my, e.wheel.x, e.wheel.y, native_id);
            }
            break;
        case SDL_KEYDOWN:
            {
                ui_key_code key = convert_sdl_keycode(e.key.keysym.sym);
                ui_e = ui_event::key_down(key, e.key.repeat != 0, native_id);
            }
            break;
        case SDL_KEYUP:
            {
                ui_key_code key = convert_sdl_keycode(e.key.keysym.sym);
                ui_e = ui_event::key_up(key, native_id);
            }
            break;
        case SDL_TEXTINPUT:
            ui_e = ui_event::text_input(e.text.text, native_id);
            break;
        default:
            has_event = false;
            break;
    }

    if (!has_event) return;
    ui_e.source_window_id = native_id;

    // 3. 全局事件回调拦截
    for (auto& cb : m_global_listeners) {
        if (cb(target, ui_e)) return;
    }

    // 4. 投递到目标窗口
    auto it = m_windows.find(target.value());
    if (it != m_windows.end()) {
        it->second->push_event(std::move(ui_e));
    }
}

void window_manager::update(float dt) {
    for (auto& [id, ctx] : m_windows) {
        ctx->drain_events();
        ctx->get_scene().update(dt);
    }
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