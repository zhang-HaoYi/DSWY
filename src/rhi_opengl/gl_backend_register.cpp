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
#include "rhi/fp16_env.h"
#include "rhi/opengl/glew_init.h"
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

    // 【P6-B R2】安装 GL native fp16 惰性探测钩子（幂等覆盖；探测本体延迟到
    // pick_shader ON 轨首次需要时执行——彼时 GL 上下文已初始化、GLEW 已就绪）。
    // 本轮仅 NV 路径（GL_NV_gpu_shader5；EXT_float16/AMD 本机不可用，后补）。
    // GLEW 未初始化（无 current context，如纯 CPU pick 测试）⇒ 不探测不改缓存，
    // 保持「未探测=不可用」安全方向。
    rhi::gl_native_fp16_probe_hook().store(+[]() -> bool {
        auto& glew_mgr = rhi::opengl::glew_manager::get_instance();
        if (!glew_mgr.is_initialized()) return false;
        const bool ok = glew_mgr.is_extension_supported("GL_NV_gpu_shader5");
        rhi::g_gl_native_fp16_avail.store(ok, std::memory_order_relaxed);
        rhi::g_gl_native_fp16_probed.store(true, std::memory_order_relaxed);
        return ok;
    }, std::memory_order_relaxed);
}

// 兼容旧名称：等价于 register_backend()（历史调用方保留）
void force_register() {
    register_backend();
}

} // namespace opengl
} // namespace rhi
