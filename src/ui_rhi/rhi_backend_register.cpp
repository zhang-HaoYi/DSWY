// RHI 后端注册模块
// 此文件负责自动注册 RHI 后端到 UI 后端注册表
// 链接 mylib_ui_rhi 后自动启用 RHI 后端
// 注意：需要使用 WHOLE_ARCHIVE 链接选项确保静态变量被初始化

#include "UI/Window/backend/backend_registry.h"
#include "UI/Window/backend/rhi/rhi_ui_context.h"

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
    }
};

static rhi_backend_register s_rhi_register;

}
}
