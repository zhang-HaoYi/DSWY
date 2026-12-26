// ==============================================================================
// test_rhi_graphics_state.cpp —— T4 反哺 RHI 抽象缺口跨后端验收
//
// 覆盖新增抽象接口（include/rhi/types.h、resources.h、device.h、context.h）：
//   · float/vec4/matrix4f uniform 与 uniform location / 编译日志查询
//   · 动态深度/剔除/模板/线宽/点大小状态与拓扑切换
//   · sampler 绑定、附件化 framebuffer、默认渲染目标帧边界
// GL 与 DX12 两后端各自有真用例；Vulkan 本轮暂不实现，仅静态断言接口可编译。
// ==============================================================================

#include <debug/test.hpp>
#include "rhi/types.h"
#include "rhi/resources.h"
#include "rhi/device.h"
#include "rhi/context.h"
#include "rhi/active_device.h"
#include "rhi/backend_registry.h"
#include "rhi/utils/utf8.h"
#include "UI/Window/backend/rhi/rhi_ui_renderer.h"
#include "UI/Window/backend/rhi/rhi_ui_font_impl.h"
#include "UI/Window/render/view_renderer.h"
#include "UI/Window/backend/rhi/shaders/ui_view_shader.h"
#include "UI/Window/render/view_scene_data.h"
#include "UI/Window/render/layer_state.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#ifdef USE_GLFW
#include "rhi/opengl/glew_init.h"
#include "rhi/opengl/gl_device.h"
#include "rhi/opengl/gl_resources.h"
#include "rhi/opengl/gl_shader.h"
#endif

#ifdef _WIN32
#include "rhi/directx12/dx12_backend.h"
#include "rhi/directx12/dx12_command.h"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_pipeline.h"
#include "rhi/directx12/dx12_resources.h"
#include "rhi/directx12/dx12_shader.h"
#endif

namespace {

// 静态契约：所有新增能力均在抽象层呈现（非后端私有扩展）
static_assert(std::is_same<decltype(&rhi::command_buffer::set_graphics_uniform_float),
                           void (rhi::command_buffer::*)(uint32_t, float)>::value,
              "float uniform 必须在 command_buffer 抽象接口呈现");
static_assert(std::is_same<decltype(&rhi::command_buffer::set_graphics_uniform_vec4),
                           void (rhi::command_buffer::*)(uint32_t, const float*)>::value,
              "vec4 uniform 必须在 command_buffer 抽象接口呈现");
static_assert(std::is_same<decltype(&rhi::command_buffer::set_dynamic_graphics_state),
                           void (rhi::command_buffer::*)(const rhi::dynamic_graphics_state&)>::value,
              "动态图形状态必须在 command_buffer 抽象接口呈现");
static_assert(std::is_same<decltype(&rhi::command_buffer::set_primitive_topology),
                           void (rhi::command_buffer::*)(rhi::primitive_topology)>::value,
              "动态拓扑必须在 command_buffer 抽象接口呈现");
static_assert(std::is_same<decltype(&rhi::command_buffer::bind_graphics_sampler),
                           void (rhi::command_buffer::*)(uint32_t, rhi::sampler*)>::value,
              "采样器绑定必须在 command_buffer 抽象接口呈现");
static_assert(std::is_same<decltype(&rhi::shader::get_uniform_location),
                           int (rhi::shader::*)(const std::string&) const>::value,
              "uniform location 查询必须在 shader 抽象接口呈现");
static_assert(std::is_same<decltype(&rhi::shader::get_compile_log),
                           std::string (rhi::shader::*)() const>::value,
              "编译日志查询必须在 shader 抽象接口呈现");
static_assert(std::is_same<decltype(&rhi::device::get_uniform_location),
                           int (rhi::device::*)(const rhi::shader&, const std::string&) const>::value,
              "device 必须提供 uniform location 查询");
static_assert(std::is_same<decltype(static_cast<std::unique_ptr<rhi::framebuffer>(rhi::device::*)(
                               rhi::render_pass*, rhi::extents2d, const rhi::framebuffer_create_info&)>(
                               &rhi::device::create_framebuffer)),
                           std::unique_ptr<rhi::framebuffer> (rhi::device::*)(
                               rhi::render_pass*, rhi::extents2d, const rhi::framebuffer_create_info&)>::value,
              "附件化 framebuffer 必须在 device 抽象接口呈现");

rhi::graphics_pipeline_create_info make_test_pipeline_info(rhi::primitive_topology topo) {
    rhi::graphics_pipeline_create_info info;
    info.name = "rhi_graphics_state_test";
    info.input_assembly.topology = topo;
    info.vertex_input.bindings.push_back({0, 3 * sizeof(float), false});
    info.vertex_input.attributes.push_back({0, 0, rhi::vertex_format::float32x3, 0});
    info.depth_stencil.depth_test_enable = false;
    info.depth_stencil.depth_write_enable = false;
    info.rasterization.cull_mode_ = rhi::cull_mode::none;
    rhi::color_blend_attachment_state blend;
    blend.blend_enable = true;
    info.color_blend.attachments.push_back(blend);
    info.rendering.color_attachment_formats.push_back(rhi::texture_format::r8g8b8a8_unorm);
    return info;
}

} // namespace

DEBUG_TEST(rhi_graphics_state, abstraction_contract) {
    rhi::dynamic_graphics_state state;
    DEBUG_EXPECT_TRUE(state.empty());
    state.depth_stencil = rhi::depth_stencil_state{};
    state.cull_mode_ = rhi::cull_mode::back;
    state.line_width = 2.0f;
    state.point_size = 3.5f;
    DEBUG_EXPECT_FALSE(state.empty());

    rhi::framebuffer_create_info fb;
    DEBUG_EXPECT_TRUE(fb.color_attachments.empty());
    DEBUG_EXPECT_TRUE(fb.depth_stencil_attachment.tex == nullptr);
    DEBUG_EXPECT_EQ(rhi::k_graphics_root_constant_param, 0u);
    DEBUG_EXPECT_GE(rhi::k_graphics_root_constant_float_capacity, 36u);
}

#ifdef USE_GLFW

namespace {

class gl_state_fixture : public debug::test::test_fixture {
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
        if (!ready_) {
            std::cout << "[rhi_graphics_state_gl] " << name << " 无 GL 上下文，真空跑\n";
            return false;
        }
        return true;
    }

    std::unique_ptr<rhi::opengl::gl_context> context_;
    std::unique_ptr<rhi::device> device_;
    bool ready_ = false;
};

const char* k_gl_test_vs = R"(
#version 460 core
layout(location = 0) in vec3 a_pos;
uniform mat4 u_projection;
uniform vec4 u_tint;
uniform float u_scale;
out vec4 v_col;
void main() {
    gl_Position = u_projection * vec4(a_pos, 1.0);
    gl_PointSize = u_scale;
    v_col = u_tint;
}
)";

const char* k_gl_test_fs = R"(
#version 460 core
in vec4 v_col;
out vec4 frag_color;
void main() { frag_color = v_col; }
)";

} // namespace

DEBUG_TEST_F(gl_state_fixture, gl_uniform_and_shader_queries) {
    if (!require("gl_uniform_and_shader_queries")) return;
    auto sh = device_->create_shader(
        std::string("#vertex\n") + k_gl_test_vs + "\n#fragment\n" + k_gl_test_fs, "main");
    DEBUG_ASSERT_TRUE(sh != nullptr);
    const int loc_mat = device_->get_uniform_location(*sh, "u_projection");
    const int loc_vec = device_->get_uniform_location(*sh, "u_tint");
    const int loc_flt = device_->get_uniform_location(*sh, "u_scale");
    DEBUG_EXPECT_GE(loc_mat, 0);
    DEBUG_EXPECT_GE(loc_vec, 0);
    DEBUG_EXPECT_GE(loc_flt, 0);
    DEBUG_EXPECT_EQ(device_->get_uniform_location(*sh, "u_not_exist"), -1);
    DEBUG_EXPECT_TRUE(device_->get_shader_compile_log(*sh).empty());

    auto pool = device_->create_command_pool();
    auto cmd = pool->create_command_buffer();
    auto layout = device_->create_pipeline_layout();
    auto rp = device_->create_render_pass(rhi::render_pass_create_info{});
    auto pipe = device_->create_graphics_pipeline(
        make_test_pipeline_info(rhi::primitive_topology::triangle_list),
        sh.get(), nullptr, layout.get(), rp.get());
    DEBUG_ASSERT_TRUE(pipe != nullptr);

    cmd->begin();
    cmd->bind_graphics_pipeline(pipe.get(), layout.get());
    float mat[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const float vec[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    cmd->set_graphics_uniform_matrix4f(static_cast<uint32_t>(loc_mat), mat);
    cmd->set_graphics_uniform_vec4(static_cast<uint32_t>(loc_vec), vec);
    cmd->set_graphics_uniform_float(static_cast<uint32_t>(loc_flt), 3.5f);
    cmd->end();

    auto* gl_sh = static_cast<rhi::opengl::gl_shader*>(sh.get());
    GLfloat got_vec[4] = {};
    GLfloat got_flt = 0.0f;
    glGetUniformfv(gl_sh->get_gl_program(), loc_vec, got_vec);
    glGetUniformfv(gl_sh->get_gl_program(), loc_flt, &got_flt);
    for (int i = 0; i < 4; ++i) DEBUG_EXPECT_FLOAT_EQ(got_vec[i], vec[i], 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(got_flt, 3.5f, 0.001f);

    // 编译失败时抛 rhi_error 并留存可读日志
    bool threw = false;
    try {
        device_->create_shader("#vertex\n#version 460 core\nthis is not glsl", "main");
    } catch (const rhi::rhi_error&) {
        threw = true;
    }
    DEBUG_EXPECT_TRUE(threw);
}

DEBUG_TEST_F(gl_state_fixture, gl_dynamic_state_topology_sampler_framebuffer) {
    if (!require("gl_dynamic_state_topology_sampler_framebuffer")) return;
    auto sh = device_->create_shader(
        std::string("#vertex\n") + k_gl_test_vs + "\n#fragment\n" + k_gl_test_fs, "main");
    auto layout = device_->create_pipeline_layout();
    auto rp = device_->create_render_pass(rhi::render_pass_create_info{});
    auto pipe = device_->create_graphics_pipeline(
        make_test_pipeline_info(rhi::primitive_topology::triangle_list),
        sh.get(), nullptr, layout.get(), rp.get());
    auto pool = device_->create_command_pool();
    auto cmd = pool->create_command_buffer();

    rhi::dynamic_graphics_state state;
    state.depth_stencil = rhi::depth_stencil_state{};
    state.depth_stencil->depth_test_enable = true;
    state.depth_stencil->depth_write_enable = false;
    state.depth_stencil->depth_compare_op = rhi::compare_op::greater;
    state.cull_mode_ = rhi::cull_mode::back;
    state.line_width = 2.5f;
    state.point_size = 4.0f;

    // 线宽/点大小受硬件 ALIASED_*_RANGE 限制（核心配置常仅允许 1.0），
    // 按实测上限夹紧后断言动态状态真实落盘
    GLfloat line_range[2] = {1.0f, 1.0f};
    GLfloat point_range[2] = {1.0f, 1.0f};
    glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, line_range);
    glGetFloatv(GL_ALIASED_POINT_SIZE_RANGE, point_range);
    float want_line = (std::min)(2.5f, line_range[1]);
    glLineWidth(want_line);
    if (glGetError() != GL_NO_ERROR) {
        // 部分驱动报告的 ALIASED_LINE_WIDTH_RANGE 宽于实际可接受值，回落 1.0
        want_line = 1.0f;
    }
    const float want_point = (std::min)(4.0f, point_range[1]);
    state.line_width = want_line;
    state.point_size = want_point;

    cmd->begin();
    cmd->bind_graphics_pipeline(pipe.get(), layout.get());
    cmd->set_dynamic_graphics_state(state);
    cmd->set_primitive_topology(rhi::primitive_topology::line_list);
    auto sampler = device_->create_sampler(rhi::filter_mode::nearest, rhi::filter_mode::nearest,
                                           rhi::address_mode::clamp_to_edge,
                                           rhi::address_mode::clamp_to_edge,
                                           rhi::address_mode::clamp_to_edge);
    cmd->bind_graphics_sampler(0, sampler.get());

    // 动态状态在命令段内生效（段末 GL 后端归还 scissor/深度态，故在 end 前断言）
    DEBUG_EXPECT_TRUE(glIsEnabled(GL_DEPTH_TEST));
    GLboolean depth_mask = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
    DEBUG_EXPECT_EQ(int(depth_mask), 0);
    GLint depth_func = 0;
    glGetIntegerv(GL_DEPTH_FUNC, &depth_func);
    DEBUG_EXPECT_EQ(depth_func, static_cast<GLint>(GL_GREATER));
    GLint cull = 0;
    glGetIntegerv(GL_CULL_FACE_MODE, &cull);
    DEBUG_EXPECT_EQ(cull, static_cast<GLint>(GL_BACK));
    GLfloat line_w = 0.0f, point_s = 0.0f;
    glGetFloatv(GL_LINE_WIDTH, &line_w);
    glGetFloatv(GL_POINT_SIZE, &point_s);
    DEBUG_EXPECT_FLOAT_EQ(line_w, want_line, 0.001f);
    DEBUG_EXPECT_FLOAT_EQ(point_s, want_point, 0.001f);
    GLint sampler_binding = 0;
    glGetIntegerv(GL_SAMPLER_BINDING, &sampler_binding);
    DEBUG_EXPECT_NE(sampler_binding, 0);
    cmd->end();
    DEBUG_EXPECT_EQ(int(glIsEnabled(GL_SCISSOR_TEST)), 0);
    GLboolean restored_mask = GL_FALSE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &restored_mask);
    DEBUG_EXPECT_EQ(int(restored_mask), 1);

    // 附件化 framebuffer：按抽象 create_info 挂颜色纹理并走 begin_render_pass 绑定
    auto color = device_->create_texture(rhi::texture_type::texture_2d,
                                         rhi::texture_format::r8g8b8a8_unorm,
                                         rhi::extents3d{32, 32, 1}, 1, 1,
                                         rhi::texture_usage::color_attachment |
                                         rhi::texture_usage::sampled);
    rhi::framebuffer_create_info fb_info;
    fb_info.color_attachments.push_back({color.get(), 0, 0});
    auto fb = device_->create_framebuffer(rp.get(), rhi::extents2d{32, 32}, fb_info);
    DEBUG_ASSERT_TRUE(fb != nullptr);
    auto* gl_fb = static_cast<rhi::opengl::gl_framebuffer*>(fb.get());
    gl_fb->bind();
    DEBUG_EXPECT_EQ(static_cast<int>(glCheckFramebufferStatus(GL_FRAMEBUFFER)),
                    static_cast<int>(GL_FRAMEBUFFER_COMPLETE));
    rhi::opengl::gl_framebuffer::unbind();

    cmd->begin();
    cmd->begin_render_pass(*rp, *fb);
    GLint bound_fbo = -1;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound_fbo);
    DEBUG_EXPECT_EQ(static_cast<GLuint>(bound_fbo), gl_fb->get_fbo());
    cmd->end_render_pass();
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound_fbo);
    DEBUG_EXPECT_EQ(bound_fbo, 0);
    cmd->end();
    DEBUG_EXPECT_TRUE(cmd->take_last_error().empty());
}

#endif // USE_GLFW

#ifdef _WIN32

namespace rhi { namespace directx12 { void force_register(); } }

class dx12_state_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        try {
            rhi::directx12::force_register();
            context_ = rhi::context_factory::create(rhi::backend_type::directx12);
            if (context_ && context_->initialize()) {
                auto dev = context_->get_device();
                device_.reset(dev.release());
                ready_ = device_ != nullptr;
            }
        } catch (const std::exception& e) {
            std::cout << "[rhi_graphics_state_dx12] 初始化异常: " << e.what() << "\n";
            ready_ = false;
        }
    }

    void tear_down() override {
        device_.reset();
        context_.reset();
        ready_ = false;
    }

    bool require(const char* name) {
        if (!ready_) {
            std::cout << "[rhi_graphics_state_dx12] " << name << " 无 DX12 设备，真空跑\n";
            return false;
        }
        return true;
    }

    std::unique_ptr<rhi::context> context_;
    std::unique_ptr<rhi::device> device_;
    bool ready_ = false;
};

const char* k_dx12_state_vs = R"(
cbuffer TestConstants : register(b0) {
    row_major float4x4 u_projection;
    float4 u_tint;
    float u_scale;
    float3 u_pad;
};
struct VSInput { float3 a_pos : POSITION0; };
struct PSInput { float4 position : SV_Position; };
PSInput main(VSInput input) {
    PSInput o;
    o.position = mul(u_projection, float4(input.a_pos, 1.0));
    return o;
}
)";

const char* k_dx12_state_ps = R"(
cbuffer TestConstants : register(b0) {
    row_major float4x4 u_projection;
    float4 u_tint;
    float u_scale;
    float3 u_pad;
};
float4 main() : SV_Target { return u_tint; }
)";

DEBUG_TEST_F(dx12_state_fixture, dx12_uniform_and_dynamic_state) {
    if (!require("dx12_uniform_and_dynamic_state")) return;
    auto vs = device_->create_shader(k_dx12_state_vs, "main");
    auto ps = device_->create_shader(k_dx12_state_ps, "main");
    DEBUG_ASSERT_TRUE(vs != nullptr && ps != nullptr);
    const int loc_tint = device_->get_uniform_location(*vs, "u_tint");
    const int loc_scale = device_->get_uniform_location(*vs, "u_scale");
    DEBUG_EXPECT_EQ(loc_tint, 16);
    DEBUG_EXPECT_EQ(loc_scale, 20);
    DEBUG_EXPECT_EQ(device_->get_uniform_location(*vs, "u_missing"), -1);
    DEBUG_EXPECT_TRUE(device_->get_shader_compile_log(*vs).empty());

    auto layout = device_->create_pipeline_layout();
    auto rp = device_->create_render_pass(rhi::render_pass_create_info{});
    auto pipe = device_->create_graphics_pipeline(
        make_test_pipeline_info(rhi::primitive_topology::triangle_list),
        vs.get(), ps.get(), layout.get(), rp.get());
    DEBUG_ASSERT_TRUE(pipe != nullptr);

    auto* dx_pipe = static_cast<rhi::directx12::dx12_graphics_pipeline*>(pipe.get());
    rhi::dynamic_graphics_state state;
    state.depth_stencil = rhi::depth_stencil_state{};
    state.depth_stencil->depth_test_enable = true;
    auto* pso_base = dx_pipe->get_pipeline_state();
    auto* pso_depth = dx_pipe->get_pipeline_state_for(state);
    DEBUG_EXPECT_TRUE(pso_base != nullptr);
    DEBUG_EXPECT_TRUE(pso_depth != nullptr);
    DEBUG_EXPECT_NE(static_cast<const void*>(pso_base), static_cast<const void*>(pso_depth));
    DEBUG_EXPECT_EQ(static_cast<const void*>(pso_depth),
                    static_cast<const void*>(dx_pipe->get_pipeline_state_for(state)));

    auto pool = device_->create_command_pool();
    auto cmd = pool->create_command_buffer();
    auto sampler = device_->create_sampler(rhi::filter_mode::linear, rhi::filter_mode::linear,
                                           rhi::address_mode::clamp_to_edge,
                                           rhi::address_mode::clamp_to_edge,
                                           rhi::address_mode::clamp_to_edge);
    DEBUG_ASSERT_TRUE(sampler != nullptr);
    cmd->begin();
    cmd->bind_graphics_pipeline(pipe.get(), layout.get());
    float mat[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const float vec[4] = {0.1f, 0.2f, 0.3f, 1.0f};
    cmd->set_graphics_uniform_matrix4f(0, mat);
    cmd->set_graphics_uniform_vec4(static_cast<uint32_t>(loc_tint), vec);
    cmd->set_graphics_uniform_float(static_cast<uint32_t>(loc_scale), 2.5f);
    cmd->set_primitive_topology(rhi::primitive_topology::line_list);
    cmd->set_dynamic_graphics_state(state);
    cmd->bind_graphics_sampler(0, sampler.get());
    cmd->end();
    DEBUG_EXPECT_TRUE(cmd->submit_and_wait());

    // 附件化 framebuffer
    auto color = device_->create_texture(rhi::texture_type::texture_2d,
                                         rhi::texture_format::r8g8b8a8_unorm,
                                         rhi::extents3d{32, 32, 1}, 1, 1,
                                         rhi::texture_usage::color_attachment |
                                         rhi::texture_usage::sampled);
    rhi::framebuffer_create_info fb_info;
    fb_info.color_attachments.push_back({color.get(), 0, 0});
    auto fb = device_->create_framebuffer(rp.get(), rhi::extents2d{32, 32}, fb_info);
    DEBUG_ASSERT_TRUE(fb != nullptr);
    auto* dx_fb = static_cast<rhi::directx12::dx12_framebuffer*>(fb.get());
    DEBUG_EXPECT_EQ(dx_fb->color_attachment_count(), 1u);
    DEBUG_EXPECT_TRUE(dx_fb->has_attachments());

    // 编译失败时保留 D3DCompile 错误日志
    bool threw = false;
    try {
        device_->create_shader("this is not hlsl", "main");
    } catch (const rhi::rhi_error& e) {
        threw = true;
        DEBUG_EXPECT_TRUE(std::string(e.what()).find("编译失败") != std::string::npos);
    }
    DEBUG_EXPECT_TRUE(threw);
}


// DX12 后端经统一 RHI 路径完成 UI 主批 / SDF 圆角 / SDF 文本 / 3D 图层录制提交
DEBUG_TEST_F(dx12_state_fixture, dx12_ui_rhi_draw_path) {
    if (!require("dx12_ui_rhi_draw_path")) return;
    rhi::set_active_device(device_.get());
    {
        ui::rhi_ui_renderer r;
        DEBUG_EXPECT_TRUE(r.initialize(320, 200, device_.get()));
        DEBUG_EXPECT_TRUE(r.rhi_output_ready());
        r.begin_frame();
        r.draw_rect(ui::rect(10, 10, 100, 40), ui::color::from_hex(0x336699u),
                    ui::color::from_hex(0x4A5763u), 1);
        r.draw_rounded_rect(ui::rect(20, 60, 93, 26), 6,
                            ui::color::from_hex(0x2B3540u), ui::color::from_hex(0x4A5763u), 1);
        r.draw_text("RHI", ui::point(10, 100), nullptr, ui::color::white());
        r.push_scissor(ui::rect(0, 0, 160, 120));
        r.draw_line(ui::point(10, 10), ui::point(90, 90), ui::color::from_hex(0xFF0000u), 2);
        r.pop_scissor();
        r.end_frame();
        DEBUG_EXPECT_GE(r.get_draw_call_count(), 3u);
        r.shutdown();
    }
    {
        ui::render::view_renderer vr;
        DEBUG_EXPECT_TRUE(vr.init());
        DEBUG_EXPECT_TRUE(vr.ready());
        ui::render::view_scene_data d;
        d.grid_extent = 2.0f;
        d.grid_step = 1.0f;
        d.robot.position = {0, 0, 0};
        ui::render::layer_state ls;
        float mvp[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        vr.render(d, ls, mvp);
        vr.destroy();
        DEBUG_EXPECT_FALSE(vr.ready());
    }
    rhi::set_active_device(nullptr);
}

#endif // _WIN32

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}