// ==============================================================================
// rhi_hook_gl.cpp - OpenGL present 前整帧回读（平台专属，#if 门控）
// ==============================================================================
// 参考：include/rhi/opengl/gl_context.h（present / make_current_on_thread）与
// include/rhi/opengl/gl_device.h 的 gl_swapchain_texture::readback_pixels
// （glReadPixels 从当前绑定帧缓冲读 RGBA8）。本 TU 只在开启态且本构建含
// OpenGL 后端时编译，GL SDK 头不进入 rhi::hook 的公共头。
// ==============================================================================

#include "rhi/hook/rhi_hook.h"

#if RHI_HOOK_ENABLE && defined(MYLIB_RHI_HAS_OPENGL)

#include "rhi/hook/rhi_hook_types.h"
#include "rhi/hook/gl_present_hook.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/opengl/glew_init.h"        // GL/glew.h（必须在其它 GL 头之前）
#include "frame_buffer_pool.h"           // runtime MemoryToken + BufferPool 租借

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

        // GL 上下文线程亲和：先在调用线程把它切为当前（不自行 init glew，
        // glew_manager 的初始化由后端 initialize 负责，本层只做 make_current）。
        if (!gl_ctx->make_current_on_thread()) {
            return out;
        }

        // 从 gl_context 关联的窗口取当前帧缓冲尺寸：用 glGetIntegerv 读
        // DRAW_FRAMEBUFFER_BINDING 对应尺寸；无附件时按 0×0 软失败。
        GLint viewport[4] = { 0, 0, 0, 0 };
        glGetIntegerv(GL_VIEWPORT, viewport);
        const uint32_t width = static_cast<uint32_t>(viewport[2]);
        const uint32_t height = static_cast<uint32_t>(viewport[3]);
        if (width == 0 || height == 0) {
            return out;
        }

        const size_t tight_pitch = static_cast<size_t>(width) * 4u; // GL_RGBA8
        detail::frame_buffer_lease lease(tight_pitch * height);
        if (!lease) {
            out.status = capture_status::failed;
            return out;
        }

        glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height),
                     GL_RGBA, GL_UNSIGNED_BYTE, lease.data());
        if (glGetError() != GL_NO_ERROR) {
            out.status = capture_status::failed;
            return out;
        }

        auto* bytes = static_cast<uint8_t*>(lease.data());
        out.pixels.assign(bytes, bytes + tight_pitch * height);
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

#endif // RHI_HOOK_ENABLE && MYLIB_RHI_HAS_OPENGL
