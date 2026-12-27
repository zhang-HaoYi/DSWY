// cas_sharpen_shader.h - CAS 风格锐化计算着色器（GLSL + HLSL）
//
// 职责：
// - 基于局部均值的锐化：每输出像素一线程，计算 3×3 邻域均值 avg，
//   sharpened = center + sharpness * (center - avg)
// - 可选对比度增强：contrast > 0 时绕中值 0.5 拉伸
//     sharpened = 0.5 + (sharpened - 0.5) * (1.0 + contrast * 0.5)
// - 边界处理：图像最外圈 1 像素（x<1 / x>=width-1 / y<1 / y>=height-1）直接拷贝输入
// - tile 窗口切分（R2）：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高（大图按 tile 网格分多次 dispatch）；
//   整图纹理常驻时 3×3 邻域采样天然全局正确，tile 无需 overlap 余量；
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// binding 布局（rgba8 image2D）：
//   GLSL: [0] = input_image  (rgba8, readonly)
//         [1] = output_image (rgba8, writeonly)
//   HLSL: u0 = input_image, u1 = output_image
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序严格一致：
//     1_0=width, 1_1=height, 1_2=tile_offset_x, 1_3=tile_offset_y,
//     1_4=tile_end_x, 1_5=tile_end_y, 1_6=sharpness, 1_7=contrast
//     （sharpness/contrast 为 float 的 uint32 位表示）
//   HLSL cbuffer b0 (SharpenParams)：6 个 int（width/height + tile 4 参数，int
//   全部在前）+ 2 个 float（sharpness/contrast）
//   【约束】push_constant_1_N 全部为 int 类型（float 参数以 uint32 位表示传入、
//           着色器内 intBitsToFloat 还原）；
//   【约束】width/height 为图像宽高（像素）；sharpness 控制锐化强度，contrast 控制对比度增益
//   【约束】tile_offset 为 tile 左上角全局坐标，tile_end 为右下开区间边界
//           （tile_end 须与整图边界取 min；tile 宽高 ≤ 0 时调用方回退整图单 tile）
//
// 线程映射：
//   local_size 16×16（HLSL [numthreads(16,16,1)]），
//   每输出像素一个全局 ID，coord = tile_offset + 全局 ID，
//   coord.x ≥ tile_end_x 或 coord.y ≥ tile_end_y 直接返回
//   （最外圈 1 像素判断基于全局坐标与整图 width/height，与 tile 无关）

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
// CAS Sharpen（GLSL 430）
// binding: [0]=input_image, [1]=output_image
// push_constants: [1_0]=width, [1_1]=height, [1_2]=tile_offset_x,
//   [1_3]=tile_offset_y, [1_4]=tile_end_x, [1_5]=tile_end_y,
//   [1_6]=sharpness, [1_7]=contrast（float 的 uint32 位表示）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_cas_sharpen_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_image;
layout(rgba8, binding = 1) uniform writeonly image2D output_image;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // tile_offset_x
uniform int push_constant_1_3;  // tile_offset_y
uniform int push_constant_1_4;  // tile_end_x
uniform int push_constant_1_5;  // tile_end_y
uniform int push_constant_1_6;  // sharpness (float的uint32位表示)
uniform int push_constant_1_7;  // contrast (float的uint32位表示)

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int tile_offset_x = push_constant_1_2;
    int tile_offset_y = push_constant_1_3;
    int tile_end_x = push_constant_1_4;
    int tile_end_y = push_constant_1_5;
    int sharpness_bits = push_constant_1_6;
    float sharpness = intBitsToFloat(sharpness_bits);
    int contrast_bits = push_constant_1_7;
    float contrast = intBitsToFloat(contrast_bits);

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    if (coord.x < 1 || coord.x >= width - 1 || coord.y < 1 || coord.y >= height - 1) {
        imageStore(output_image, coord, imageLoad(input_image, coord));
        return;
    }

    vec4 center = imageLoad(input_image, coord);

    vec4 sum = vec4(0.0);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            sum += imageLoad(input_image, coord + ivec2(dx, dy));
        }
    }
    vec4 avg = sum / 9.0;

    vec4 diff = center - avg;
    vec4 sharpened = center + sharpness * diff;

    if (contrast > 0.0) {
        float mid = 0.5;
        sharpened = mid + (sharpened - mid) * (1.0 + contrast * 0.5);
    }

    imageStore(output_image, coord, clamp(sharpened, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// CAS Sharpen（DX12/HLSL）
// 与 k_cas_sharpen_glsl 语义一致
// register: u0=input_image, u1=output_image
// cbuffer b0 (SharpenParams)：width, height, tile_offset_x, tile_offset_y,
//   tile_end_x, tile_end_y（6 个 int）+ sharpness, contrast（2 个 float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_cas_sharpen_hlsl = R"(
RWTexture2D<float4> input_image : register(u0);
RWTexture2D<float4> output_image : register(u1);

cbuffer SharpenParams : register(b0) {
    int width;
    int height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
    float sharpness;
    float contrast;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    if (coord.x < 1 || coord.x >= width - 1 || coord.y < 1 || coord.y >= height - 1) {
        output_image[coord] = input_image[coord];
        return;
    }

    float4 center = input_image[coord];

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            sum += input_image[coord + int2(dx, dy)];
        }
    }
    float4 avg = sum / 9.0;

    float4 diff = center - avg;
    float4 sharpened = center + sharpness * diff;

    if (contrast > 0.0) {
        float mid = 0.5;
        sharpened = mid + (sharpened - mid) * (1.0 + contrast * 0.5);
    }

    output_image[coord] = clamp(sharpened, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
}
)";

} // namespace CV::gpu::shaders
