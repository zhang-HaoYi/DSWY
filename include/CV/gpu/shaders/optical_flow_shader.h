// optical_flow_shader.h - 块匹配光流计算着色器（GLSL + HLSL）
//
// 本文件含两个着色器对：
// 1. k_optical_flow_glsl / k_optical_flow_hlsl —— 全搜索块匹配（金字塔顶层）
// 2. k_optical_flow_refine_glsl / k_optical_flow_refine_hlsl —— 粗到细局部细化
//    （金字塔非顶层，R4 新增）
//
// ═════════════ 全搜索块匹配（k_optical_flow_*）═════════════
//
// 职责：
// - 全搜索块匹配光流：每输出像素一线程，在 ±search_range 邻域内
//   穷举候选位移 (sx, sy)，取 block_size×block_size 窗口 RGB 三通道
//   绝对差之和（SAD）最小者作为该像素光流
// - search_range = int(max_disp)；half_block = block_size / 2，
//   块内遍历范围为中心对称的 [-half_block, half_block)（半开区间）
// - 边界处理：前一帧/当前帧采样坐标均 clamp 到 [0, width-1] × [0, height-1]
// - 输出：vec2(best_flow)，经 rg32f 存储（GLSL 写 vec4(flow, 0, 1)，HLSL 直接写 float2）
// - tile 窗口切分（R2）：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高（大图按 tile 网格分多次 dispatch）；
//   整图纹理常驻时块匹配采样 clamp 天然全局正确，tile 无需 overlap 余量；
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// binding 布局（image2D）：
//   GLSL: [0] = prev_frame  (rgba8, readonly)
//         [1] = curr_frame  (rgba8, readonly)
//         [2] = flow_output (rg32f, writeonly)
//   HLSL: u0 = prev_frame, u1 = curr_frame, u2 = flow_output
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序严格一致：
//     1_0=width, 1_1=height, 1_2=block_size, 1_3=tile_offset_x, 1_4=tile_offset_y,
//     1_5=tile_end_x, 1_6=tile_end_y, 1_7=max_disp（float 的 uint32 位表示）
//   HLSL cbuffer b0 (FlowParams)：7 个 int（width/height/block_size + tile 4 参数，
//   int 全部在前）+ 1 个 float（max_disp 收尾）
//   【约束】push_constant_1_N 全部为 int 类型（float 参数以 uint32 位表示传入、
//           着色器内 intBitsToFloat 还原）；
//   【约束】width/height 为帧宽高（像素）；block_size 为匹配块边长（偶数）；
//   【约束】tile_offset 为 tile 左上角全局坐标，tile_end 为右下开区间边界
//           （tile_end 须与整图边界取 min；tile 宽高 ≤ 0 时调用方回退整图单 tile）；
//   【约束】max_disp 为最大搜索位移（像素），SAD 阈值 1e10 定义在着色器内部
//
// 线程映射：
//   local_size 8×8（HLSL [numthreads(8,8,1)]），
//   每输出像素一个全局 ID，coord = tile_offset + 全局 ID，
//   coord.x ≥ tile_end_x 或 coord.y ≥ tile_end_y 直接返回
//
// ═════════════ 粗到细局部细化（k_optical_flow_refine_*，R4）═════════════
//
// 职责（与 full-search 的差异）：
// - 金字塔非顶层细化：初值光流由 CPU 侧将上层 flow ×2 双线性上采样到本层
//   分辨率后上传（着色器直接 imageLoad 对齐坐标，不做硬件双线性），
//   每输出像素在初值邻域 ±search_radius 内穷举候选位移
//   disp = round(init) + (sx, sy)，取 block_size×block_size 窗口 SAD 最小者；
//   与 full-search 的区别仅在候选范围（局部 ±search_radius 对比全图
//   ±search_range）与初值（上层光流 ×2 对比 (0,0)），块窗口 SAD 逻辑逐行复制
// - 初值光流经 rg32f 可读 image（GLSL 去掉 writeonly 的 imageLoad 合法；
//   DX12 侧 rg32f 属于 D3D12 支持 UAV load 的 float32 格式，RWTexture2D 可读）
// - 边界 clamp、tile 切分、SAD 阈值 1e10、输出格式均与 full-search 一致
//
// binding 布局（image2D）：
//   GLSL: [0] = prev_level   (rgba8, readonly)
//         [1] = curr_level   (rgba8, readonly)
//         [2] = initial_flow (rg32f, 可读不写)
//         [3] = flow_output  (rg32f, writeonly)
//   HLSL: u0 = prev_level, u1 = curr_level, u2 = initial_flow, u3 = flow_output
//
// push_constant / cbuffer 约束：
//   GLSL: 1_0=width, 1_1=height, 1_2=block_size, 1_3=search_radius,
//         1_4=tile_offset_x, 1_5=tile_offset_y, 1_6=tile_end_x, 1_7=tile_end_y
//         （8 个全 int，无 float 参数）
//   HLSL cbuffer b0 (FlowRefineParams)：8 个 int 顺序与上严格一致
//
// 线程映射：与 full-search 相同，local_size 8×8，coord = tile_offset + 全局 ID

#pragma once

namespace CV::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Optical Flow（GLSL 430）
// binding: [0]=prev_frame, [1]=curr_frame, [2]=flow_output
// push_constants: [1_0]=width, [1_1]=height, [1_2]=block_size,
//   [1_3]=tile_offset_x, [1_4]=tile_offset_y, [1_5]=tile_end_x,
//   [1_6]=tile_end_y, [1_7]=max_disp（float 的 uint32 位表示）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_optical_flow_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(rgba8, binding = 0) uniform readonly image2D prev_frame;
layout(rgba8, binding = 1) uniform readonly image2D curr_frame;
layout(rg16f, binding = 2) uniform writeonly image2D flow_output;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // block_size
uniform int push_constant_1_3;  // tile_offset_x
uniform int push_constant_1_4;  // tile_offset_y
uniform int push_constant_1_5;  // tile_end_x
uniform int push_constant_1_6;  // tile_end_y
uniform int push_constant_1_7;  // max_disp (float的uint32位表示)

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int block_size = push_constant_1_2;
    int tile_offset_x = push_constant_1_3;
    int tile_offset_y = push_constant_1_4;
    int tile_end_x = push_constant_1_5;
    int tile_end_y = push_constant_1_6;
    int max_disp_bits = push_constant_1_7;
    float max_disp = intBitsToFloat(max_disp_bits);

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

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
// cbuffer b0 (FlowParams)：width, height, block_size, tile_offset_x,
//   tile_offset_y, tile_end_x, tile_end_y（7 个 int）+ max_disp（float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_optical_flow_hlsl = R"(
RWTexture2D<float4> prev_frame : register(u0);
RWTexture2D<float4> curr_frame : register(u1);
RWTexture2D<float2> flow_output : register(u2);

cbuffer FlowParams : register(b0) {
    int width;
    int height;
    int block_size;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
    float max_disp;
};

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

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

// ═══════════════════════════════════════════════════════════════════════════
// Optical Flow Refine（GLSL 430，R4 金字塔细化）
// 与 k_optical_flow_glsl 的差异：候选范围收窄为初值 ±search_radius，
// 初值来自 binding[2]（上层 flow ×2 上采样结果），binding[3] 为输出
// binding: [0]=prev_level, [1]=curr_level, [2]=initial_flow, [3]=flow_output
// push_constants: [1_0]=width, [1_1]=height, [1_2]=block_size, [1_3]=search_radius,
//   [1_4]=tile_offset_x, [1_5]=tile_offset_y, [1_6]=tile_end_x, [1_7]=tile_end_y
//   （8 个全 int，无 float 参数）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_optical_flow_refine_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(rgba8, binding = 0) uniform readonly image2D prev_level;
layout(rgba8, binding = 1) uniform readonly image2D curr_level;
layout(rg32f, binding = 2) uniform image2D initial_flow;
layout(rg32f, binding = 3) uniform writeonly image2D flow_output;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // block_size
uniform int push_constant_1_3;  // search_radius
uniform int push_constant_1_4;  // tile_offset_x
uniform int push_constant_1_5;  // tile_offset_y
uniform int push_constant_1_6;  // tile_end_x
uniform int push_constant_1_7;  // tile_end_y

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int block_size = push_constant_1_2;
    int search_radius = push_constant_1_3;
    int tile_offset_x = push_constant_1_4;
    int tile_offset_y = push_constant_1_5;
    int tile_end_x = push_constant_1_6;
    int tile_end_y = push_constant_1_7;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    vec2 init = imageLoad(initial_flow, coord).xy;
    vec2 best_flow = init;
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int base_x = int(round(init.x));
    int base_y = int(round(init.y));

    for (int sy = -search_radius; sy <= search_radius; ++sy) {
        for (int sx = -search_radius; sx <= search_radius; ++sx) {
            float sad = 0.0;
            ivec2 disp = ivec2(base_x + sx, base_y + sy);

            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    ivec2 pp = clamp(coord + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));
                    ivec2 cp = clamp(coord + disp + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));

                    vec4 prev_p = imageLoad(prev_level, pp);
                    vec4 curr_p = imageLoad(curr_level, cp);
                    sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
                }
            }

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = vec2(disp);
            }
        }
    }

    imageStore(flow_output, coord, vec4(best_flow, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Optical Flow Refine（DX12/HLSL，R4 金字塔细化）
// 与 k_optical_flow_refine_glsl 语义一致
// register: u0=prev_level, u1=curr_level, u2=initial_flow, u3=flow_output
// cbuffer b0 (FlowRefineParams)：width, height, block_size, search_radius,
//   tile_offset_x, tile_offset_y, tile_end_x, tile_end_y（8 个 int，无 float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_optical_flow_refine_hlsl = R"(
RWTexture2D<float4> prev_level : register(u0);
RWTexture2D<float4> curr_level : register(u1);
RWTexture2D<float2> initial_flow : register(u2);
RWTexture2D<float2> flow_output : register(u3);

cbuffer FlowRefineParams : register(b0) {
    int width;
    int height;
    int block_size;
    int search_radius;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
};

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    float2 init = initial_flow[coord];
    float2 best_flow = init;
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int base_x = (int)round(init.x);
    int base_y = (int)round(init.y);

    for (int sy = -search_radius; sy <= search_radius; ++sy) {
        for (int sx = -search_radius; sx <= search_radius; ++sx) {
            float sad = 0.0;
            int2 disp = int2(base_x + sx, base_y + sy);

            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    int2 pp = clamp(coord + int2(dx, dy), int2(0, 0), int2(width-1, height-1));
                    int2 cp = clamp(coord + disp + int2(dx, dy), int2(0, 0), int2(width-1, height-1));

                    float4 prev_p = prev_level[pp];
                    float4 curr_p = curr_level[cp];
                    sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
                }
            }

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = float2(disp);
            }
        }
    }

    flow_output[coord] = best_flow;
}
)";

} // namespace CV::gpu::shaders
