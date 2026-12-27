// ==============================================================================
// rhi_hook_gl.cpp - OpenGL present 前整帧回读（平台专属，#if 门控）
// ==============================================================================
// 参考：include/rhi/opengl/gl_context.h（present / make_current_on_thread）与
// include/rhi/opengl/gl_device.h 的 gl_swapchain_texture::readback_pixels
// （glReadPixels 从当前绑定帧缓冲读 RGBA8）。本 TU 只在开启态且本构建含
// OpenGL 后端时编译，GL SDK 头不进入 rhi::hook 的公共头。
// ==============================================================================

#include "rhi/hook/rhi_hook.h"

#if DSWY_RHI_HOOK_ENABLE && defined(DSWY_RHI_HAS_OPENGL)

#include "rhi/hook/rhi_hook_types.h"
#include "rhi/hook/gl_present_hook.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/opengl/gl_post.h"          // GL 唯一执行线程（post 投递）
#include "rhi/opengl/glew_init.h"        // GL/glew.h（必须在其它 GL 头之前）
#include <vector>

namespace rhi {
namespace hook {

    frame_capture capture_frame_gl(context* ctx, uint64_t frame_number) {
        frame_capture out;
        out.backend = backend_type::opengl;
        out.frame_number = frame_number;
        out.status = capture_status::unsupported;

        auto* gl_ctx = dynamic_cast<opengl::gl_context*>(ctx);
        if (gl_ctx == nullptr || !ctx->is_valid()) {
            return out; // 非 GL 上下文 → 软失败
        }

        // T1 hook 抢权改 post：不再在此线程 make_current_on_thread（那会触发
        // 执行权抢占而抢走执行线程），改为把整段读取投递到唯一执行线程，
        // 上下文已在那里绑定。错误取走 glGetError 与发射同线程（闭包内）。
        // 调用线程阻塞等待，尺寸/像素/状态回填调用线程后组装 frame_capture。
        GLint viewport[4] = { 0, 0, 0, 0 };
        uint32_t width = 0, height = 0;
        bool gl_ok = false;
        std::vector<uint8_t> pixels;
        const bool posted = opengl::gl_post([&] {
            glGetIntegerv(GL_VIEWPORT, viewport);
            width = static_cast<uint32_t>(viewport[2]);
            height = static_cast<uint32_t>(viewport[3]);
            if (width == 0 || height == 0) return;
            const size_t tight_pitch = static_cast<size_t>(width) * 4u; // GL_RGBA8
            std::vector<uint8_t> local(tight_pitch * height);
            glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                         GL_RGBA, GL_UNSIGNED_BYTE, local.data());
            if (glGetError() != GL_NO_ERROR) {
                gl_ok = false;
                return;
            }
            pixels = std::move(local);
            gl_ok = true;
        });
        (void)posted; // 关闭态/无执行线程时 gl_post 仍原地执行；下方按 gl_ok 判定

        if (width == 0 || height == 0) {
            return out; // 无附件 → 0×0 软失败（与旧路径一致）
        }
        if (!gl_ok) {
            out.status = capture_status::failed;
            return out;
        }

        out.pixels = std::move(pixels);
        out.width = width;
        out.height = height;
        out.status = capture_status::ok;
        return out;
    }

    present_hook make_gl_hook() {
        return present_hook(&capture_frame_gl);
    }

} // namespace hook
} // namespace rhi

#endif // DSWY_RHI_HOOK_ENABLE && DSWY_RHI_HAS_OPENGL
