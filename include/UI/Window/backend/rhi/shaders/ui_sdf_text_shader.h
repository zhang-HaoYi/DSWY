// ui_sdf_text_shader.h - UI SDF 文本着色器（字形图集采样）
//
// 职责：
// - 对 SDF 字形图集做距离场反走样，渲染文本
// - 顶点阶段复用 ui_sdf_shader.h 的 k_ui_sdf_vs_glsl（同一顶点布局）
// - uniform：u_texture(sampler2D)、u_sdf_scale(float)
//
// 存储约定见 ui_main_shader.h 头部注释。

#pragma once

#include <string>
#include "ui_sdf_shader.h"   // 复用顶点阶段 k_ui_sdf_vs_glsl / k_ui_sdf_vs_hlsl

namespace ui::rhi_shaders {

// ═══════════════════════════════════════════════════════════════════════════
// OpenGL / GLSL 460 core（片段阶段；顶点复用 k_ui_sdf_vs_glsl）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_ui_sdf_text_fs_glsl = R"(
#version 460 core
in vec2 v_tex_coord;
in vec4 v_color;

uniform sampler2D u_texture;
uniform vec4 u_color;
uniform float u_sdf_scale;  // SDF 缩放因子（控制清晰度/粗细）

out vec4 frag_color;

void main() {
    float dist = texture(u_texture, v_tex_coord).a;
    // SDF 渲染：0.5 为边缘，通过 scale 控制粗细
    float alpha = smoothstep(0.5 - u_sdf_scale, 0.5 + u_sdf_scale, dist);
    frag_color = vec4(u_color.rgb, u_color.a * alpha) * v_color;
}
)";

/// RHI 设备路径的组合源码（顶点复用 SDF 圆角矩形，按 #vertex/#fragment 标记切分）
inline std::string ui_sdf_text_combined_glsl() {
    return std::string("#vertex\n") + k_ui_sdf_vs_glsl +
           "\n#fragment\n" + k_ui_sdf_text_fs_glsl;
}

// ═══════════════════════════════════════════════════════════════════════════
// DirectX 12 / HLSL（SM 5.0，原生；顶点复用 k_ui_sdf_vs_hlsl）
// b0 布局：0..15 u_projection、16..19 u_color、20 u_sdf_scale
// 矩阵布局：列主序（与 C++ 上传及 OpenGL 约定一致），不可写 row_major。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_ui_sdf_text_vs_hlsl = R"(
cbuffer UISDFTextConstants : register(b0) {
    float4x4 u_projection;
    float4 u_color;
    float  u_sdf_scale;
    float3 u_pad;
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

inline const char* k_ui_sdf_text_fs_hlsl = R"(
Texture2D    u_texture : register(t0);
SamplerState u_sampler : register(s0);

cbuffer UISDFTextConstants : register(b0) {
    float4x4 u_projection;
    float4 u_color;
    float  u_sdf_scale;
    float3 u_pad;
};

struct PSInput {
    float4 position    : SV_Position;
    float2 tex_coord   : TEXCOORD0;
    float4 color       : COLOR0;
};

float4 main(PSInput input) : SV_Target {
    float dist = u_texture.Sample(u_sampler, input.tex_coord).a;
    float alpha = smoothstep(0.5 - u_sdf_scale, 0.5 + u_sdf_scale, dist);
    return float4(u_color.rgb, u_color.a * alpha) * input.color;
}
)";

} // namespace ui::rhi_shaders
