#pragma once

#include "ui_window_adapter.h"
#include "../backend/sdl2/sdl2_context.h"
#include "../backend/sdl2/sdl2_renderer.h"
#include "../backend/sdl2/sdl2_device.h"
#include "../core/font_manager.h"
#include "../../../rhi/sdl2/window.h"
#include "../../../rhi/sdl2/event.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <memory>
#include <functional>

namespace ui {

    class sdl2_window_adapter : public ui_window_adapter_base<sdl2::window> {
    public:
        using base_type = ui_window_adapter_base<sdl2::window>;

        sdl2_window_adapter(sdl2::window* window, bool owns_window = false)
            : base_type(window, owns_window), m_sdl_renderer(nullptr), m_owns_renderer(false) {}

        ~sdl2_window_adapter() override {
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

            SDL_Window* sdl_window = m_window->get_window();
            if (!sdl_window) {
                return false;
            }

            // 复用 sdl2::window 已创建的渲染器，避免创建第二个
            m_sdl_renderer = m_window->get_renderer();
            if (!m_sdl_renderer) {
                m_sdl_renderer = SDL_GetRenderer(sdl_window);
            }
            if (!m_sdl_renderer) {
                m_sdl_renderer = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
                if (!m_sdl_renderer) {
                    m_sdl_renderer = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_SOFTWARE);
                    if (!m_sdl_renderer) {
                        return false;
                    }
                }
                m_owns_renderer = true;
            } else {
                m_owns_renderer = false;
            }

            // 初始化 SDL_image 和 SDL_ttf
            if (IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG) == 0) {
                // SDL_image 初始化失败，但继续运行
            }
            if (TTF_Init() != 0) {
                // SDL_ttf 初始化失败，但继续运行
            }

            m_ui_context = std::make_unique<sdl2_context>();

            if (!m_ui_context->initialize_from_native(sdl_window, m_sdl_renderer)) {
                m_ui_context.reset();
                if (m_owns_renderer && m_sdl_renderer) {
                    SDL_DestroyRenderer(m_sdl_renderer);
                    m_sdl_renderer = nullptr;
                }
                return false;
            }

            setup_event_forwarding();

            // 设置 font_manager 的 device，使控件能获取默认字体
            font_manager::instance().set_device(m_ui_context->get_device());

            m_initialized = true;
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            // 1. 先销毁UI上下文（释放所有UI资源）
            m_ui_context.reset();

            // 2. 销毁渲染器
            if (m_owns_renderer && m_sdl_renderer) {
                SDL_DestroyRenderer(m_sdl_renderer);
                m_sdl_renderer = nullptr;
            }

            // 3. 销毁窗口（如果由适配器拥有）
            //    m_window 是 sdl2::window*，其析构函数负责：
            //    - 销毁 event_dispatcher
            //    - 销毁 SDL_Renderer（如果由 sdl2::window 创建）
            //    - 销毁 SDL_Window
            //    - 调用 TTF_Quit / IMG_Quit / SDL_Quit
            if (m_owns_window && m_window) {
                delete m_window;
                m_window = nullptr;
            }

            m_initialized = false;
        }

        void begin_frame() override {
            if (m_ui_context) {
                m_ui_context->begin_frame();
            }
        }

        void end_frame() override {
            if (m_ui_context) {
                m_ui_context->end_frame();
            }
        }

        void render_ui() override {
            if (m_ui_context) {
                m_ui_context->present();
            }
        }

        void on_resize(int width, int height) override {
            if (m_ui_context) {
                m_ui_context->set_size(width, height);
            }
        }

        void process_events() {
            if (m_window) {
                m_window->process_events();
            }
        }

        bool should_close() const {
            if (m_ui_context) {
                return m_ui_context->should_close();
            }
            return false;
        }

        SDL_Renderer* get_sdl_renderer() const {
            return m_sdl_renderer;
        }

        sdl2::event_dispatcher* get_event_dispatcher() const {
            return m_window ? m_window->get_event_dispatcher() : nullptr;
        }

    private:
        SDL_Renderer* m_sdl_renderer = nullptr;
        bool m_owns_renderer = false;

        void setup_event_forwarding() {
            if (!m_window || !m_ui_context) {
                return;
            }

            auto* dispatcher = m_window->get_event_dispatcher();
            if (!dispatcher) {
                return;
            }

            dispatcher->on_window_resize([this](win::window_resize_event& event) {
                this->on_resize(event.get_width(), event.get_height());
                ui_event ui_evt = ui_event::window_resize(event.get_width(), event.get_height(),
                    SDL_GetWindowID(m_window->get_window()));
                this->notify_event(ui_evt);
            });

            dispatcher->on_mouse_motion([this](win::mouse_motion_event& event) {
                ui_event ui_evt = ui_event::mouse_move(
                    static_cast<int>(event.get_x()),
                    static_cast<int>(event.get_y()),
                    SDL_GetWindowID(m_window->get_window())
                );
                this->notify_event(ui_evt);
            });

            dispatcher->on_mouse_button_down([this](win::mouse_button_down_event& event) {
                ui_mouse_button btn = convert_mouse_button(event.get_button());
                ui_event ui_evt = ui_event::mouse_down(
                    static_cast<int>(event.get_x()),
                    static_cast<int>(event.get_y()),
                    static_cast<int>(btn),
                    SDL_GetWindowID(m_window->get_window())
                );
                this->notify_event(ui_evt);
            });

            dispatcher->on_mouse_button_up([this](win::mouse_button_up_event& event) {
                ui_mouse_button btn = convert_mouse_button(event.get_button());
                ui_event ui_evt = ui_event::mouse_up(
                    static_cast<int>(event.get_x()),
                    static_cast<int>(event.get_y()),
                    static_cast<int>(btn),
                    SDL_GetWindowID(m_window->get_window())
                );
                this->notify_event(ui_evt);
            });

            dispatcher->on_mouse_wheel([this](win::mouse_wheel_event& event) {
                ui_event ui_evt = ui_event::mouse_wheel(
                    0, 0,
                    static_cast<int>(event.get_wheel_x()),
                    static_cast<int>(event.get_wheel_y()),
                    SDL_GetWindowID(m_window->get_window())
                );
                this->notify_event(ui_evt);
            });

            dispatcher->on_key_down([this](win::key_down_event& event) {
                ui_key_code key = convert_key_code(event.get_keycode());
                ui_event ui_evt = ui_event::key_down(key, event.is_repeat(),
                    SDL_GetWindowID(m_window->get_window()));
                this->notify_event(ui_evt);
            });

            dispatcher->on_key_up([this](win::key_up_event& event) {
                ui_key_code key = convert_key_code(event.get_keycode());
                ui_event ui_evt = ui_event::key_up(key,
                    SDL_GetWindowID(m_window->get_window()));
                this->notify_event(ui_evt);
            });

            dispatcher->on_text_input([this](win::text_input_event& event) {
                ui_event ui_evt = ui_event::text_input(event.get_text(),
                    SDL_GetWindowID(m_window->get_window()));
                this->notify_event(ui_evt);
            });

            dispatcher->on_window_close([this]([[maybe_unused]] win::window_close_event& event) {
                ui_event ui_evt = ui_event::window_close(
                    SDL_GetWindowID(m_window->get_window()));
                this->notify_event(ui_evt);
            });
        }

        static ui_mouse_button convert_mouse_button(win::mouse_button btn) {
            switch (btn) {
                case win::mouse_button::left: return ui_mouse_button::left;
                case win::mouse_button::middle: return ui_mouse_button::middle;
                case win::mouse_button::right: return ui_mouse_button::right;
                case win::mouse_button::x1: return ui_mouse_button::x1;
                case win::mouse_button::x2: return ui_mouse_button::x2;
                default: return ui_mouse_button::left;
            }
        }

        static ui_key_code convert_key_code(int keycode) {
            switch (keycode) {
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
    };

    inline std::unique_ptr<sdl2_window_adapter> create_sdl2_adapter(sdl2::window* window, bool owns_window = false) {
        return std::make_unique<sdl2_window_adapter>(window, owns_window);
    }

}
