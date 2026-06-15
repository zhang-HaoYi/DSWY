#pragma once

#include "sdl2_context.h"
#include "sdl2_device.h"
#include "sdl2_renderer.h"
#include "sdl2_texture.h"
#include "sdl2_font.h"
#include "../backend_registry.h"

namespace ui {

    namespace detail {
        static bool s_sdl2_backend_registered = false;

        struct sdl2_backend_register {
            sdl2_backend_register() {
                if (!s_sdl2_backend_registered) {
                    ui_backend_registry::instance().register_backend(
                        ui_backend_type::sdl2,
                        []() -> std::unique_ptr<ui_context> {
                            return std::make_unique<sdl2_context>();
                        },
                        []() -> std::unique_ptr<ui_device> {
                            throw ui_error("sdl2_device requires SDL_Renderer, use sdl2_context instead");
                        }
                    );
                    s_sdl2_backend_registered = true;
                }
            }
        };

        static sdl2_backend_register s_sdl2_register_instance;
    }

    inline bool is_sdl2_backend_registered() {
        return detail::s_sdl2_backend_registered;
    }

    inline std::unique_ptr<sdl2_context> create_sdl2_context() {
        return std::make_unique<sdl2_context>();
    }

}
