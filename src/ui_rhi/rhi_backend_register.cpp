// RHI 后端注册模块
// 此文件负责自动注册 RHI 后端到 UI 后端注册表与 window_manager 适配器工厂
// 链接 mylib_ui_rhi 后自动启用 RHI 后端
// 注意：需要使用 WHOLE_ARCHIVE 链接选项确保静态变量被初始化

#include "UI/Window/backend/backend_registry.h"
#include "UI/Window/backend/rhi/rhi_ui_context.h"
#include "UI/Window/window_manager.h"
#include "UI/Window/adapter/opengl_window_adapter.h"
#include "rhi/sdl2/window.h"

namespace ui {
namespace detail {

class rhi_backend_register {
public:
    rhi_backend_register() {
        ui_backend_registry::instance().register_context_creator(
            ui_backend_type::opengl,
            []() -> std::unique_ptr<ui_context> {
                return std::make_unique<rhi_ui_context>();
            }
        );

        // 注册 OpenGL 无边框窗口适配器工厂：使 window_manager::create_window /
        // declarative::create_frameless_window（render_backend=opengl）可走 GL 后端。
        // platform_window 实为 sdl2::window*（create_window 以 backend_rendering::opengl
        // 创建，自带 GL 上下文属性）。
        window_manager::get().set_platform_adapter_factory(
            ui_backend_type::opengl,
            [](void* platform_window, bool owns_window) -> std::unique_ptr<ui_window_adapter> {
                return create_opengl_adapter(static_cast<sdl2::window*>(platform_window), owns_window);
            });
    }
};

static rhi_backend_register s_rhi_register;

}
}
