// optical_flow_shader.h - 块匹配光流计算着色器（GLSL + HLSL）
//
// 职责：
// - 全搜索块匹配光流：每输出像素一线程，在 ±search_range 邻域内
//   穷举候选位移 (sx, sy)，取 block_size×block_size 窗口 RGB 三通道
//   绝对差之和（SAD）最小者作为该像素光流
// - search_range = int(max_disp)；half_block = block_size / 2，
//   块内遍历范围为中心对称的 [-half_block, half_block)（半开区间）
// - 边界处理：前一帧/当前帧采样坐标均 clamp 到 [0, width-1] × [0, height-1]
// - 输出：vec2(best_flow)，经 rg16f 存储（GLSL 写 vec4(flow, 0, 1)，HLSL 直接写 float2）
//
// binding 布局（image2D）：
//   GLSL: [0] = prev_frame  (rgba8, readonly)
//         [1] = curr_frame  (rgba8, readonly)
//         [2] = flow_output (rg16f, writeonly)
//   HLSL: u0 = prev_frame, u1 = curr_frame, u2 = flow_output
//
// uniform / cbuffer 约束：
//   GLSL uniform: width, height, block_size（int）; max_disp（float）
//   HLSL cbuffer b0 (FlowParams)：同名 3 int + 1 float
//   【约束】width/height 为帧宽高（像素）；block_size 为匹配块边长（偶数）；
//   【约束】max_disp 为最大搜索位移（像素），SAD 阈值 1e10 定义在着色器内部
//
// 线程映射：
//   local_size 8×8（HLSL [numthreads(8,8,1)]），
//   每输出像素一个全局 ID，坐标 ≥ width/height 直接返回

#pragma once

namespace CV::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Optical Flow（GLSL 430）
// binding: [0]=prev_frame, [1]=curr_frame, [2]=flow_output
// uniform: width, height, block_size, max_disp
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_optical_flow_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(rgba8, binding = 0) uniform readonly image2D prev_frame;
layout(rgba8, binding = 1) uniform readonly image2D curr_frame;
layout(rg16f, binding = 2) uniform writeonly image2D flow_output;

uniform int width;
uniform int height;
uniform int block_size;
uniform float max_disp;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    vec2 best_flow = vec2(0.0);
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int search_range = int(max_disp);

    for (int sy = -search_range; sy <= search_range; ++sy) {
        for (int sx = -search_range; sx <= search_range; ++sx) {
            float sad = 0.0;

            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    ivec2 pp = clamp(coord + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));
                    ivec2 cp = clamp(coord + ivec2(dx+sx, dy+sy), ivec2(0), ivec2(width-1, height-1));

                    vec4 prev_p = imageLoad(prev_frame, pp);
                    vec4 curr_p = imageLoad(curr_frame, cp);
                    sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
                }
            }

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = vec2(float(sx), float(sy));
            }
        }
    }

    imageStore(flow_output, coord, vec4(best_flow, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Optical Flow（DX12/HLSL）
// 与 k_optical_flow_glsl 语义一致
// register: u0=prev_frame, u1=curr_frame, u2=flow_output
// cbuffer b0 (FlowParams)：width, height, block_size, max_disp
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_optical_flow_hlsl = R"(
RWTexture2D<float4> prev_frame : register(u0);
RWTexture2D<float4> curr_frame : register(u1);
RWTexture2D<float2> flow_output : register(u2);

cbuffer FlowParams : register(b0) {
    int width;
    int height;
    int block_size;
    float max_disp;
};

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;

    float2 best_flow = float2(0.0, 0.0);
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int search_range = int(max_disp);

    for (int sy = -search_range; sy <= search_range; ++sy) {
        for (int sx = -search_range; sx <= search_range; ++sx) {
            float sad = 0.0;

            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    int2 pp = clamp(coord + int2(dx, dy), int2(0, 0), int2(width-1, height-1));
                    int2 cp = clamp(coord + int2(dx+sx, dy+sy), int2(0, 0), int2(width-1, height-1));

                    float4 prev_p = prev_frame[pp];
                    float4 curr_p = curr_frame[cp];
                    sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
                }
            }

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = float2(float(sx), float(sy));
            }
        }
    }

    flow_output[coord] = best_flow;
}
)";

} // namespace CV::gpu::shaders
