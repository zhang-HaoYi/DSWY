// frame_blend_shader.h - 帧加权混合计算着色器（GLSL + HLSL）
//
// 职责：
// - 两帧逐像素加权混合：每输出像素一线程，
//   result = clamp(frame1 * weight1 + frame2 * weight2, 0.0, 1.0)
// - 纯逐像素操作，无邻域采样，两帧坐标一一对应
// - tile 窗口切分（R2）：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高（大图按 tile 网格分多次 dispatch）；
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// binding 布局（rgba8 image2D）：
//   GLSL: [0] = frame1        (rgba8, readonly)
//         [1] = frame2        (rgba8, readonly)
//         [2] = output_frame  (rgba8, writeonly)
//   HLSL: u0 = frame1, u1 = frame2, u2 = output_frame
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序严格一致：
//     1_0=width, 1_1=height, 1_2=tile_offset_x, 1_3=tile_offset_y,
//     1_4=tile_end_x, 1_5=tile_end_y, 1_6=weight1, 1_7=weight2
//     （weight1/weight2 为 float 的 uint32 位表示）,
//     1_8=hole_filling（0/1，R3 空洞填充开关）
//   HLSL cbuffer b0 (BlendParams)：6 个 int（width/height + tile 4 参数，int 全部
//   在前）+ 2 个 float（weight1/weight2）+ 1 个 int（hole_filling 收尾）
//   【约束】push_constant_1_N 全部为 int 类型（float 参数以 uint32 位表示传入、
//           着色器内 intBitsToFloat 还原）；
//   【约束】width/height 为帧宽高（像素）；weight1/weight2 为两帧混合权重，
//   【约束】tile_offset 为 tile 左上角全局坐标，tile_end 为右下开区间边界
//           （tile_end 须与整图边界取 min；tile 宽高 ≤ 0 时调用方回退整图单 tile）；
//   【约束】两输入帧与输出帧尺寸须一致
//
// R3 空洞填充（hole_filling=1）：frame1/frame2 的 alpha 为 warp 有效性标记
//（n*255/4），权重按有效性衰减（w' = weight·a）后归一化——单侧空洞由另一侧
// 独自填充，双侧皆空洞（w1'+w2' < 1e-3）回退原样混合兜底；开关关闭时整向量
// 权重混合与旧行为逐位一致（不读 alpha）
//
// 线程映射：
//   local_size 16×16（HLSL [numthreads(16,16,1)]），
//   每输出像素一个全局 ID，coord = tile_offset + 全局 ID，
//   coord.x ≥ tile_end_x 或 coord.y ≥ tile_end_y 直接返回

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


namespace CV::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Frame Blend（GLSL 430）
// binding: [0]=frame1, [1]=frame2, [2]=output_frame
// push_constants: [1_0]=width, [1_1]=height, [1_2]=tile_offset_x,
//   [1_3]=tile_offset_y, [1_4]=tile_end_x, [1_5]=tile_end_y,
//   [1_6]=weight1, [1_7]=weight2（float 的 uint32 位表示）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_frame_blend_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D frame1;
layout(rgba8, binding = 1) uniform readonly image2D frame2;
layout(rgba8, binding = 2) uniform writeonly image2D output_frame;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // tile_offset_x
uniform int push_constant_1_3;  // tile_offset_y
uniform int push_constant_1_4;  // tile_end_x
uniform int push_constant_1_5;  // tile_end_y
uniform int push_constant_1_6;  // weight1 (float的uint32位表示)
uniform int push_constant_1_7;  // weight2 (float的uint32位表示)
uniform int push_constant_1_8;  // hole_filling (0/1, R3空洞填充开关)

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int tile_offset_x = push_constant_1_2;
    int tile_offset_y = push_constant_1_3;
    int tile_end_x = push_constant_1_4;
    int tile_end_y = push_constant_1_5;
    int weight1_bits = push_constant_1_6;
    float weight1 = intBitsToFloat(weight1_bits);
    int weight2_bits = push_constant_1_7;
    float weight2 = intBitsToFloat(weight2_bits);
    int hole_filling = push_constant_1_8;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    vec4 c1 = imageLoad(frame1, coord);
    vec4 c2 = imageLoad(frame2, coord);

    vec4 result;
    if (hole_filling != 0) {
        // R3 空洞填充：读 warp alpha 有效性标记（0..1 归一），最终权重按
        // 有效性衰减后归一化，消除出界拉伸空洞；w1'+w2' 过小（双侧皆空洞）
        // 回退原样混合（与旧行为一致的兜底）
        float a1 = c1.a;
        float a2 = c2.a;
        float wh1 = weight1 * a1;
        float wh2 = weight2 * a2;
        float total = wh1 + wh2;
        if (total < 1e-3) {
            result = clamp(c1 * weight1 + c2 * weight2, 0.0, 1.0);
        } else {
            vec3 color = (wh1 * c1.rgb + wh2 * c2.rgb) / total;
            // alpha 输出 255（convert_back_from_rgba 丢 alpha，不影响 CPU 结果）
            result = vec4(clamp(color, 0.0, 1.0), 1.0);
        }
    } else {
        // 开关关闭：与旧行为逐位一致（整向量权重混合，不读 alpha）
        result = clamp(c1 * weight1 + c2 * weight2, 0.0, 1.0);
    }
    imageStore(output_frame, coord, result);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Frame Blend（DX12/HLSL）
// 与 k_frame_blend_glsl 语义一致
// register: u0=frame1, u1=frame2, u2=output_frame
// cbuffer b0 (BlendParams)：width, height, tile_offset_x, tile_offset_y,
//   tile_end_x, tile_end_y（6 个 int）+ weight1, weight2（2 个 float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_frame_blend_hlsl = R"(
RWTexture2D<float4> frame1 : register(u0);
RWTexture2D<float4> frame2 : register(u1);
RWTexture2D<float4> output_frame : register(u2);

cbuffer BlendParams : register(b0) {
    int width;
    int height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
    float weight1;
    float weight2;
    int hole_filling;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    float4 c1 = frame1[coord];
    float4 c2 = frame2[coord];

    float4 result;
    if (hole_filling != 0) {
        // R3 空洞填充：读 warp alpha 有效性标记（0..1 归一），最终权重按
        // 有效性衰减后归一化，消除出界拉伸空洞；w1'+w2' 过小（双侧皆空洞）
        // 回退原样混合（与旧行为一致的兜底）
        float wh1 = weight1 * c1.a;
        float wh2 = weight2 * c2.a;
        float total = wh1 + wh2;
        if (total < 1e-3) {
            result = clamp(c1 * weight1 + c2 * weight2, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
        } else {
            float3 color = (wh1 * c1.rgb + wh2 * c2.rgb) / total;
            // alpha 输出 255（convert_back_from_rgba 丢 alpha，不影响 CPU 结果）
            result = float4(clamp(color, float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0)), 1.0);
        }
    } else {
        // 开关关闭：与旧行为逐位一致（整向量权重混合，不读 alpha）
        result = clamp(c1 * weight1 + c2 * weight2, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
    }
    output_frame[coord] = result;
}
)";

} // namespace CV::gpu::shaders
