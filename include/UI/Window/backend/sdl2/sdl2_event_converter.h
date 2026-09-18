#pragma once

// P3-2: SDL2 事件转换器实现
// 将 SDL_Event 转换为 ui_event，从 window_manager.cpp 提取

#include "../../core/event_converter.h"

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL2/SDL.h>

namespace ui {

class sdl2_event_converter : public event_converter {
public:
    // ===== 核心接口 =====

    bool convert(const void* native_event, ui_event& out_event, uint32_t& out_native_id) override {
        const SDL_Event& e = *static_cast<const SDL_Event*>(native_event);
        out_native_id = extract_window_id_impl(e);

        switch (e.type) {
            case SDL_QUIT:
                out_event = ui_event(ui_event_type::window_close);
                out_event.source_window_id = 0;
                return true;

            case SDL_WINDOWEVENT:
                return convert_window_event(e, out_event, out_native_id);

            case SDL_MOUSEBUTTONDOWN:
                out_event = ui_event::mouse_down(e.button.x, e.button.y, e.button.button, out_native_id);
                return true;
            case SDL_MOUSEBUTTONUP:
                out_event = ui_event::mouse_up(e.button.x, e.button.y, e.button.button, out_native_id);
                return true;
            case SDL_MOUSEMOTION:
                out_event = ui_event::mouse_move(e.motion.x, e.motion.y, out_native_id);
                return true;
            case SDL_MOUSEWHEEL: {
                int mx = 0, my = 0;
                SDL_GetMouseState(&mx, &my);
                out_event = ui_event::mouse_wheel(mx, my, e.wheel.x, e.wheel.y, out_native_id);
                return true;
            }

            case SDL_KEYDOWN: {
                ui_key_code key = convert_keycode(e.key.keysym.sym);
                out_event = ui_event::key_down(key, e.key.repeat != 0, out_native_id);
                // 传递修饰键（Ctrl/Shift/Alt）
                auto* kd = out_event.key();
                if (kd) {
                    kd->modifiers = convert_sdl_modifiers(e.key.keysym.mod);
                }
                return true;
            }
            case SDL_KEYUP: {
                ui_key_code key = convert_keycode(e.key.keysym.sym);
                out_event = ui_event::key_up(key, out_native_id);
                return true;
            }

            case SDL_TEXTINPUT:
                // TEXTINPUT 不直接携带 windowID，由 handle_special_event 处理
                return false;

            default:
                return false;
        }
    }

    uint32_t get_event_type(const void* native_event) const override {
        return static_cast<const SDL_Event*>(native_event)->type;
    }

    bool has_window_id(uint32_t event_type) const override {
        return event_type != SDL_QUIT && event_type != SDL_TEXTINPUT;
    }

    uint32_t extract_window_id(const void* native_event) const override {
        return extract_window_id_impl(*static_cast<const SDL_Event*>(native_event));
    }

    bool is_quit_event(uint32_t event_type) const override {
        return event_type == SDL_QUIT;
    }

    bool is_text_input_event(uint32_t event_type) const override {
        return event_type == SDL_TEXTINPUT;
    }

    bool needs_special_routing(uint32_t event_type) const override {
        return event_type == SDL_TEXTINPUT;
    }

    ui_event handle_special_event(const void* native_event, window_id focused_window) const override {
        const SDL_Event& e = *static_cast<const SDL_Event*>(native_event);
        if (e.type == SDL_TEXTINPUT && focused_window.is_valid()) {
            ui_event ui_e = ui_event::text_input(e.text.text, 0);
            ui_e.source_window_id = focused_window.value();
            return ui_e;
        }
        return ui_event(ui_event_type::none);
    }

    const char* name() const override { return "SDL2"; }

    // ===== 键码转换（公开，供测试和复用） =====

    static ui_key_code convert_keycode(int sdl_keycode) {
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

private:
    static int convert_sdl_modifiers(uint16_t sdl_mod) {
        int mod = 0;
        if (sdl_mod & KMOD_SHIFT) mod |= static_cast<int>(ui_key_mod::shift);
        if (sdl_mod & KMOD_CTRL)  mod |= static_cast<int>(ui_key_mod::ctrl);
        if (sdl_mod & KMOD_ALT)   mod |= static_cast<int>(ui_key_mod::alt);
        if (sdl_mod & KMOD_CAPS)  mod |= static_cast<int>(ui_key_mod::caps_lock);
        if (sdl_mod & KMOD_NUM)   mod |= static_cast<int>(ui_key_mod::num_lock);
        return mod;
    }

    uint32_t extract_window_id_impl(const SDL_Event& e) const {
        if (e.type == SDL_WINDOWEVENT) return e.window.windowID;
        if (e.type >= SDL_KEYDOWN && e.type <= SDL_MOUSEWHEEL) return e.key.windowID;
        if (e.type == SDL_TEXTINPUT) return 0;  // 无 windowID
        return 0;
    }

    bool convert_window_event(const SDL_Event& e, ui_event& out_event, uint32_t native_id) const {
        // 问题3修复：RESIZED 与 SIZE_CHANGED 均表示窗口尺寸变化，都应转换为
        // window_resize 事件触发 scene 重排。此前只认 RESIZED，而 RHI 后端最大化
        // （SDL_SetWindowFullscreen）在 Windows 上常只回投 SIZE_CHANGED ⇒ 事件丢失、
        // 控件不重排。重复触发无害（scene::on_resize 幂等重排）。
        if (e.window.event == SDL_WINDOWEVENT_RESIZED ||
            e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            out_event = ui_event::window_resize(e.window.data1, e.window.data2, native_id);
            return true;
        }
        if (e.window.event == SDL_WINDOWEVENT_CLOSE) {
            out_event = ui_event::window_close(native_id);
            return true;
        }
        return false;
    }
};

} // namespace ui
