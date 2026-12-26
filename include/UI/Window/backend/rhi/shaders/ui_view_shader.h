// ui_view_shader.h —— 3D 视图图层 RHI 着色器（GL GLSL / DX12 HLSL 单一真源）
//
// 顶点输入：a_pos(vec3, location 0) + a_col(vec4, location 1)
// uniform：u_mvp(mat4)、u_point(float)，经 rhi::command_buffer 统一设置。
// 拓扑由 set_primitive_topology / 按拓扑预建 PSO 决定（三角/线/点）。

#pragma once

#include <string>

namespace ui::rhi_shaders {

inline std::string ui_view_combined_glsl() {
    return std::string("#vertex\n") + R"(
#version 460 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_col;
uniform mat4 u_mvp;
uniform float u_point;
out vec4 v_col;
void main() {
    gl_Position = u_mvp * vec4(a_pos, 1.0);
    gl_PointSize = u_point;
    v_col = a_col;
}
)" + "\n#fragment\n" + R"(
#version 460 core
in vec4 v_col;
out vec4 frag_color;
void main() { frag_color = v_col; }
)";
}

inline const char* k_ui_view_vs_hlsl = R"(
cbuffer UIViewConstants : register(b0) {
    // 列主序（与 C++ 侧列主序 mvp 及 GLSL 约定一致），不可写 row_major
    float4x4 u_mvp;
    float u_point;
    float3 u_pad;
};
struct VSInput {
    float3 a_pos : POSITION0;
    float4 a_col : COLOR0;
};
struct PSInput {
    float4 position : SV_Position;
    float4 color    : COLOR0;
};
PSInput main(VSInput input) {
    PSInput o;
    o.position = mul(u_mvp, float4(input.a_pos, 1.0));
    o.color = input.a_col;
    return o;
}
)";

inline const char* k_ui_view_fs_hlsl = R"(
struct PSInput {
    float4 position : SV_Position;
    float4 color    : COLOR0;
};
float4 main(PSInput input) : SV_Target { return input.color; }
)";

} // namespace ui::rhi_shaders
