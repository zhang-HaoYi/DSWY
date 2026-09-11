// ui_sdf_shader.h - UI SDF 圆角矩形着色器（有符号距离场）
//
// 职责：
// - 程序化绘制圆角矩形（填充 + 可选边框），无需纹理
// - 顶点输入：a_position(vec2) + a_tex_coord(vec2) + a_color(vec4, UNORM)
// - uniform：u_projection(mat4)、u_rect(vec4: x,y,w,h)、u_radius(float)、
//           u_color(vec4)、u_border_width(float)、u_border_color(vec4)
//
// 存储约定见 ui_main_shader.h 头部注释。

#pragma once

#include <string>

namespace ui::rhi_shaders {

// ═══════════════════════════════════════════════════════════════════════════
// OpenGL / GLSL 460 core
// ═══════════════════════════════════════════════════════════════════════════
// 与主批渲染共用同一顶点阶段
inline const char* k_ui_sdf_vs_glsl = R"(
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

inline const char* k_ui_sdf_fs_glsl = R"(
#version 460 core
in vec2 v_tex_coord;
in vec4 v_color;

uniform vec4 u_rect;        // x, y, width, height
uniform float u_radius;     // 圆角半径
uniform vec4 u_color;       // 填充颜色
uniform float u_border_width;
uniform vec4 u_border_color;
out vec4 frag_color;

// 有符号距离场：圆角矩形
float sdRoundedBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

void main() {
    // 将纹理坐标映射到 [-1, 1] 范围（相对于矩形中心）
    vec2 p = v_tex_coord * 2.0 - 1.0;
    vec2 half_size = u_rect.zw * 0.5;

    // 计算到圆角矩形边缘的距离
    float dist = sdRoundedBox(p * half_size, half_size, u_radius);

    if (u_border_width > 0.0) {
        // 带边框模式：外部 = 边框色，内部 = 填充色
        float inner_dist = dist + u_border_width;
        float border_factor = smoothstep(-1.0, 0.0, dist);
        float fill_factor = smoothstep(-1.0, 0.0, inner_dist);

        vec4 final_color = mix(u_border_color, u_color, fill_factor);
        final_color.a *= border_factor;
        frag_color = final_color * v_color;
    } else {
        // 无边框模式：简单抗锯齿
        float alpha = 1.0 - smoothstep(-1.0, 0.0, dist);
        frag_color = vec4(u_color.rgb, u_color.a * alpha) * v_color;
    }
}
)";

/// RHI 设备路径的组合源码（gl_shader::parse 按 #vertex/#fragment 标记切分）
inline std::string ui_sdf_combined_glsl() {
    return std::string("#vertex\n") + k_ui_sdf_vs_glsl +
           "\n#fragment\n" + k_ui_sdf_fs_glsl;
}

// ═══════════════════════════════════════════════════════════════════════════
// DirectX 12 / HLSL（SM 5.0，原生）
// b0 与 GLSL uniform 一一对应；border_width>0 走边框分支
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_ui_sdf_vs_hlsl = R"(
cbuffer UISDFVS : register(b0) {
    row_major float4x4 u_projection;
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

PSInput VSMain(VSInput input) {
    PSInput output;
    output.position  = mul(u_projection, float4(input.position, 0.0, 1.0));
    output.tex_coord = input.tex_coord;
    output.color     = input.color;
    return output;
}
)";

inline const char* k_ui_sdf_fs_hlsl = R"(
cbuffer UISDFFS : register(b0) {
    float4 u_rect;          // x, y, width, height
    float  u_radius;        // 圆角半径
    float  u_border_width;
    float  u_pad0;
    float4 u_color;         // 填充颜色
    float4 u_border_color;
};

struct PSInput {
    float4 position    : SV_Position;
    float2 tex_coord   : TEXCOORD0;
    float4 color       : COLOR0;
};

// 有符号距离场：圆角矩形
float sdRoundedBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + float2(r, r);
    return min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0, 0.0))) - r;
}

float4 PSMain(PSInput input) : SV_Target {
    float2 p = input.tex_coord * 2.0 - 1.0;
    float2 half_size = u_rect.zw * 0.5;
    float dist = sdRoundedBox(p * half_size, half_size, u_radius);

    if (u_border_width > 0.0) {
        float inner_dist = dist + u_border_width;
        float border_factor = smoothstep(-1.0, 0.0, dist);
        float fill_factor = smoothstep(-1.0, 0.0, inner_dist);
        float4 final_color = lerp(u_border_color, u_color, fill_factor);
        final_color.a *= border_factor;
        return final_color * input.color;
    } else {
        float alpha = 1.0 - smoothstep(-1.0, 0.0, dist);
        return float4(u_color.rgb, u_color.a * alpha) * input.color;
    }
}
)";

} // namespace ui::rhi_shaders
