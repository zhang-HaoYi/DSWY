// OpenGL 后端注册模块
// 此文件负责自动注册 OpenGL 后端到 RHI 后端注册表

#include "rhi/backend_registry.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/opengl/gl_device.h"

namespace rhi {
namespace opengl {

// 后端自动注册类
// 使用静态初始化在程序启动时自动注册 OpenGL 后端
class gl_backend_register {
public:
    gl_backend_register() {
        backend_registry::instance().register_backend(
            backend_type::opengl,
            []() -> std::unique_ptr<context> {
                return std::make_unique<gl_context>();
            }
        );
    }
};

// 静态实例，程序启动时自动注册
static gl_backend_register s_gl_register;

// 强制链接函数，确保静态注册对象被包含
void force_register() {
    (void)s_gl_register;
}

} // namespace opengl
} // namespace rhi
