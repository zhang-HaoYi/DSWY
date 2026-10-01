// frame_blend_shader.h - 帧加权混合计算着色器（GLSL + HLSL）
//
// 职责：
// - 两帧逐像素加权混合：每输出像素一线程，
//   result = clamp(frame1 * weight1 + frame2 * weight2, 0.0, 1.0)
// - 纯逐像素操作，无邻域采样，两帧坐标一一对应
//
// binding 布局（rgba8 image2D）：
//   GLSL: [0] = frame1        (rgba8, readonly)
//         [1] = frame2        (rgba8, readonly)
//         [2] = output_frame  (rgba8, writeonly)
//   HLSL: u0 = frame1, u1 = frame2, u2 = output_frame
//
// uniform / cbuffer 约束：
//   GLSL uniform: width, height（int）; weight1, weight2（float）
//   HLSL cbuffer b0 (BlendParams)：同名 2 int + 2 float
//   【约束】width/height 为帧宽高（像素）；weight1/weight2 为两帧混合权重，
//   【约束】两输入帧与输出帧尺寸须一致
//
// 线程映射：
//   local_size 16×16（HLSL [numthreads(16,16,1)]），
//   每输出像素一个全局 ID，坐标 ≥ width/height 直接返回

#pragma once

namespace CV::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Frame Blend（GLSL 430）
// binding: [0]=frame1, [1]=frame2, [2]=output_frame
// uniform: width, height, weight1, weight2
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_frame_blend_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D frame1;
layout(rgba8, binding = 1) uniform readonly image2D frame2;
layout(rgba8, binding = 2) uniform writeonly image2D output_frame;

uniform int width;
uniform int height;
uniform float weight1;
uniform float weight2;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    vec4 c1 = imageLoad(frame1, coord);
    vec4 c2 = imageLoad(frame2, coord);
    vec4 result = clamp(c1 * weight1 + c2 * weight2, 0.0, 1.0);
    imageStore(output_frame, coord, result);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Frame Blend（DX12/HLSL）
// 与 k_frame_blend_glsl 语义一致
// register: u0=frame1, u1=frame2, u2=output_frame
// cbuffer b0 (BlendParams)：width, height, weight1, weight2
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_frame_blend_hlsl = R"(
RWTexture2D<float4> frame1 : register(u0);
RWTexture2D<float4> frame2 : register(u1);
RWTexture2D<float4> output_frame : register(u2);

cbuffer BlendParams : register(b0) {
    int width;
    int height;
    float weight1;
    float weight2;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;

    float4 c1 = frame1[coord];
    float4 c2 = frame2[coord];
    float4 result = clamp(c1 * weight1 + c2 * weight2, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
    output_frame[coord] = result;
}
)";

} // namespace CV::gpu::shaders
