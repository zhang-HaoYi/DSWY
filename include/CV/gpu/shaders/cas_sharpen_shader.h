// cas_sharpen_shader.h - CAS 风格锐化计算着色器（GLSL + HLSL）
//
// 职责：
// - 基于局部均值的锐化：每输出像素一线程，计算 3×3 邻域均值 avg，
//   sharpened = center + sharpness * (center - avg)
// - 可选对比度增强：contrast > 0 时绕中值 0.5 拉伸
//     sharpened = 0.5 + (sharpened - 0.5) * (1.0 + contrast * 0.5)
// - 边界处理：图像最外圈 1 像素（x<1 / x>=width-1 / y<1 / y>=height-1）直接拷贝输入
//
// binding 布局（rgba8 image2D）：
//   GLSL: [0] = input_image  (rgba8, readonly)
//         [1] = output_image (rgba8, writeonly)
//   HLSL: u0 = input_image, u1 = output_image
//
// uniform / cbuffer 约束：
//   GLSL uniform: width, height（int）; sharpness, contrast（float）
//   HLSL cbuffer b0 (SharpenParams)：同名 2 int + 2 float
//   【约束】width/height 为图像宽高（像素）；sharpness 控制锐化强度，contrast 控制对比度增益
//
// 线程映射：
//   local_size 16×16（HLSL [numthreads(16,16,1)]），
//   每输出像素一个全局 ID，坐标 ≥ width/height 直接返回

#pragma once

namespace CV::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// CAS Sharpen（GLSL 430）
// binding: [0]=input_image, [1]=output_image
// uniform: width, height, sharpness, contrast
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_cas_sharpen_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_image;
layout(rgba8, binding = 1) uniform writeonly image2D output_image;

uniform int width;
uniform int height;
uniform float sharpness;
uniform float contrast;

void main() {
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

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
// cbuffer b0 (SharpenParams)：width, height, sharpness, contrast
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_cas_sharpen_hlsl = R"(
RWTexture2D<float4> input_image : register(u0);
RWTexture2D<float4> output_image : register(u1);

cbuffer SharpenParams : register(b0) {
    int width;
    int height;
    float sharpness;
    float contrast;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(DTid.xy);
    if (coord.x >= width || coord.y >= height) return;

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
