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

// 有符号距离场：圆角矩形（内部为负，外部为正，单位 = 像素）
float sdRoundedBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

void main() {
    // 将纹理坐标映射到 [-1, 1] 范围（相对于矩形中心）
    vec2 p = v_tex_coord * 2.0 - 1.0;
    vec2 half_size = u_rect.zw * 0.5;

    // 计算到圆角矩形边缘的距离（像素）
    float dist = sdRoundedBox(p * half_size, half_size, u_radius);

    // 覆盖率：内部(dist<0) ⇒ 1，边界处 1px 反走样后到外部 0。
    // 旧实现写作 1.0 - smoothstep(-1, 0, dist) 的**反面**（直接用 smoothstep），
    // dist<0 落在 smoothstep 下界之外被夹到 0 ⇒ 填充区整体 alpha=0，
    // 只有紧贴边界约 1px 的一圈上屏 —— 这是「圆角填充大面积缺墨」的根因，
    // 曾迫使调用方（property_grid 工具栏、dropdown 弹层）额外用 draw_rect 补底衬。
    float cov_outer = 1.0 - smoothstep(-1.0, 0.0, dist);

    if (u_border_width > 0.0) {
        // 内部填充区（比外轮廓内缩一个边框宽）
        float cov_fill = 1.0 - smoothstep(-1.0, 0.0, dist + u_border_width);
        if (cov_fill > cov_outer) cov_fill = cov_outer;
        // 边框环 = 外轮廓覆盖 − 内部填充覆盖（恒 >= 0）
        float cov_border = cov_outer - cov_fill;

        // fill over border 的直通 alpha 合成（与管线 src_alpha / 1-src_alpha 一致）
        float a_fill   = u_color.a * cov_fill;
        float a_border = u_border_color.a * cov_border;
        float out_a    = a_fill + a_border * (1.0 - a_fill);

        vec3 premul = u_color.rgb * a_fill + u_border_color.rgb * a_border * (1.0 - a_fill);
        vec3 out_rgb = out_a > 0.0 ? premul / out_a : vec3(0.0);

        frag_color = vec4(out_rgb, out_a) * v_color;
    } else {
        // 无边框模式：圆角填充 + 1px 反走样
        frag_color = vec4(u_color.rgb, u_color.a * cov_outer) * v_color;
    }
}
)";

/// RHI 设备路径的组合源码（gl_shader::parse 按 #vertex/#fragment 标记切分）
inline std::string ui_sdf_combined_glsl() {
    return std::string("#vertex\n") + k_ui_sdf_vs_glsl +
           "\n#fragment\n" + k_ui_sdf_fs_glsl;
}

// ═══════════════════════════════════════════════════════════════════════════
// DirectX 12 / HLSL（SM 5.0，原生；VS/PS 共享 b0 根常量块）
// b0 布局（32 位浮点偏移，与 include/rhi/types.h 的统一约定一致）：
//   0..15  u_projection、16..19 u_rect、20 u_radius、21 u_border_width、
//   24..27 u_color、28..31 u_border_color
// 矩阵布局：C++ 侧按列主序（与 OpenGL 一致）上传，HLSL 用默认列主序，
// 不可写 row_major（否则矩阵被转置，圆角矩形/文本在 DX12 下错位或不可见）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_ui_sdf_vs_hlsl = R"(
cbuffer UISDFConstants : register(b0) {
    float4x4 u_projection;
    float4 u_rect;
    float  u_radius;
    float  u_border_width;
    float2 u_pad;
    float4 u_color;
    float4 u_border_color;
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

inline const char* k_ui_sdf_fs_hlsl = R"(
cbuffer UISDFConstants : register(b0) {
    float4x4 u_projection;
    float4 u_rect;
    float  u_radius;
    float  u_border_width;
    float2 u_pad;
    float4 u_color;
    float4 u_border_color;
};

struct PSInput {
    float4 position    : SV_Position;
    float2 tex_coord   : TEXCOORD0;
    float4 color       : COLOR0;
};

float sdRoundedBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + float2(r, r);
    return min(max(q.x, q.y), 0.0) + length(max(q, float2(0.0, 0.0))) - r;
}

float4 main(PSInput input) : SV_Target {
    float2 p = input.tex_coord * 2.0 - 1.0;
    float2 half_size = u_rect.zw * 0.5;
    float dist = sdRoundedBox(p * half_size, half_size, u_radius);
    float cov_outer = 1.0 - smoothstep(-1.0, 0.0, dist);

    if (u_border_width > 0.0) {
        float cov_fill = 1.0 - smoothstep(-1.0, 0.0, dist + u_border_width);
        cov_fill = min(cov_fill, cov_outer);
        float cov_border = cov_outer - cov_fill;

        float a_fill   = u_color.a * cov_fill;
        float a_border = u_border_color.a * cov_border;
        float out_a    = a_fill + a_border * (1.0 - a_fill);

        float3 premul = u_color.rgb * a_fill + u_border_color.rgb * a_border * (1.0 - a_fill);
        float3 out_rgb = out_a > 0.0 ? premul / out_a : float3(0.0, 0.0, 0.0);

        return float4(out_rgb, out_a) * input.color;
    } else {
        return float4(u_color.rgb, u_color.a * cov_outer) * input.color;
    }
}
)";

} // namespace ui::rhi_shaders
