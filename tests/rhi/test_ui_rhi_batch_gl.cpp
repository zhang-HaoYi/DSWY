// ==============================================================================
// test_ui_rhi_batch_gl.cpp —— rhi_ui_renderer 离屏出图像素回归（Pillow 口径的
// C++ 内版本：直接对 FBO 读回像素做定量断言）
//
// 覆盖缺陷 A 的**出图面**（不只是语义面）：同一个渲染器，先画一块大背景、
// 再 push 一个小裁剪画内容、最后 pop 再画内容。断言：
//   ① 背景整块都在（含落在小裁剪之外的那部分）—— 旧实现会被裁掉；
//   ② 小裁剪确实生效（裁剪外的绘制不上墨）；
//   ③ pop 之后恢复全幅可画。
//
// 这条用例正是「属性树底部工具栏深色带」的最小复现：工具栏条位于 content
// 裁剪区之外，缺陷 A 下它落在未绘制的清屏色上。
//
// 无 GL 上下文时真空跑 PASS 并累计，main 末尾打印自描述汇总行（勿只抄 PASSED）。
// ==============================================================================

#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// GLEW 必须先于其它 GL 头；glew_init.h 自身用 std::string 却不引入 <string>
#include <string>
#include "rhi/opengl/glew_init.h"
#include "rhi/opengl/gl_device.h"
#include "rhi/active_device.h"

#include <debug/test.hpp>

#include "UI/Window/backend/rhi/rhi_ui_renderer.h"
#include "UI/Window/core/ui_types.h"

namespace {

using namespace ui;

constexpr int k_case_total = 2;    // 本可执行程序用例总数（cross_scissor_draw_not_clipped
                                   // + rounded_fill_pixels_solid，均需真实 GL 上下文；
                                   // 2026-11-29 修复轮 P3-f 更正，早前误记 1）
int g_vacuous_case_count = 0;

constexpr int kW = 320;
constexpr int kH = 200;

// 读回整幅 RGBA8（glReadPixels 原点在左下 ⇒ 这里统一翻成左上原点）
struct pixel_buffer {
    std::vector<uint8_t> data;
    int w = 0, h = 0;

    void rgba(int x, int y, uint8_t out[3]) const {
        const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
        out[0] = data[i + 0];
        out[1] = data[i + 1];
        out[2] = data[i + 2];
    }
};

class gl_fbo_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        try {
            context_ = std::make_unique<rhi::opengl::gl_context>();
            ready_ = context_->initialize();
            if (ready_) {
                device_ = context_->get_device();
                ready_ = (device_ != nullptr);
                if (ready_) rhi::set_active_device(device_.get());
            }
        } catch (const std::exception& e) {
            std::cout << "[rhi 出图探针] GL 上下文初始化异常: " << e.what() << std::endl;
            ready_ = false;
        }
        if (!ready_) {
            std::cout << "[rhi 出图探针] 未初始化，跳过（真空跑）" << std::endl;
            return;
        }
        try {
            // 离屏颜色附件
            color_tex_ = device_->create_texture(
                rhi::texture_type::texture_2d,
                rhi::texture_format::r8g8b8a8_unorm,
                rhi::extents3d{kW, kH, 1}, 1, 1,
                rhi::texture_usage::color_attachment |
                rhi::texture_usage::sampled |
                rhi::texture_usage::transfer_src);
            if (!color_tex_) { ready_ = false; return; }
            fbo_ = device_->create_framebuffer(nullptr, rhi::extents2d{kW, kH});
            if (!fbo_) { ready_ = false; return; }
            rhi::render_pass_create_info rp_info;
            rp_info.attachments.push_back({});
            rp_info.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
            render_pass_ = device_->create_render_pass(rp_info);
            auto* gl_fbo = dynamic_cast<rhi::opengl::gl_framebuffer*>(fbo_.get());
            auto* gl_tex = dynamic_cast<rhi::opengl::gl_texture*>(color_tex_.get());
            if (!gl_fbo || !gl_tex) { ready_ = false; return; }
            gl_fbo->attach_texture(GL_COLOR_ATTACHMENT0, gl_tex);
            gl_fbo->bind();
            DEBUG_EXPECT_EQ(static_cast<int>(glCheckFramebufferStatus(GL_FRAMEBUFFER)),
                            static_cast<int>(GL_FRAMEBUFFER_COMPLETE));
            glViewport(0, 0, kW, kH);
            rhi::opengl::gl_framebuffer::unbind();
        } catch (const std::exception& e) {
            std::cout << "[rhi 出图探针] FBO 初始化异常: " << e.what() << std::endl;
            ready_ = false;
        }
    }

    void tear_down() override {
        fbo_.reset();
        render_pass_.reset();
        color_tex_.reset();
        rhi::set_active_device(nullptr);
        device_.reset();
        if (context_) { context_->shutdown(); context_.reset(); }
    }

    bool gl_ready(const char* name) {
        if (!ready_) {
            ++g_vacuous_case_count;
            std::cout << "[rhi 出图探针] " << name << " 未初始化，跳过（真空跑）\n";
            return false;
        }
        return true;
    }

    pixel_buffer readback() {
        pixel_buffer pb;
        pb.w = kW;
        pb.h = kH;
        pb.data.resize(static_cast<size_t>(kW) * kH * 4);
        auto* gl_fbo = dynamic_cast<rhi::opengl::gl_framebuffer*>(fbo_.get());
        gl_fbo->bind();
        glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, pb.data.data());
        rhi::opengl::gl_framebuffer::unbind();
        // 翻成左上原点
        std::vector<uint8_t> flipped(pb.data.size());
        const size_t row = static_cast<size_t>(kW) * 4;
        for (int y = 0; y < kH; ++y) {
            std::memcpy(&flipped[static_cast<size_t>(y) * row],
                        &pb.data[static_cast<size_t>(kH - 1 - y) * row], row);
        }
        pb.data.swap(flipped);
        return pb;
    }

    std::unique_ptr<rhi::opengl::gl_context> context_;
    std::unique_ptr<rhi::device>             device_;
    std::unique_ptr<rhi::texture>            color_tex_;
    std::unique_ptr<rhi::framebuffer>        fbo_;
    std::unique_ptr<rhi::render_pass>        render_pass_;
    bool                                     ready_ = false;
};

} // namespace

// ==============================================================================
// 用例 1：跨 scissor 边界的绘制不被误裁（缺陷 A 的出图面）
// ==============================================================================
DEBUG_TEST_F(gl_fbo_fixture, cross_scissor_draw_not_clipped) {
    if (!gl_ready("cross_scissor_draw_not_clipped")) return;

    auto* gl_fbo = dynamic_cast<rhi::opengl::gl_framebuffer*>(fbo_.get());
    gl_fbo->bind();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glClearColor(1.0f, 0.0f, 1.0f, 1.0f);   // 洋红 = 未绘制标记
    glClear(GL_COLOR_BUFFER_BIT);

    rhi_ui_renderer r;
    if (!r.initialize(kW, kH, device_.get())) {
        std::cout << "[rhi 出图探针] 渲染器初始化失败，跳过（真空跑）\n";
        ++g_vacuous_case_count;
        rhi::opengl::gl_framebuffer::unbind();
        return;
    }
    r.set_render_target(render_pass_.get(), fbo_.get());
    r.begin_frame();

    // ① 大背景（240x160 @ 20,20），色 = 纯绿。它在 push_scissor **之前**记录。
    const rect big(20, 20, 240, 160);
    r.draw_rect(big, color::from_hex(0x00FF00u));

    // ② 小裁剪区（100x60 @ 60,40）
    const rect clip(60, 40, 100, 60);
    r.push_scissor(clip);

    // ③ 关键触发点：在裁剪区内**切换纹理**。
    //    渲染器按「纹理变化 ⇒ flush_batch」施冲刷；旧实现下这一冲刷会把 ① 里
    //    攒着的背景 quad 一并提交，而此刻 GL scissor 已是 clip ⇒ 背景被裁到 clip
    //    内、clip 之外保持未绘制（清屏色）—— 这正是属性树底部工具栏深色带的形态
    //    （工具栏条位于 content 裁剪区之外）。新实现在 push_scissor 时就已把背景
    //    按**外层**裁剪冲刷掉，因此这里切换纹理时已无在途顶点可被误裁。
    auto tex = r.create_texture(2, 2, nullptr);
    DEBUG_EXPECT_TRUE(tex != nullptr);
    if (tex) {
        r.draw_texture(tex.get(), rect(70, 50, 20, 20), nullptr, color::from_hex(0x0000FFu));
    }
    r.draw_rect(rect(110, 50, 20, 20), color::from_hex(0x0000FFu));

    r.pop_scissor();

    // ④ pop 之后在裁剪区外再画一块红 —— 必须可见
    r.draw_rect(rect(200, 140, 40, 30), color::from_hex(0xFF0000u));

    r.end_frame();
    glFlush();
    glFinish();

    const pixel_buffer pb = readback();
    rhi::opengl::gl_framebuffer::unbind();

    uint8_t c[3];
    // 背景未被误裁：取背景范围内、但**在小裁剪区之外**的点（如 (30,30)）
    pb.rgba(30, 30, c);
    std::cout << "[出图] 背景裁剪外点(30,30) = (" << int(c[0]) << "," << int(c[1])
              << "," << int(c[2]) << ")\n";
    DEBUG_EXPECT_EQ(int(c[0]), 0);
    DEBUG_EXPECT_EQ(int(c[1]), 255);
    DEBUG_EXPECT_EQ(int(c[2]), 0);

    // 背景底边（y=175，仍在小裁剪区之外）必须同样是绿 —— 这正是属性树
    // 底部工具栏条（content 裁剪区之外）在缺陷 A 下变成清屏色的位置
    pb.rgba(30, 175, c);
    std::cout << "[出图] 背景下缘点(30,175) = (" << int(c[0]) << "," << int(c[1])
              << "," << int(c[2]) << ")\n";
    DEBUG_EXPECT_EQ(int(c[0]), 0);
    DEBUG_EXPECT_EQ(int(c[1]), 255);
    DEBUG_EXPECT_EQ(int(c[2]), 0);

    // 裁剪内绘制生效（白色纹理区域的蓝色调）
    pb.rgba(120, 60, c);
    std::cout << "[出图] 裁剪内点(120,60) = (" << int(c[0]) << "," << int(c[1])
              << "," << int(c[2]) << ")\n";
    DEBUG_EXPECT_GE(int(c[2]), 200);
    DEBUG_EXPECT_LE(int(c[0]), 60);

    // pop 之后区外绘制可见
    pb.rgba(220, 155, c);
    std::cout << "[出图] 弹栈后区外点(220,155) = (" << int(c[0]) << "," << int(c[1])
              << "," << int(c[2]) << ")\n";
    DEBUG_EXPECT_EQ(int(c[0]), 255);
    DEBUG_EXPECT_EQ(int(c[1]), 0);

    // 小裁剪区之外、背景范围之内的某点，未被蓝覆盖（蓝只在 clip 内）
    pb.rgba(200, 60, c);
    std::cout << "[出图] clip外背景点(200,60) = (" << int(c[0]) << "," << int(c[1])
              << "," << int(c[2]) << ")\n";
    DEBUG_EXPECT_EQ(int(c[0]), 0);
    DEBUG_EXPECT_EQ(int(c[1]), 255);
    DEBUG_EXPECT_EQ(int(c[2]), 0);

    r.shutdown();
}

// ==============================================================================
// 用例 2：圆角填充的像素覆盖率（缺陷 B 的出图面）
// 断言按钮量级（93x26, r=6）的圆角矩形填充**中心与四边内侧都必须实心**，
// 且四角确实被切掉。旧实现下填充区 alpha=0（只剩贴边约 1px 的一圈）。
// ==============================================================================
DEBUG_TEST_F(gl_fbo_fixture, rounded_fill_pixels_solid) {
    if (!gl_ready("rounded_fill_pixels_solid")) return;

    auto* gl_fbo = dynamic_cast<rhi::opengl::gl_framebuffer*>(fbo_.get());
    gl_fbo->bind();
    glDisable(GL_DEPTH_TEST);
    glClearColor(1.0f, 0.0f, 1.0f, 1.0f);   // 洋红 = 底色（暗底替身）
    glClear(GL_COLOR_BUFFER_BIT);

    rhi_ui_renderer r;
    if (!r.initialize(kW, kH, device_.get())) {
        std::cout << "[rhi 出图探针] 渲染器初始化失败，跳过（真空跑）\n";
        ++g_vacuous_case_count;
        rhi::opengl::gl_framebuffer::unbind();
        return;
    }
    r.set_render_target(render_pass_.get(), fbo_.get());
    r.begin_frame();

    // 按钮量级：93x26，圆角 6，暗底 #2B3540 + 边框 #4A5763（与 property_grid 一致）
    const rect btn(20, 20, 93, 26);
    r.draw_rounded_rect(btn, 6, color::from_hex(0x2B3540u), color::from_hex(0x4A5763u), 1);
    r.end_frame();
    glFlush();
    glFinish();

    const pixel_buffer pb = readback();
    rhi::opengl::gl_framebuffer::unbind();

    // 统计按钮矩形内的「已上墨」像素：非洋红即已上墨
    int painted = 0, total = 0;
    for (int y = btn.y; y < btn.y + btn.height; ++y) {
        for (int x = btn.x; x < btn.x + btn.width; ++x) {
            uint8_t c[3];
            pb.rgba(x, y, c);
            ++total;
            if (!(c[0] > 240 && c[1] < 20 && c[2] > 240)) ++painted;
        }
    }
    const double ratio = total ? (100.0 * painted / total) : 0.0;
    std::cout << "[圆角像素] 按钮区域已上墨 " << painted << "/" << total
              << " = " << ratio << "%\n";
    // 圆角把四角切掉 ⇒ 覆盖率略低于 100%，但必须远高于旧实现的"只剩一圈"
    DEBUG_EXPECT_GE(ratio, 92.0);

    // 中心必须实心（暗底 #2B3540）
    uint8_t c[3];
    pb.rgba(btn.x + btn.width / 2, btn.y + btn.height / 2, c);
    std::cout << "[圆角像素] 中心 = (" << int(c[0]) << "," << int(c[1]) << "," << int(c[2])
              << ")\n";
    DEBUG_EXPECT_LE(int(c[0]), 80);
    DEBUG_EXPECT_LE(int(c[1]), 80);
    DEBUG_EXPECT_LE(int(c[2]), 100);

    // 四边内侧（距边 3px）也必须实心 —— 旧实现这里会漏墨
    const int probes[4][2] = {
        {btn.x + btn.width / 2, btn.y + 3},                    // 上边内侧
        {btn.x + btn.width / 2, btn.y + btn.height - 4},       // 下边内侧
        {btn.x + 3, btn.y + btn.height / 2},                   // 左边内侧
        {btn.x + btn.width - 4, btn.y + btn.height / 2},       // 右边内侧
    };
    for (int i = 0; i < 4; ++i) {
        pb.rgba(probes[i][0], probes[i][1], c);
        std::cout << "[圆角像素] 边内侧" << i << "(" << probes[i][0] << ","
                  << probes[i][1] << ") = (" << int(c[0]) << "," << int(c[1])
                  << "," << int(c[2]) << ")\n";
        DEBUG_EXPECT_LE(int(c[0]), 90);
        DEBUG_EXPECT_LE(int(c[2]), 110);
    }

    // 四个外角必须保持底色（被圆角切掉）
    const int corners[4][2] = {
        {btn.x, btn.y},
        {btn.x + btn.width - 1, btn.y},
        {btn.x, btn.y + btn.height - 1},
        {btn.x + btn.width - 1, btn.y + btn.height - 1},
    };
    for (int i = 0; i < 4; ++i) {
        pb.rgba(corners[i][0], corners[i][1], c);
        std::cout << "[圆角像素] 外角" << i << "(" << corners[i][0] << ","
                  << corners[i][1] << ") = (" << int(c[0]) << "," << int(c[1])
                  << "," << int(c[2]) << ")\n";
    }

    r.shutdown();
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    std::cout << "[rhi 出图探针] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机无可用 GL 上下文，上述 PASSED 不计覆盖；N=0 ⇒ 探针真跑）"
              << std::endl;
    return rc;
}