// motion_compensate_shader.h - 光流运动补偿（前向扭曲）计算着色器（GLSL + HLSL）
//
// 职责：
// - 按光流场对输入帧做双线性重采样：每输出像素一线程，
//   target = coord + flow * time_ratio（flow 取自 flow_field 同坐标处的 vec2）
// - target clamp 到 [0, width-1] × [0, height-1] 后做双线性插值：
//   取 floor(target) 得整数邻域 p0，f = fract(target) 为插值系数，
//   result = mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y)
// - R3 软有效性标记（空洞检测，恒开启）：统计双线性 4 邻域中落在
//   [0,width-1]×[0,height-1] 内的数目 n（clamp 前坐标判断），输出
//   alpha = n*255/4（全在内 255 / 全出界 0 / 部分出界软过渡）；rgb 仍为
//   clamp 后双线性插值。下游 blend 读 alpha 做有效性加权（hole_filling
//   开启时），开关关闭时 alpha 被忽略（convert_back_from_rgba 丢 alpha，
//   CPU 结果不受影响）
// - tile 窗口切分（R2）：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高（大图按 tile 网格分多次 dispatch）；
//   整图纹理常驻时扭曲采样 clamp 天然全局正确，tile 无需 overlap 余量；
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// binding 布局（image2D）：
//   GLSL: [0] = input_frame  (rgba8, readonly)
//         [1] = flow_field   (rg16f, readonly)
//         [2] = output_frame (rgba8, writeonly)
//   HLSL: u0 = input_frame, u1 = flow_field, u2 = output_frame
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序严格一致：
//     1_0=width, 1_1=height, 1_2=tile_offset_x, 1_3=tile_offset_y,
//     1_4=tile_end_x, 1_5=tile_end_y, 1_6=time_ratio（float 的 uint32 位表示）
//   HLSL cbuffer b0 (WarpParams)：6 个 int（width/height + tile 4 参数，int 全部
//   在前）+ 1 个 float（time_ratio 收尾）
//   【约束】push_constant_1_N 全部为 int 类型（float 参数以 uint32 位表示传入、
//           着色器内 intBitsToFloat 还原）；
//   【约束】width/height 为帧宽高（像素）；time_ratio ∈ [0,1] 为插值时刻比例；
//   【约束】tile_offset 为 tile 左上角全局坐标，tile_end 为右下开区间边界
//           （tile_end 须与整图边界取 min；tile 宽高 ≤ 0 时调用方回退整图单 tile）；
//   【约束】flow_field 与 output_frame 尺寸须与 width/height 一致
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
// Motion Compensate（GLSL 430）
// binding: [0]=input_frame, [1]=flow_field, [2]=output_frame
// push_constants: [1_0]=width, [1_1]=height, [1_2]=tile_offset_x,
//   [1_3]=tile_offset_y, [1_4]=tile_end_x, [1_5]=tile_end_y,
//   [1_6]=time_ratio（float 的 uint32 位表示）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_motion_compensate_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D input_frame;
layout(rg16f, binding = 1) uniform readonly image2D flow_field;
layout(rgba8, binding = 2) uniform writeonly image2D output_frame;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // tile_offset_x
uniform int push_constant_1_3;  // tile_offset_y
uniform int push_constant_1_4;  // tile_end_x
uniform int push_constant_1_5;  // tile_end_y
uniform int push_constant_1_6;  // time_ratio (float的uint32位表示)

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int tile_offset_x = push_constant_1_2;
    int tile_offset_y = push_constant_1_3;
    int tile_end_x = push_constant_1_4;
    int tile_end_y = push_constant_1_5;
    int time_ratio_bits = push_constant_1_6;
    float time_ratio = intBitsToFloat(time_ratio_bits);

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    vec2 flow = imageLoad(flow_field, coord).xy;
    vec2 target = vec2(coord) + flow * time_ratio;
    target = clamp(target, vec2(0.0), vec2(width-1, height-1));

    ivec2 p0 = ivec2(floor(target));
    vec2 f = fract(target);

    // R3 软有效性标记（空洞检测）：统计双线性 4 邻域落在图像内的数目 n
    //（clamp 前的原始整数坐标判断），alpha = n*255/4——全在内 255、全出界 0、
    // 软过渡；rgb 仍为 clamp 后的双线性插值（边界拉伸内容保留，由下游 blend
    // 按 alpha 降权/回退，本原语语义不变）
    ivec2 lim = ivec2(width - 1, height - 1);
    int n = 0;
    // p0 与 p0+(1,1) 的 clamp 前坐标（clamp 后的 p0l 仅用于采样取值）
    ivec2 p0u = clamp(p0, ivec2(0), lim);                    // 左上（clamp 前可能越界）
    ivec2 p0r = clamp(p0 + ivec2(1, 0), ivec2(0), lim);      // 右上
    ivec2 p0d = clamp(p0 + ivec2(0, 1), ivec2(0), lim);      // 左下
    ivec2 p0dr = clamp(p0 + ivec2(1, 1), ivec2(0), lim);     // 右下
    n += (p0.x >= 0 && p0.x <= lim.x && p0.y >= 0 && p0.y <= lim.y) ? 1 : 0;
    n += (p0.x + 1 >= 0 && p0.x + 1 <= lim.x && p0.y >= 0 && p0.y <= lim.y) ? 1 : 0;
    n += (p0.x >= 0 && p0.x <= lim.x && p0.y + 1 >= 0 && p0.y + 1 <= lim.y) ? 1 : 0;
    n += (p0.x + 1 >= 0 && p0.x + 1 <= lim.x && p0.y + 1 >= 0 && p0.y + 1 <= lim.y) ? 1 : 0;

    vec4 c00 = imageLoad(input_frame, p0u);
    vec4 c10 = imageLoad(input_frame, p0r);
    vec4 c01 = imageLoad(input_frame, p0d);
    vec4 c11 = imageLoad(input_frame, p0dr);

    vec4 result = mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
    // 覆写 alpha 为有效性标记（输入帧 alpha 恒 255 不携带信息）
    result.a = float(n) * 255.0 / 4.0;
    imageStore(output_frame, coord, result);
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Motion Compensate（DX12/HLSL）
// 与 k_motion_compensate_glsl 语义一致
// register: u0=input_frame, u1=flow_field, u2=output_frame
// cbuffer b0 (WarpParams)：width, height, tile_offset_x, tile_offset_y,
//   tile_end_x, tile_end_y（6 个 int）+ time_ratio（float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_motion_compensate_hlsl = R"(
RWTexture2D<float4> input_frame : register(u0);
RWTexture2D<float2> flow_field : register(u1);
RWTexture2D<float4> output_frame : register(u2);

cbuffer WarpParams : register(b0) {
    int width;
    int height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
    float time_ratio;
};

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    float2 flow = flow_field[coord];
    float2 target = float2(coord) + flow * time_ratio;
    target = clamp(target, float2(0.0, 0.0), float2(width-1, height-1));

    int2 p0 = int2(floor(target));
    float2 f = frac(target);

    // R3 软有效性标记（空洞检测）：统计双线性 4 邻域落在图像内的数目 n
    //（clamp 前的原始整数坐标判断），alpha = n*255/4——全在内 255、全出界 0、
    // 软过渡；rgb 仍为 clamp 后的双线性插值（边界拉伸内容保留，由下游 blend
    // 按 alpha 降权/回退，本原语语义不变）
    int2 lim = int2(width - 1, height - 1);
    int n = 0;
    int2 p0u = clamp(p0, int2(0, 0), lim);                   // 左上（clamp 前可能越界）
    int2 p0r = clamp(p0 + int2(1, 0), int2(0, 0), lim);      // 右上
    int2 p0d = clamp(p0 + int2(0, 1), int2(0, 0), lim);      // 左下
    int2 p0dr = clamp(p0 + int2(1, 1), int2(0, 0), lim);     // 右下
    n += (p0.x >= 0 && p0.x <= lim.x && p0.y >= 0 && p0.y <= lim.y) ? 1 : 0;
    n += (p0.x + 1 >= 0 && p0.x + 1 <= lim.x && p0.y >= 0 && p0.y <= lim.y) ? 1 : 0;
    n += (p0.x >= 0 && p0.x <= lim.x && p0.y + 1 >= 0 && p0.y + 1 <= lim.y) ? 1 : 0;
    n += (p0.x + 1 >= 0 && p0.x + 1 <= lim.x && p0.y + 1 >= 0 && p0.y + 1 <= lim.y) ? 1 : 0;

    float4 c00 = input_frame[p0u];
    float4 c10 = input_frame[p0r];
    float4 c01 = input_frame[p0d];
    float4 c11 = input_frame[p0dr];

    float4 result = lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
    // 覆写 alpha 为有效性标记（输入帧 alpha 恒 255 不携带信息）
    result.a = (float)n * 255.0 / 4.0;
    output_frame[coord] = result;
}
)";

} // namespace CV::gpu::shaders
