// ==============================================================================
// examples/Robot Control/src/view/image_view_renderer.h —— T5 深度/RGB 单视图 RHI 绘制
//
// 职责：
//   · 走 T4 已落地的 rhi::device / rhi::command_buffer 抽象路径显示深度伪彩与 RGB，
//     不引入任何裸 GL 调用；GL 与 DX12 共用同一套绘制逻辑；
//   · GL 后端使用 #vertex/#fragment 合并 GLSL（gl_shader::parse_shader_code 要求），
//     DX12 使用独立 HLSL VS/FS；着色器创建失败时取 get_shader_compile_log 记录原因
//     而不抛异常，解决 RGB 流着色器创建失败导致的崩溃；
//   · 纹理按帧尺寸惰性创建/重建，上传 RGBA8；UV 与行翻转口径保证图像正立显示。
// ==============================================================================
#pragma once

#include "net/data_bridge.h"
#include "view/view_format.h"

#include <UI/Window/render/view_scene_data.h>
#include <rhi/active_device.h>
#include <rhi/device.h>
#include <rhi/resources.h>

#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <string>
#include <vector>

namespace robot_control {
namespace image_view {

/// GL 合并 GLSL（#vertex / #fragment 标记由 gl_shader::parse_shader_code 识别）
inline std::string combined_glsl() {
    return std::string("#vertex\n") + R"(
#version 460 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
out vec2 v_uv;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    v_uv = a_uv;
}
)" + "\n#fragment\n" + R"(
#version 460 core
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec4 u_tint;
out vec4 frag_color;
void main() {
    frag_color = texture(u_tex, v_uv) * u_tint;
}
)";
}

inline const char* hlsl_vs() {
    return R"(
struct VSInput {
    float2 a_pos : POSITION0;
    float2 a_uv  : TEXCOORD0;
};
struct PSInput {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};
PSInput main(VSInput input) {
    PSInput o;
    o.position = float4(input.a_pos, 0.0, 1.0);
    o.uv = input.a_uv;
    return o;
}
)";
}

inline const char* hlsl_fs() {
    return R"(
cbuffer ViewTint : register(b0) {
    float4 u_tint;
};
Texture2D u_tex : register(t0);
SamplerState u_samp : register(s0);
struct PSInput {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};
float4 main(PSInput input) : SV_Target {
    return u_tex.Sample(u_samp, input.uv) * u_tint;
}
)";
}

class renderer {
public:
    renderer() = default;
    renderer(const renderer&) = delete;
    renderer& operator=(const renderer&) = delete;
    ~renderer() { destroy(); }

    /// 惰性初始化（首次进入中央单视图段，RHI 设备已就绪）
    bool init() {
        if (ready_) return true;
        auto* dev = rhi::get_active_device();
        if (!dev) { last_error_ = "no active RHI device"; return false; }
        try {
            device_ = dev;
            const bool is_dx = dev->get_backend_type() == rhi::backend_type::directx12;
            if (is_dx) {
                vs_ = dev->create_shader(hlsl_vs(), "main");
                fs_ = dev->create_shader(hlsl_fs(), "main");
            } else {
                vs_ = dev->create_shader(combined_glsl(), "main");
            }
            if (!vs_ || (is_dx && !fs_)) {
                last_error_ = "create_shader failed";
                if (vs_) last_error_ += ": " + dev->get_shader_compile_log(*vs_);
                if (fs_) last_error_ += ": " + dev->get_shader_compile_log(*fs_);
                destroy();
                return false;
            }
            // T5 修复轮 P1：按抽象 device::get_uniform_location 查 u_tint 地址；
            // GL 合并 GLSL 从 vs_ 查，DX12 的 ViewTint 常量块在 fs_ 中声明。
            m_tint_location_ = dev->get_uniform_location(*vs_, "u_tint");
            if (m_tint_location_ < 0 && is_dx) m_tint_location_ = dev->get_uniform_location(*fs_, "u_tint");
            if (m_tint_location_ < 0) { last_error_ = "uniform u_tint not found"; destroy(); return false; }

            layout_ = dev->create_pipeline_layout();
            rhi::render_pass_create_info rp;
            rp.attachments.push_back({});
            rp.attachments[0].format = rhi::texture_format::r8g8b8a8_unorm;
            rp.attachments[0].color_load_op = rhi::load_op::load;
            rp.attachments[0].color_store_op = rhi::store_op::store;
            render_pass_ = dev->create_render_pass(rp);

            auto info = make_pipeline_info();
            pipeline_ = dev->create_graphics_pipeline(
                info, vs_.get(), is_dx ? fs_.get() : nullptr,
                layout_.get(), render_pass_.get());

            // 全屏四边形：位置 NDC + UV（UV y 向上，纹理上传时已翻转行序）
            static const float kQuad[24] = {
                -1.0f, -1.0f, 0.0f, 0.0f,
                 1.0f, -1.0f, 1.0f, 0.0f,
                 1.0f,  1.0f, 1.0f, 1.0f,
                -1.0f, -1.0f, 0.0f, 0.0f,
                 1.0f,  1.0f, 1.0f, 1.0f,
                -1.0f,  1.0f, 0.0f, 1.0f,
            };
            vbuf_ = dev->create_buffer(sizeof(kQuad), rhi::buffer_type::vertex,
                                       rhi::buffer_usage::vertex_buffer,
                                       rhi::memory_property::host_visible);
            if (!vbuf_ || !pipeline_ || !layout_ || !render_pass_) {
                last_error_ = "create pipeline or vertex buffer failed";
                destroy();
                return false;
            }
            void* mapped = vbuf_->map();
            if (!mapped) { last_error_ = "map vertex buffer failed"; destroy(); return false; }
            std::memcpy(mapped, kQuad, sizeof(kQuad));
            vbuf_->unmap();

            samp_ = dev->create_sampler(rhi::filter_mode::linear, rhi::filter_mode::linear,
                                        rhi::address_mode::clamp_to_edge,
                                        rhi::address_mode::clamp_to_edge,
                                        rhi::address_mode::clamp_to_edge);
            pool_ = dev->create_command_pool();
            if (!samp_ || !pool_) {
                last_error_ = "create sampler or command pool failed";
                destroy();
                return false;
            }
            cmd_ = pool_->create_command_buffer();
            ready_ = cmd_ != nullptr;
            if (!ready_) last_error_ = "create command buffer failed";
        } catch (const std::exception& e) {
            last_error_ = std::string("RHI init exception: ") + e.what();
            destroy();
            return false;
        } catch (...) {
            last_error_ = "RHI init unknown exception";
            destroy();
            return false;
        }
        return ready_;
    }

    /// 上传 RGB 帧（BGR → RGBA，行序翻转为 GL 纹理底向原点）
    bool upload_rgb(const rgb_view_frame& frame) {
        if (!frame.valid || frame.width <= 0 || frame.height <= 0 ||
            frame.bgr.size() != static_cast<std::size_t>(frame.width) * frame.height * 3) {
            return false;
        }
        std::vector<std::uint8_t> rgba;
        rgba.resize(static_cast<std::size_t>(frame.width) * frame.height * 4);
        const int w = frame.width, h = frame.height;
        for (int y = 0; y < h; ++y) {
            const std::size_t src_row = static_cast<std::size_t>(h - 1 - y) * w * 3;
            const std::size_t dst_row = static_cast<std::size_t>(y) * w * 4;
            for (int x = 0; x < w; ++x) {
                rgba[dst_row + x * 4 + 0] = frame.bgr[src_row + x * 3 + 2];
                rgba[dst_row + x * 4 + 1] = frame.bgr[src_row + x * 3 + 1];
                rgba[dst_row + x * 4 + 2] = frame.bgr[src_row + x * 3 + 0];
                rgba[dst_row + x * 4 + 3] = 255;
            }
        }
        return upload_rgba(frame.width, frame.height, rgba.data());
    }

    /// 上传深度帧（归一化深度 → ui::render::pseudo_color 伪彩）
    bool upload_depth(const depth_view_frame& frame) {
        if (!frame.valid || frame.width <= 0 || frame.height <= 0 ||
            frame.normalized.size() !=
                static_cast<std::size_t>(frame.width) * frame.height) {
            return false;
        }
        std::vector<std::uint8_t> rgba;
        rgba.resize(static_cast<std::size_t>(frame.width) * frame.height * 4);
        const int w = frame.width, h = frame.height;
        for (int y = 0; y < h; ++y) {
            const int sy = h - 1 - y;
            for (int x = 0; x < w; ++x) {
                const float d = frame.normalized[static_cast<std::size_t>(sy) * w + x];
                const ui::render::rgba c = ui::render::pseudo_color(d);
                const std::size_t o = (static_cast<std::size_t>(y) * w + x) * 4;
                rgba[o + 0] = static_cast<std::uint8_t>(c.r * 255.0f);
                rgba[o + 1] = static_cast<std::uint8_t>(c.g * 255.0f);
                rgba[o + 2] = static_cast<std::uint8_t>(c.b * 255.0f);
                rgba[o + 3] = 255;
            }
        }
        return upload_rgba(frame.width, frame.height, rgba.data());
    }

    /// 在中央区绘制当前纹理（窗口坐标，原点左上）
    void draw(int view_x, int view_y, int w, int h, int win_h) {
        if (!ready_ || !texture_ || w <= 0 || h <= 0) return;
        cmd_->begin();
        cmd_->begin_default_render_pass(nullptr, false, false);
        const bool is_dx = device_->get_backend_type() == rhi::backend_type::directx12;
        const float gl_y = is_dx ? static_cast<float>(view_y)
                                 : static_cast<float>(win_h - (view_y + h));
        cmd_->set_viewport(static_cast<float>(view_x), gl_y,
                           static_cast<float>(w), static_cast<float>(h));
        cmd_->set_scissor(view_x, view_y, static_cast<std::uint32_t>(w),
                          static_cast<std::uint32_t>(h));
        cmd_->bind_graphics_pipeline(pipeline_.get(), layout_.get());
        cmd_->bind_vertex_buffer(0, *vbuf_, 0, 4 * sizeof(float));
        cmd_->bind_graphics_texture(0, texture_.get());
        cmd_->bind_graphics_sampler(0, samp_.get());
        const float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        cmd_->set_graphics_uniform_vec4(static_cast<uint32_t>(m_tint_location_), tint);
        cmd_->set_blend_state(false);
        cmd_->draw(6);
        cmd_->end_default_render_pass();
        cmd_->end();
        cmd_->submit_and_wait();
    }

    void destroy() {
        cmd_.reset();
        pool_.reset();
        samp_.reset();
        vbuf_.reset();
        texture_.reset();
        pipeline_.reset();
        render_pass_.reset();
        layout_.reset();
        fs_.reset();
        vs_.reset();
        device_ = nullptr;
        ready_ = false;
        tex_w_ = tex_h_ = 0;
    }

    void abandon() { destroy(); }
    bool ready() const { return ready_; }
    bool has_texture() const { return texture_ != nullptr; }
    int texture_width() const { return tex_w_; }
    int texture_height() const { return tex_h_; }
    const std::string& last_error() const { return last_error_; }

private:
    static rhi::graphics_pipeline_create_info make_pipeline_info() {
        rhi::graphics_pipeline_create_info info;
        info.name = "robot_control_view_texture";
        info.input_assembly.topology = rhi::primitive_topology::triangle_list;
        info.vertex_input.bindings.push_back({0, 4 * sizeof(float), false});
        info.vertex_input.attributes.push_back({0, 0, rhi::vertex_format::float32x2, 0});
        info.vertex_input.attributes.push_back(
            {1, 0, rhi::vertex_format::float32x2, 2 * sizeof(float)});
        info.rasterization.cull_mode_ = rhi::cull_mode::none;
        info.depth_stencil.depth_test_enable = false;
        info.depth_stencil.depth_write_enable = false;
        info.rendering.color_attachment_formats.push_back(
            rhi::texture_format::r8g8b8a8_unorm);
        return info;
    }

    bool upload_rgba(int w, int h, const void* pixels) {
        if (!ready_ || !device_ || !pixels) return false;
        try {
            if (!texture_ || tex_w_ != w || tex_h_ != h) {
                texture_ = device_->create_texture(
                    rhi::texture_type::texture_2d,
                    rhi::texture_format::r8g8b8a8_unorm,
                    rhi::extents3d{static_cast<std::uint32_t>(w),
                                   static_cast<std::uint32_t>(h), 1},
                    1, 1,
                    rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
                if (!texture_) { last_error_ = "create RHI texture failed"; return false; }
                tex_w_ = w;
                tex_h_ = h;
            }
            texture_->upload_data(pixels);
            return true;
        } catch (const std::exception& e) {
            last_error_ = std::string("upload texture exception: ") + e.what();
            return false;
        } catch (...) {
            last_error_ = "upload texture unknown exception";
            return false;
        }
    }

    rhi::device* device_ = nullptr;
    std::unique_ptr<rhi::shader> vs_;
    std::unique_ptr<rhi::shader> fs_;
    std::unique_ptr<rhi::pipeline_layout> layout_;
    std::unique_ptr<rhi::render_pass> render_pass_;
    std::unique_ptr<rhi::graphics_pipeline> pipeline_;
    std::unique_ptr<rhi::buffer> vbuf_;
    std::unique_ptr<rhi::sampler> samp_;
    std::unique_ptr<rhi::texture> texture_;
    std::unique_ptr<rhi::command_pool> pool_;
    std::unique_ptr<rhi::command_buffer> cmd_;
    int tex_w_ = 0, tex_h_ = 0;
    bool ready_ = false;
    int m_tint_location_ = -1;
    std::string last_error_;
};

} // namespace image_view
} // namespace robot_control
