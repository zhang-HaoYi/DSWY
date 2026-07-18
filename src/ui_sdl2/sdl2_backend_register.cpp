// SDL2 后端注册模块
// 此文件负责自动注册 SDL2 后端到 UI 后端注册表
// 链接 mylib_ui_sdl2 后自动启用 SDL2 后端
// 注意：需要使用 WHOLE_ARCHIVE 链接选项确保静态变量被初始化

#include "UI/Window/backend/backend_registry.h"
#include "UI/Window/backend/sdl2/sdl2_context.h"
#include "UI/Window/backend/sdl2/sdl2_device.h"

namespace ui {
namespace detail {

class sdl2_backend_register {
public:
    sdl2_backend_register() {
        ui_backend_registry::instance().register_backend(
            ui_backend_type::sdl2,
            []() -> std::unique_ptr<ui_context> {
                return std::make_unique<sdl2_context>();
            },
            []() -> std::unique_ptr<ui_device> {
                throw ui_error("sdl2_device requires SDL_Renderer, use sdl2_context instead");
            }
        );
    }
};

static sdl2_backend_register s_sdl2_register;

}
}
