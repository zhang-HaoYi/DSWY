// OpenGL 后端显式注册模块
// 此文件提供 rhi::opengl::register_backend() 纯函数，将 OpenGL 后端工厂
// 登记到 RHI 后端注册表。
//
// 设计（显式注册，唯一入口 force_register_all / instance() 首用防御）：
// - 不再定义静态自动注册实例：静态对象可能被链接器剥离（已知事故），
//   且"启动即注册"与"先调用后可用"语义冲突。
// - 注册由调用方显式触发；符号引用本身把本 TU 拉进最终链接，
//   不依赖 WHOLE_ARCHIVE、不依赖静态初始化顺序。
// - 幂等：backend_registry::register_backend 为 emplace，重复调用无副作用。

#include "rhi/backend_registry.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/opengl/gl_device.h"

namespace rhi {
namespace opengl {

// 显式注册 OpenGL 后端到 RHI 后端注册表（幂等，可任意次序重复调用）
void register_backend() {
    backend_registry::instance().register_backend(
        backend_type::opengl,
        []() -> std::unique_ptr<context> {
            return std::make_unique<gl_context>();
        }
    );
}

// 兼容旧名称：等价于 register_backend()（历史调用方保留）
void force_register() {
    register_backend();
}

} // namespace opengl
} // namespace rhi
