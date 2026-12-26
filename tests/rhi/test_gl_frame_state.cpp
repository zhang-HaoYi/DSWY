// ==============================================================================
// test_gl_frame_state.cpp —— T5 修复轮 GL 帧级状态与 uniform location 回归
//
// 钉住两条 T5 回归：
//   1. P0：rhi::opengl::gl_command_buffer::end() 归还 GL_SCISSOR_TEST 与
//      GL_DEPTH_WRITEMASK，set_scissor 不得跨段泄漏，下一帧清屏/3D 深度清屏不被裁剪；
//   2. P1：view_renderer 经抽象 device::get_uniform_location 解析 uniform 地址，
//      不再产生 glProgramUniform1f 的 0x1282 GL_INVALID_OPERATION。
// ==============================================================================

#include <debug/test.hpp>
#include "rhi/active_device.h"
#include "rhi/context.h"
#include "rhi/device.h"
#include "rhi/opengl/glew_init.h"
#include "rhi/opengl/gl_device.h"
#include "UI/Window/render/layer_state.h"
#include "UI/Window/render/view_renderer.h"
#include "UI/Window/render/view_scene_data.h"

#include <memory>

namespace {

class gl_frame_state_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        try {
            context_ = std::make_unique<rhi::opengl::gl_context>();
            if (context_->initialize()) {
                device_ = context_->get_device();
                ready_ = device_ != nullptr;
                if (ready_) rhi::set_active_device(device_.get());
            }
        } catch (const std::exception&) {
            ready_ = false;
        }
    }

    void tear_down() override {
        if (device_) rhi::set_active_device(nullptr);
        device_.reset();
        if (context_) context_->shutdown();
        context_.reset();
        ready_ = false;
    }

    bool require(const char* name) {
        while (glGetError() != GL_NO_ERROR) {}
        if (!ready_) {
            std::cout << "[gl_frame_state] " << name << " 无 GL 上下文，真空跑\n";
            return false;
        }
        return true;
    }

    std::unique_ptr<rhi::opengl::gl_context> context_;
    std::unique_ptr<rhi::device> device_;
    bool ready_ = false;
};

} // namespace

DEBUG_TEST_F(gl_frame_state_fixture, scissor_and_depth_state_restored_on_end) {
    if (!require("scissor_and_depth_state_restored_on_end")) return;
    auto pool = device_->create_command_pool();
    auto cmd = pool->create_command_buffer();
    DEBUG_ASSERT_TRUE(cmd != nullptr);

    cmd->begin();
    cmd->begin_default_render_pass(nullptr, false, false);
    cmd->set_viewport(0.0f, 0.0f, 320.0f, 200.0f);
    cmd->set_scissor(10, 10, 32, 32);
    rhi::dynamic_graphics_state state;
    state.depth_stencil = rhi::depth_stencil_state{};
    state.depth_stencil->depth_test_enable = true;
    state.depth_stencil->depth_write_enable = false;
    cmd->set_dynamic_graphics_state(state);
    cmd->end_default_render_pass();
    cmd->end();
    DEBUG_EXPECT_TRUE(cmd->submit_and_wait());

    DEBUG_EXPECT_EQ(int(glIsEnabled(GL_SCISSOR_TEST)), 0);
    DEBUG_EXPECT_EQ(int(glIsEnabled(GL_DEPTH_TEST)), 0);
    GLboolean depth_mask = GL_FALSE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
    DEBUG_EXPECT_EQ(int(depth_mask), 1);
    DEBUG_EXPECT_EQ(int(glGetError()), int(GL_NO_ERROR));
    DEBUG_EXPECT_TRUE(cmd->take_last_error().empty());
}

DEBUG_TEST_F(gl_frame_state_fixture, depth_clear_not_clipped_by_stale_scissor) {
    if (!require("depth_clear_not_clipped_by_stale_scissor")) return;
    auto pool = device_->create_command_pool();
    auto cmd = pool->create_command_buffer();
    DEBUG_ASSERT_TRUE(cmd != nullptr);

    // 离屏 FBO 带深度附件（隐藏窗口默认 FBO 无深度缓冲，读回会是 0）
    GLuint fbo = 0, color_rb = 0, depth_rb = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenRenderbuffers(1, &color_rb);
    glBindRenderbuffer(GL_RENDERBUFFER, color_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 320, 200);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                              GL_RENDERBUFFER, color_rb);
    glGenRenderbuffers(1, &depth_rb);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 320, 200);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, depth_rb);
    DEBUG_EXPECT_EQ(int(glCheckFramebufferStatus(GL_FRAMEBUFFER)),
                    int(GL_FRAMEBUFFER_COMPLETE));
    glViewport(0, 0, 320, 200);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    // 在左下角 16x16 写非 1.0 深度作为「待清旧深度」标记
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 16, 16);
    const GLfloat old_depth = 0.25f;
    glClearBufferfv(GL_DEPTH, 0, &old_depth);
    glDisable(GL_SCISSOR_TEST);
    DEBUG_EXPECT_EQ(int(glGetError()), int(GL_NO_ERROR));

    // 模拟 UI 段的 scissor + 深度写关闭：段结束后由 GL 后端归还帧级状态
    cmd->begin();
    cmd->set_viewport(0.0f, 0.0f, 320.0f, 200.0f);
    cmd->set_scissor(120, 120, 40, 40);
    rhi::dynamic_graphics_state state;
    state.depth_stencil = rhi::depth_stencil_state{};
    state.depth_stencil->depth_test_enable = false;
    state.depth_stencil->depth_write_enable = false;
    cmd->set_dynamic_graphics_state(state);
    cmd->end();
    DEBUG_EXPECT_TRUE(cmd->submit_and_wait());

    // 下一帧 3D 视图的裸 glClear(GL_DEPTH_BUFFER_BIT) 必须覆盖小矩形以外像素
    glClear(GL_DEPTH_BUFFER_BIT);
    GLfloat depth = 0.0f;
    glReadPixels(4, 4, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &depth);
    DEBUG_EXPECT_FLOAT_EQ(depth, 1.0f, 0.001f);
    DEBUG_EXPECT_EQ(int(glGetError()), int(GL_NO_ERROR));
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteRenderbuffers(1, &color_rb);
    glDeleteRenderbuffers(1, &depth_rb);
    glDeleteFramebuffers(1, &fbo);
}

DEBUG_TEST_F(gl_frame_state_fixture, view_renderer_uniform_locations_no_gl_error) {
    if (!require("view_renderer_uniform_locations_no_gl_error")) return;
    ui::render::view_renderer vr;
    DEBUG_ASSERT_TRUE(vr.init());
    ui::render::view_scene_data d;
    d.grid_extent = 2.0f;
    d.grid_step = 1.0f;
    ui::render::layer_state ls;
    const float mvp[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    while (glGetError() != GL_NO_ERROR) {}
    vr.render(d, ls, mvp);
    DEBUG_EXPECT_EQ(int(glGetError()), int(GL_NO_ERROR));
    vr.destroy();
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
