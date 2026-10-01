// motion_compensate_shader.h - 光流运动补偿（前向扭曲）计算着色器（GLSL + HLSL）
//
// 职责：
// - 按光流场对输入帧做双线性重采样：每输出像素一线程，
//   target = coord + flow * time_ratio（flow 取自 flow_field 同坐标处的 vec2）
// - target clamp 到 [0, width-1] × [0, height-1] 后做双线性插值：
//   取 floor(target) 得整数邻域 p0，f = fract(target) 为插值系数，
//   result = mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y)
//
// binding 布局（image2D）：
//   GLSL: [0] = input_frame  (rgba8, readonly)
//         [1] = flow_field   (rg16f, readonly)
//         [2] = output_frame (rgba8, writeonly)
//   HLSL: u0 = input_frame, u1 = flow_field, u2 = output_frame
//
// uniform / cbuffer 约束：
//   GLSL uniform: width, height（int）; time_ratio（float）
//   HLSL cbuffer b0 (WarpParams)：同名 2 int + 1 float
//   【约束】width/height 为帧宽高（像素）；time_ratio ∈ [0,1] 为插值时刻比例；
//   【约束】flow_field 与 output_frame 尺寸须与 width/height 一致
//
// 线程映射：
//   local_size 16×16（HLSL [numthreads(16,16,1)]），
//   每输出像素一个全局 ID，坐标 ≥ width/height 直接返回

#pragma once

namespace CV::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Motion Compensate（GLSL 430）
// binding: [0]=input_frame, [1]=flow_field, [2]=output_frame
// uniform: width, height, time_ratio
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_motion_compensate_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_frame;
layout(rg16f, binding = 1) uniform readonly image2D flow_field;
layout(rgba8, binding = 2) uniform writeonly image2D output_frame;

uniform int width;
uniform int height;
uniform float time_ratio;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    vec2 flow = imageLoad(flow_field, coord).xy;
    vec2 target = vec2(coord) + flow * time_ratio;
    target = clamp(target, vec2(0.0), vec2(width-1, height-1));

    ivec2 p0 = ivec2(floor(target));
    vec2 f = fract(target);

    vec4 c00 = imageLoad(input_frame, clamp(p0, ivec2(0), ivec2(width-1, height-1)));
    vec4 c10 = imageLoad(input_frame, clamp(p0 + ivec2(1, 0), ivec2(0), ivec2(width-1, height-1)));
    vec4 c01 = imageLoad(input_frame, clamp(p0 + ivec2(0, 1), ivec2(0), ivec2(width-1, height-1)));
    vec4 c11 = imageLoad(input_frame, clamp(p0 + ivec2(1, 1), ivec2(0), ivec2(width-1, height-1)));

    vec4 result = mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
    imageStore(output_frame, coord, result);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Motion Compensate（DX12/HLSL）
// 与 k_motion_compensate_glsl 语义一致
// register: u0=input_frame, u1=flow_field, u2=output_frame
// cbuffer b0 (WarpParams)：width, height, time_ratio
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_motion_compensate_hlsl = R"(
RWTexture2D<float4> input_frame : register(u0);
RWTexture2D<float2> flow_field : register(u1);
RWTexture2D<float4> output_frame : register(u2);

cbuffer WarpParams : register(b0) {
    int width;
    int height;
    float time_ratio;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;

    float2 flow = flow_field[coord];
    float2 target = float2(coord) + flow * time_ratio;
    target = clamp(target, float2(0.0, 0.0), float2(width-1, height-1));

    int2 p0 = int2(floor(target));
    float2 f = frac(target);

    float4 c00 = input_frame[clamp(p0, int2(0, 0), int2(width-1, height-1))];
    float4 c10 = input_frame[clamp(p0 + int2(1, 0), int2(0, 0), int2(width-1, height-1))];
    float4 c01 = input_frame[clamp(p0 + int2(0, 1), int2(0, 0), int2(width-1, height-1))];
    float4 c11 = input_frame[clamp(p0 + int2(1, 1), int2(0, 0), int2(width-1, height-1))];

    float4 result = lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
    output_frame[coord] = result;
}
)";

} // namespace CV::gpu::shaders
