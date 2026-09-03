#pragma once

// 定义 SDL_MAIN_HANDLED 防止 SDL2 重定义 main()，在 Linux 上会导致崩溃
#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif

#include "../../core/ui_context.h"
#include "sdl2_device.h"
#include "sdl2_renderer.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <unordered_map>
#include <vector>

namespace ui {

    class sdl2_context : public ui_context {
    public:
        sdl2_context() = default;

        ~sdl2_context() override {
            shutdown();
        }

        bool initialize(const ui_config& config) override {
            if (m_initialized) {
                return true;
            }

            m_config = config;

            if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
                throw ui_error("SDL_Init failed: " + std::string(SDL_GetError()));
            }

            if (IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG) == 0) {
                SDL_Quit();
                throw ui_error("IMG_Init failed: " + std::string(IMG_GetError()));
            }

            if (TTF_Init() != 0) {
                IMG_Quit();
                SDL_Quit();
                throw ui_error("TTF_Init failed: " + std::string(TTF_GetError()));
            }

            Uint32 flags = SDL_WINDOW_SHOWN;
            if (config.resizable) {
                flags |= SDL_WINDOW_RESIZABLE;
            }
            if (config.high_dpi) {
                flags |= SDL_WINDOW_ALLOW_HIGHDPI;
            }
            if (config.borderless) {
                flags |= SDL_WINDOW_BORDERLESS;
            }
            if (config.fullscreen) {
                flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            }
            if (config.always_on_top) {
                flags |= SDL_WINDOW_ALWAYS_ON_TOP;
            }

            int win_x = (config.x == -1) ? SDL_WINDOWPOS_CENTERED : config.x;
            int win_y = (config.y == -1) ? SDL_WINDOWPOS_CENTERED : config.y;

            m_window = SDL_CreateWindow(
                config.title.c_str(),
                win_x, win_y,
                config.width,
                config.height,
                flags
            );

            if (!m_window) {
                TTF_Quit();
                IMG_Quit();
                SDL_Quit();
                throw ui_error("SDL_CreateWindow failed: " + std::string(SDL_GetError()));
            }

            Uint32 renderer_flags = SDL_RENDERER_ACCELERATED;
            if (config.vsync) {
                renderer_flags |= SDL_RENDERER_PRESENTVSYNC;
            }

            m_renderer = SDL_CreateRenderer(m_window, -1, renderer_flags);
            if (!m_renderer) {
                SDL_DestroyWindow(m_window);
                m_window = nullptr;
                TTF_Quit();
                IMG_Quit();
                SDL_Quit();
                throw ui_error("SDL_CreateRenderer failed: " + std::string(SDL_GetError()));
            }

            // W2 修复：SDL_CreateRenderer 成功后显式标记本上下文拥有该渲染器。
            // 此前重初始化（init→shutdown→init 循环）后 m_owns_renderer 未恢复为 true，
            // 导致 shutdown 时不再销毁重建的渲染器，造成 renderer 句柄泄漏。
            m_owns_renderer = true;
            m_device = std::make_unique<sdl2_device>(m_renderer);

            // Phase 1: 应用额外窗口属性
            if (config.min_width > 0 || config.min_height > 0) {
                SDL_SetWindowMinimumSize(m_window,
                    config.min_width > 0 ? config.min_width : 0,
                    config.min_height > 0 ? config.min_height : 0);
            }
            if (config.max_width > 0 || config.max_height > 0) {
                SDL_SetWindowMaximumSize(m_window,
                    config.max_width > 0 ? config.max_width : 0,
                    config.max_height > 0 ? config.max_height : 0);
            }
            if (config.opacity < 1.0f) {
                SDL_SetWindowOpacity(m_window, config.opacity);
            }

            m_start_time = std::chrono::high_resolution_clock::now();
            m_last_frame_time = m_start_time;
            m_initialized = true;
            m_owns_window = true;

            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            m_device.reset();

            // 仅当本上下文自建渲染器时才销毁它；若渲染器来自宿主窗口
            //（initialize_from_native 共享 renderer），由宿主 sdl2::window 负责释放，
            // 避免同一渲染器被重复 DestroyRenderer 导致二次释放/堆损坏崩溃。
            if (m_renderer && m_owns_renderer) {
                SDL_DestroyRenderer(m_renderer);
                m_renderer = nullptr;
            }

            if (m_window && m_owns_window) {
                SDL_DestroyWindow(m_window);
                m_window = nullptr;
            }

            if (m_owns_window) {
                TTF_Quit();
                IMG_Quit();
                SDL_Quit();
            }

            m_initialized = false;
            m_owns_window = false;
            m_owns_renderer = false;
        }

        bool is_initialized() const override {
            return m_initialized;
        }

        bool initialize_from_native(void* window_handle, void* context_handle) override {
            if (m_initialized) {
                return true;
            }

            if (!window_handle) {
                return false;
            }

            m_owns_window = false;
            m_window = static_cast<SDL_Window*>(window_handle);
            
            if (context_handle) {
                // 复用宿主窗口已创建的渲染器：本上下文不拥有它，析构时不得销毁
                //（避免与宿主 sdl2::window 析构时对该渲染器的销毁发生二次释放）。
                m_renderer = static_cast<SDL_Renderer*>(context_handle);
                m_owns_renderer = false;
            } else {
                m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED);
                m_owns_renderer = true;
                if (!m_renderer) {
                    m_window = nullptr;
                    return false;
                }
            }

            int width, height;
            SDL_GetWindowSize(m_window, &width, &height);
            m_config.width = width;
            m_config.height = height;
            m_config.title = "External Window";

            m_device = std::make_unique<sdl2_device>(m_renderer);

            m_start_time = std::chrono::high_resolution_clock::now();
            m_last_frame_time = m_start_time;
            m_initialized = true;

            return true;
        }

        bool owns_window() const override {
            return m_owns_window;
        }

        void begin_frame() override {
            if (!m_initialized) {
                return;
            }

            auto now = std::chrono::high_resolution_clock::now();
            m_frame_time = std::chrono::duration<float, std::milli>(now - m_last_frame_time).count();
            m_last_frame_time = now;

            SDL_SetRenderDrawColor(m_renderer, 
                m_clear_color.r, m_clear_color.g, m_clear_color.b, m_clear_color.a);
            SDL_RenderClear(m_renderer);

            if (m_device && m_device->get_renderer()) {
                m_device->get_renderer()->reset_stats();
            }
        }

        void end_frame() override {
            if (!m_initialized) {
                return;
            }

            if (m_device && m_device->get_renderer()) {
                m_device->get_renderer()->flush();
            }
        }

        void present() override {
            if (!m_initialized) {
                return;
            }
            SDL_RenderPresent(m_renderer);
        }

        ui_device* get_device() override {
            return m_device.get();
        }

        ui_renderer* get_renderer() override {
            return m_device ? m_device->get_renderer() : nullptr;
        }

        int get_width() const override {
            if (m_window) {
                int w = 0;
                SDL_GetWindowSize(m_window, &w, nullptr);
                return w;
            }
            return m_config.width;
        }

        int get_height() const override {
            if (m_window) {
                int h = 0;
                SDL_GetWindowSize(m_window, nullptr, &h);
                return h;
            }
            return m_config.height;
        }

        float get_scale_factor() const override {
            if (m_window && m_renderer) {
                int w_window = 0, h_window = 0;
                int w_output = 0, h_output = 0;
                SDL_GetWindowSize(m_window, &w_window, &h_window);
                SDL_GetRendererOutputSize(m_renderer, &w_output, &h_output);
                return static_cast<float>(w_output) / static_cast<float>(w_window);
            }
            return 1.0f;
        }

        const std::string& get_title() const override {
            return m_config.title;
        }

        void set_title(const std::string& title) override {
            m_config.title = title;
            if (m_window) {
                SDL_SetWindowTitle(m_window, title.c_str());
            }
        }

        void set_size(int width, int height) override {
            m_config.width = width;
            m_config.height = height;
            if (m_window) {
                SDL_SetWindowSize(m_window, width, height);
            }
        }

        void set_vsync(bool enabled) override {
            m_config.vsync = enabled;
        }

        bool should_close() const override {
            return m_should_close;
        }

        void process_events() override {
            if (!m_initialized) {
                return;
            }

            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                handle_sdl_event(event);
            }
        }

        void add_event_listener(ui_event_type type, ui_event_handler handler) override {
            m_event_handlers[type] = std::move(handler);
        }

        void remove_event_listener(ui_event_type type) override {
            m_event_handlers.erase(type);
        }

        ui_backend_type get_backend_type() const override {
            return ui_backend_type::sdl2;
        }

        float get_frame_time() const override {
            return m_frame_time;
        }

        float get_fps() const override {
            return m_frame_time > 0 ? 1000.0f / m_frame_time : 0.0f;
        }

        float get_total_time() const override {
            auto now = std::chrono::high_resolution_clock::now();
            return std::chrono::duration<float>(now - m_start_time).count();
        }

        const ui_config& get_config() const override {
            return m_config;
        }

        void set_clear_color(const color& c) override {
            m_clear_color = c;
        }

        color get_clear_color() const override {
            return m_clear_color;
        }

        // ===== Phase 1 新增：窗口属性 =====
        void set_position(int x, int y) override {
            if (x == -1) x = SDL_WINDOWPOS_CENTERED;
            if (y == -1) y = SDL_WINDOWPOS_CENTERED;
            SDL_SetWindowPosition(m_window, x, y);
        }

        void get_position(int& x, int& y) const override {
            SDL_GetWindowPosition(m_window, &x, &y);
        }

        void set_min_size(int w, int h) override {
            SDL_SetWindowMinimumSize(m_window, w, h);
        }

        void set_max_size(int w, int h) override {
            SDL_SetWindowMaximumSize(m_window, w, h);
        }

        void set_fullscreen(bool enable) override {
            SDL_SetWindowFullscreen(m_window,
                enable ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        }

        void set_opacity(float opacity) override {
            SDL_SetWindowOpacity(m_window, std::clamp(opacity, 0.0f, 1.0f));
        }

        float get_opacity() const override {
            float opacity = 1.0f;
            SDL_GetWindowOpacity(m_window, &opacity);
            return opacity;
        }

        void set_always_on_top(bool enable) override {
            // SDL2 不支持运行时切换 always_on_top，需要重建窗口
            // 此处仅记录状态
            m_always_on_top = enable;
        }

        void set_borderless(bool enable) override {
            // SDL2 不支持动态切换 borderless，需要重建窗口。
            // W1 修复：仅当 window 与 renderer 均由本上下文自建（m_owns_window &&
            // m_owns_renderer 同时为 true）时才可就地重建；若句柄来自宿主窗口
            //（initialize_from_native 复用宿主 window/renderer），就地重建会释放
            // 宿主资源，随后宿主再次释放即导致二次释放/悬垂崩溃，故拒绝重建、
            // 仅记录警告并保持既有状态不变，任何情况下都不触碰宿主持有的句柄。
            if (!(m_owns_window && m_owns_renderer)) {
                std::fprintf(stderr,
                    "[WARN] sdl2_context::set_borderless 拒绝重建：窗口/渲染器由宿主持有"
                    "（owns_window=%d owns_renderer=%d），不释放或重建任何宿主资源\n",
                    static_cast<int>(m_owns_window), static_cast<int>(m_owns_renderer));
                return;
            }

            std::string title = SDL_GetWindowTitle(m_window);
            int x, y, w, h;
            SDL_GetWindowPosition(m_window, &x, &y);
            SDL_GetWindowSize(m_window, &w, &h);
            Uint32 flags = SDL_GetWindowFlags(m_window);
            if (enable)
                flags |= SDL_WINDOW_BORDERLESS;
            else
                flags &= ~SDL_WINDOW_BORDERLESS;

            // 先释放旧 device（内部持有旧 renderer 引用）
            m_device.reset();
            SDL_DestroyRenderer(m_renderer);
            SDL_DestroyWindow(m_window);

            m_window = SDL_CreateWindow(title.c_str(), x, y, w, h, flags);
            m_renderer = SDL_CreateRenderer(m_window, -1, SDL_RENDERER_ACCELERATED);

            // 重建 device 并绑定新 renderer
            m_device = std::make_unique<sdl2_device>(m_renderer);
        }

        void minimize() override {
            if (m_window) {
                SDL_MinimizeWindow(m_window);
            }
        }

        uint32_t get_native_window_id() const override {
            return SDL_GetWindowID(m_window);
        }

        SDL_Window* get_sdl_window() const { return m_window; }
        SDL_Renderer* get_sdl_renderer() const { return m_renderer; }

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

        // 将 SDL 按键修饰符映射为 ui_key_mod 标志位
        static int convert_sdl_modifiers(uint16_t sdl_mod) {
            int mod = 0;
            if (sdl_mod & KMOD_SHIFT) mod |= static_cast<int>(ui_key_mod::shift);
            if (sdl_mod & KMOD_CTRL)  mod |= static_cast<int>(ui_key_mod::ctrl);
            if (sdl_mod & KMOD_ALT)   mod |= static_cast<int>(ui_key_mod::alt);
            if (sdl_mod & KMOD_CAPS)  mod |= static_cast<int>(ui_key_mod::caps_lock);
            if (sdl_mod & KMOD_NUM)   mod |= static_cast<int>(ui_key_mod::num_lock);
            return mod;
        }

    private:
        bool m_initialized = false;
        bool m_owns_window = true;
        bool m_should_close = false;
        ui_config m_config;
        color m_clear_color = color::from_hex(0x1E1E1E);

        SDL_Window* m_window = nullptr;
        SDL_Renderer* m_renderer = nullptr;
        // 标记渲染器是否由本上下文自建（true）或复用宿主窗口（false）。
        // initialize() 自建渲染器 → 拥有，析构时销毁；initialize_from_native 传入共享
        // renderer → 不拥有，由宿主 sdl2::window 释放，避免二次释放崩溃。
        bool m_owns_renderer = true;
        std::unique_ptr<sdl2_device> m_device;
        bool m_always_on_top = false;

        std::unordered_map<ui_event_type, ui_event_handler> m_event_handlers;

        std::chrono::high_resolution_clock::time_point m_start_time;
        std::chrono::high_resolution_clock::time_point m_last_frame_time;
        float m_frame_time = 0.0f;

        void handle_sdl_event(const SDL_Event& sdl_event) {
            ui_event ui_evt;

            switch (sdl_event.type) {
                case SDL_QUIT:
                    m_should_close = true;
                    ui_evt = ui_event(ui_event_type::window_close);
                    break;

                case SDL_WINDOWEVENT:
                    if (sdl_event.window.event == SDL_WINDOWEVENT_RESIZED) {
                        ui_evt = ui_event::window_resize(
                            sdl_event.window.data1,
                            sdl_event.window.data2
                        );
                    } else if (sdl_event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        m_should_close = true;
                        ui_evt = ui_event(ui_event_type::window_close);
                    }
                    break;

                case SDL_MOUSEBUTTONDOWN:
                    ui_evt = ui_event::mouse_down(
                        sdl_event.button.x,
                        sdl_event.button.y,
                        sdl_event.button.button
                    );
                    break;

                case SDL_MOUSEBUTTONUP:
                    ui_evt = ui_event::mouse_up(
                        sdl_event.button.x,
                        sdl_event.button.y,
                        sdl_event.button.button
                    );
                    break;

                case SDL_MOUSEMOTION:
                    ui_evt = ui_event::mouse_move(
                        sdl_event.motion.x,
                        sdl_event.motion.y
                    );
                    break;

                case SDL_MOUSEWHEEL:
                    {
                        int mx = 0, my = 0;
                        SDL_GetMouseState(&mx, &my);
                        ui_evt = ui_event::mouse_wheel(
                            mx, my,
                            sdl_event.wheel.x,
                            sdl_event.wheel.y
                        );
                    }
                    break;

                case SDL_KEYDOWN:
                    {
                        ui_key_code key = convert_sdl_keycode(sdl_event.key.keysym.sym);
                        ui_evt = ui_event::key_down(key, sdl_event.key.repeat != 0);
                        auto* kd = ui_evt.key();
                        if (kd) {
                            kd->scan_code = sdl_event.key.keysym.scancode;
                            kd->modifiers = convert_sdl_modifiers(sdl_event.key.keysym.mod);
                        }
                    }
                    break;

                case SDL_KEYUP:
                    {
                        ui_key_code key = convert_sdl_keycode(sdl_event.key.keysym.sym);
                        ui_evt = ui_event::key_up(key);
                        auto* ku = ui_evt.key();
                        if (ku) {
                            ku->scan_code = sdl_event.key.keysym.scancode;
                            ku->modifiers = convert_sdl_modifiers(sdl_event.key.keysym.mod);
                        }
                    }
                    break;

                case SDL_TEXTINPUT:
                    ui_evt = ui_event::text_input(sdl_event.text.text);
                    break;

                default:
                    return;
            }

            dispatch_ui_event(ui_evt);
        }

        void dispatch_ui_event(const ui_event& event) {
            auto it = m_event_handlers.find(event.type);
            if (it != m_event_handlers.end()) {
                it->second(event);
            }
        }
    };

}
