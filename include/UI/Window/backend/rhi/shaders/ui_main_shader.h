// ui_main_shader.h - UI 主批渲染着色器（纹理 + 顶点色）
//
// 职责：
// - 承载所有「图元批」（矩形 / 纹理四边形 / 字形图集）的统一渲染
// - 顶点输入：a_position(vec2) + a_tex_coord(vec2) + a_color(vec4, UNORM)
// - uniform：u_projection(mat4, 屏幕→NDC)、u_texture(sampler2D)
// - 输出：frag_color = v_color * texture(u_texture, uv)
//
// 存储约定（仿 include/AI/neural_network/gpu/shaders）：
// - 每个阶段一个 inline const char* 常量，单一真源
// - RHI 组合源码由 *_combined_glsl() 现场拼接，以 #vertex / #fragment 标记切分
//   （rhi::opengl::gl_shader::parse_shader_code 依赖该标记，旧的 #ifdef _FRAGMENT
//    守卫不会被解析，属历史缺陷，此处一并修正）
// - HLSL 变体（DX12 原生）见本文件末尾，待 DX 攻坚阶段接入

#pragma once

#include <string>

namespace ui::rhi_shaders {

// ═══════════════════════════════════════════════════════════════════════════
// OpenGL / GLSL 460 core
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_ui_main_vs_glsl = R"(
#version 460 core
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec2 a_tex_coord;
layout(location = 2) in vec4 a_color;

uniform mat4 u_projection;

out vec2 v_tex_coord;
out vec4 v_color;

void main() {
    gl_Position = u_projection * vec4(a_position, 0.0, 1.0);
    v_tex_coord = a_tex_coord;
    v_color = a_color;
}
)";

inline const char* k_ui_main_fs_glsl = R"(
#version 460 core
in vec2 v_tex_coord;
in vec4 v_color;

uniform sampler2D u_texture;

out vec4 frag_color;

void main() {
    vec4 tex_color = texture(u_texture, v_tex_coord);
    frag_color = v_color * tex_color;
}
)";

/// RHI 设备路径的组合源码（gl_shader::parse 按 #vertex/#fragment 标记切分）
inline std::string ui_main_combined_glsl() {
    return std::string("#vertex\n") + k_ui_main_vs_glsl +
           "\n#fragment\n" + k_ui_main_fs_glsl;
}

// ═══════════════════════════════════════════════════════════════════════════
// DirectX 12 / HLSL（SM 5.0，原生，不经 GLSL→HLSL 翻译器）
// 与 GLSL 变体保持同一顶点布局与 uniform 语义：
//   VSInput  : position : POSITION0 / tex_coord : TEXCOORD0 / color : COLOR0
//   cbuffer  : b0 = u_projection（行主序 mat4，与 GL 端 m_projection 一致）
//   t0       : u_texture
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_ui_main_vs_hlsl = R"(
cbuffer UIMainVS : register(b0) {
    // 列主序（HLSL 默认）：C++ 端 m_projection 按 OpenGL 约定以列主序存储，
    // 平移在 m[12..15]。HLSL column_major 以相同方式解读 float[16]，
    // mul(M, v) 即 M * v，与 GLSL 语义一致。
    float4x4 u_projection;
};

struct VSInput {
    float2 position  : POSITION0;
    float2 tex_coord : TEXCOORD0;
    float4 color     : COLOR0;
};

struct PSInput {
    float4 position    : SV_Position;
    float2 tex_coord   : TEXCOORD0;
    float4 color       : COLOR0;
};

PSInput main(VSInput input) {
    PSInput output;
    output.position  = mul(u_projection, float4(input.position, 0.0, 1.0));
    output.tex_coord = input.tex_coord;
    output.color     = input.color;
    return output;
}
)";

inline const char* k_ui_main_fs_hlsl = R"(
Texture2D    u_texture : register(t0);
SamplerState u_sampler : register(s0);

struct PSInput {
    float4 position    : SV_Position;
    float2 tex_coord   : TEXCOORD0;
    float4 color       : COLOR0;
};

float4 main(PSInput input) : SV_Target {
    float4 tex_color = u_texture.Sample(u_sampler, input.tex_coord);
    return input.color * tex_color;
}
)";

} // namespace ui::rhi_shaders
