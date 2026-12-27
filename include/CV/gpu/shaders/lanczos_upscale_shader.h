// lanczos_upscale_shader.h - Lanczos 图像放大计算着色器（GLSL + HLSL）
//
// 职责：
// - 对输入图像做 Lanczos 插值放大：每输出像素一线程，
//   反映射到源坐标后，在 2*window_size × 2*window_size 的源窗口内加权采样
// - 权重为可分离的 lanczos_kernel(x, window)，二维权重 wx*wy
// - 归一化：|total_weight| > 0 时按权重和归一化（若权重和接近 0 则用绝对值和），
//   窗口完全越界时回退为对源图的 clamp 最近采样
// - 源索引越界通过 clamp 到 [0, size-1] 处理（边缘复制）
// - tile 窗口切分（R2）：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高（大图按 tile 网格分多次 dispatch）；
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// binding 布局（rgba8 image2D）：
//   GLSL: [0] = input_image  (rgba8, readonly)
//         [1] = output_image (rgba8, writeonly)
//   HLSL: u0 = input_image, u1 = output_image
//
// push_constant / cbuffer 约束（全部为 int）：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序严格一致：
//     1_0=src_width, 1_1=src_height, 1_2=dst_width, 1_3=dst_height, 1_4=window_size,
//     1_5=tile_offset_x, 1_6=tile_offset_y, 1_7=tile_end_x, 1_8=tile_end_y
//   HLSL cbuffer b0 (UpscaleParams)：同名字段 9 个 int（tile 4 参数追加在窗口参数之后）
//   【约束】push_constant_1_N 全部为 int 类型（float 参数以 uint32 位表示传入、
//           着色器内 intBitsToFloat 还原；本算子无 float 参数）
//   【约束】window_size > 0；src/dst 为源图与目标图的宽高（像素）
//   【约束】tile_offset 为 tile 左上角全局坐标，tile_end 为右下开区间边界
//           （tile_end 须与整图边界取 min；tile 宽高 ≤ 0 时调用方回退整图单 tile）
//   【约束】PI = 3.14159265359 定义在着色器内部，勿从外部传入
//
// 线程映射：
//   local_size 16×16（HLSL [numthreads(16,16,1)]），
//   每目标图像输出像素一个全局 ID，coord = tile_offset + 全局 ID，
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
// Lanczos Upscale（GLSL 430）
// binding: [0]=input_image, [1]=output_image
// push_constants: [1_0]=src_width, [1_1]=src_height, [1_2]=dst_width,
//   [1_3]=dst_height, [1_4]=window_size, [1_5]=tile_offset_x,
//   [1_6]=tile_offset_y, [1_7]=tile_end_x, [1_8]=tile_end_y
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_lanczos_upscale_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_image;
layout(rgba8, binding = 1) uniform writeonly image2D output_image;

uniform int push_constant_1_0;  // src_width
uniform int push_constant_1_1;  // src_height
uniform int push_constant_1_2;  // dst_width
uniform int push_constant_1_3;  // dst_height
uniform int push_constant_1_4;  // window_size
uniform int push_constant_1_5;  // tile_offset_x
uniform int push_constant_1_6;  // tile_offset_y
uniform int push_constant_1_7;  // tile_end_x
uniform int push_constant_1_8;  // tile_end_y

const float PI = 3.14159265359;

float lanczos_kernel(float x, int window) {
    if (abs(x) < 0.0001) return 1.0;
    if (abs(x) >= float(window)) return 0.0;
    float pi_x = PI * x;
    return float(window) * sin(pi_x) * sin(pi_x / float(window)) / (pi_x * pi_x);
}

void main() {
    int src_width = push_constant_1_0;
    int src_height = push_constant_1_1;
    int dst_width = push_constant_1_2;
    int dst_height = push_constant_1_3;
    int window_size = push_constant_1_4;
    int tile_offset_x = push_constant_1_5;
    int tile_offset_y = push_constant_1_6;
    int tile_end_x = push_constant_1_7;
    int tile_end_y = push_constant_1_8;

    ivec2 dst_coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (dst_coord.x >= tile_end_x || dst_coord.y >= tile_end_y) return;

    float x_ratio = float(src_width) / float(dst_width);
    float y_ratio = float(src_height) / float(dst_height);
    float src_x = (float(dst_coord.x) + 0.5) * x_ratio - 0.5;
    float src_y = (float(dst_coord.y) + 0.5) * y_ratio - 0.5;

    int x_start = int(floor(src_x)) - window_size + 1;
    int y_start = int(floor(src_y)) - window_size + 1;

    vec4 sum = vec4(0.0);
    float total_weight = 0.0;
    float total_weight_abs = 0.0;

    for (int ky = 0; ky < 2 * window_size; ++ky) {
        int src_y_idx_raw = y_start + ky;
        float wy = lanczos_kernel(src_y - float(src_y_idx_raw), window_size);
        int src_y_idx = clamp(src_y_idx_raw, 0, src_height - 1);

        for (int kx = 0; kx < 2 * window_size; ++kx) {
            int src_x_idx_raw = x_start + kx;
            float wx = lanczos_kernel(src_x - float(src_x_idx_raw), window_size);
            int src_x_idx = clamp(src_x_idx_raw, 0, src_width - 1);

            float weight = wx * wy;
            vec4 pixel = imageLoad(input_image, ivec2(src_x_idx, src_y_idx));
            sum += pixel * weight;
            total_weight += weight;
            total_weight_abs += abs(weight);
        }
    }

    vec4 result_color;
    if (total_weight_abs > 0.0) {
        result_color = (abs(total_weight) > 0.01) ? sum / total_weight : sum / total_weight_abs;
    } else {
        result_color = imageLoad(input_image, ivec2(clamp(int(src_x), 0, src_width-1),
                                                     clamp(int(src_y), 0, src_height-1)));
    }
    imageStore(output_image, dst_coord, clamp(result_color, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Lanczos Upscale（DX12/HLSL）
// 与 k_lanczos_upscale_glsl 语义一致
// register: u0=input_image, u1=output_image
// cbuffer b0 (UpscaleParams)：src_width, src_height, dst_width, dst_height,
//   window_size, tile_offset_x, tile_offset_y, tile_end_x, tile_end_y（9 个 int）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_lanczos_upscale_hlsl = R"(
RWTexture2D<float4> input_image : register(u0);
RWTexture2D<float4> output_image : register(u1);

cbuffer UpscaleParams : register(b0) {
    int src_width;
    int src_height;
    int dst_width;
    int dst_height;
    int window_size;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
};

static const float PI = 3.14159265359;

float lanczos_kernel(float x, int window) {
    if (abs(x) < 0.0001) return 1.0;
    if (abs(x) >= float(window)) return 0.0;
    float pi_x = PI * x;
    return float(window) * sin(pi_x) * sin(pi_x / float(window)) / (pi_x * pi_x);
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 dst_coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (dst_coord.x >= tile_end_x || dst_coord.y >= tile_end_y) return;

    float x_ratio = float(src_width) / float(dst_width);
    float y_ratio = float(src_height) / float(dst_height);
    float src_x = (float(dst_coord.x) + 0.5) * x_ratio - 0.5;
    float src_y = (float(dst_coord.y) + 0.5) * y_ratio - 0.5;

    int x_start = int(floor(src_x)) - window_size + 1;
    int y_start = int(floor(src_y)) - window_size + 1;

    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float total_weight = 0.0;
    float total_weight_abs = 0.0;

    for (int ky = 0; ky < 2 * window_size; ++ky) {
        int src_y_idx_raw = y_start + ky;
        float wy = lanczos_kernel(src_y - float(src_y_idx_raw), window_size);
        int src_y_idx = clamp(src_y_idx_raw, 0, src_height - 1);

        for (int kx = 0; kx < 2 * window_size; ++kx) {
            int src_x_idx_raw = x_start + kx;
            float wx = lanczos_kernel(src_x - float(src_x_idx_raw), window_size);
            int src_x_idx = clamp(src_x_idx_raw, 0, src_width - 1);

            float weight = wx * wy;
            float4 pixel = input_image[int2(src_x_idx, src_y_idx)];
            sum += pixel * weight;
            total_weight += weight;
            total_weight_abs += abs(weight);
        }
    }

    float4 result_color;
    if (total_weight_abs > 0.0) {
        result_color = (abs(total_weight) > 0.01) ? sum / total_weight : sum / total_weight_abs;
    } else {
        result_color = input_image[int2(clamp(int(src_x), 0, src_width-1),
                                        clamp(int(src_y), 0, src_height-1))];
    }
    output_image[dst_coord] = clamp(result_color, float4(0.0, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, 1.0));
}
)";

} // namespace CV::gpu::shaders
