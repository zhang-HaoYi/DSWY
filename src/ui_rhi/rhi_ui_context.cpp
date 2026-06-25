#include "../../include/UI/Window/backend/rhi/rhi_ui_context.h"
#include "../../include/rhi/device.h"
#include "../../include/rhi/command_queue.h"

#ifdef _WIN32
    #include <GL/glew.h>
#elif defined(__APPLE__)
    #include <OpenGL/gl3.h>
#else
    #include <GL/gl.h>
#endif

namespace ui {

// present() 实现：提交当前帧到 GPU
// 优先通过 RHI 抽象接口提交（跨后端），无 RHI 设备时降级到 glFlush
void rhi_ui_context::present() {
    auto* dev = rhi::get_active_device();
    if (dev) {
        // 通过 RHI command_buffer 统一提交流程
        auto cmd = dev->create_command_pool()->create_command_buffer();
        cmd->submit_and_wait();
    } else {
        // 降级到传统 OpenGL 提交
        glFlush();
    }
}

} // namespace ui
