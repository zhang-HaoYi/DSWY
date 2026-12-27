// ==============================================================================
// rhi_hook.cpp - rhi::hook 非平台相关实现（统一入口 + 默认钩子安装）
// ==============================================================================
// 方案：docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md
// §6 T2。本 TU 只做「查槽 / 转发 / 软失败」，不含任何后端 SDK 调用；
// 平台抓帧在 rhi_hook_dx12.cpp / rhi_hook_gl.cpp（各自 #if 门控）。
// ==============================================================================

#include "rhi/hook/rhi_hook.h"

#if DSWY_RHI_HOOK_ENABLE

#include "rhi/hook/rhi_hook_types.h"
#include "rhi/hook/dx12_present_hook.h"
#include "rhi/hook/gl_present_hook.h"
#include "rhi/backend_registry.h"
#include "rhi/types.h"

namespace rhi {
namespace hook {

    frame_capture capture_present_frame(context* ctx, uint64_t frame_number) {
        // 默认未安装钩子：软失败，且对现有 present 行为零影响（C16）。
        auto hook_snapshot = get_present_hook();
        if (!hook_snapshot) {
            frame_capture out;
            out.backend = ctx ? ctx->get_backend_type() : backend_type::none;
            out.frame_number = frame_number;
            out.status = capture_status::unsupported;
            return out;
        }
        return (*hook_snapshot)(ctx, frame_number);
    }

    bool install_default_hook(backend_type type) {
        // 依附 backend_registry 纪律：未注册的后端不安装（软失败，槽位不变）。
        if (!backend_registry::instance().is_backend_registered(type)) {
            return false;
        }

        present_hook hook_fn;
        switch (type) {
#if defined(_WIN32) || defined(_WIN64)
            case backend_type::directx12:
                hook_fn = make_dx12_hook();
                break;
#endif
#if defined(DSWY_RHI_HAS_OPENGL)
            case backend_type::opengl:
                hook_fn = make_gl_hook();
                break;
#endif
            default:
                // Vulkan / Metal / WebUI / none：接口预留，软失败，不安装。
                break;
        }

        if (!hook_fn) {
            return false;
        }
        install_present_hook(std::move(hook_fn));
        return true;
    }

} // namespace hook
} // namespace rhi

#endif // DSWY_RHI_HOOK_ENABLE
