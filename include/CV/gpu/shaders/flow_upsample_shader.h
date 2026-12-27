// flow_upsample_shader.h - 光流初值上采样计算着色器（GLSL + HLSL，R5 新增）
//
// 职责：
// - 金字塔层间初值流 GPU 化（R5）：上层（低分辨率）光流双线性上采样 ×2 为
//   本层 refine 的初值流，替代原 CPU 侧 readback → cv::resize ×2 → upload
//   的层间往返（层间不再需要 CPU 读回/上传，见 gpu_backend.cpp
//   generate_interpolated_frame_dx12_impl）
// - 每本层输出像素一线程：src 坐标 = coord * 0.5（本层像素对应上层坐标），
//   取 floor 得整数邻域 p0，f = fract 为插值系数，
//   result = mix(mix(v00, v10, f.x), mix(v01, v11, f.x), f.y)
//   4 邻域坐标均 clamp 到 [0, src_width-1] × [0, src_height-1]
// - 值 ×2：上层位移对应本层分辨率翻倍（与 CPU 路径 initial_flow *= 2.0 一致）
// - src 为 rg16f 可读 image（R2 光流链全链半精度：FP16 存储、FP32 计算，
//   带宽减半；UAV load）：DX12 下 R16G16_FLOAT 与 R32G32_FLOAT 同属可选特性
//   TypedUAVLoadAdditionalFormats 的保证范围，调用方已按同一 flag 门控
//   （不支持时入口强制 levels==1，本着色器不会被调度）
// - tile 窗口切分：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高；整图纹理常驻时上采样 clamp 天然全局正确，
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// binding 布局（image2D）：
//   GLSL: [0] = src_flow（rg16f，上层光流，可读不写）
//         [1] = dst_flow（rg16f，本层初值流，writeonly）
//   HLSL: u0 = src_flow, u1 = dst_flow
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序
//   严格一致，8 个全 int（无 float 参数）：
//     1_0=src_width, 1_1=src_height, 1_2=dst_width, 1_3=dst_height,
//     1_4=tile_offset_x, 1_5=tile_offset_y, 1_6=tile_end_x, 1_7=tile_end_y
//   HLSL cbuffer b0 (FlowUpsampleParams)：8 个 int 同序
//   【约束】src_width/height 为上层（低分辨率）流场尺寸，dst_width/height 为
//           本层输出尺寸（dst ≈ src × 2，逐维 (d+1)/2 的逆关系不要求精确，
//           采样坐标一律按 coord * 0.5 + clamp 边界处理）；
//   【约束】tile_offset 为 tile 左上角全局坐标（本层坐标系），tile_end 为右下
//           开区间边界（tile_end 须与本层整图边界取 min；tile 宽高 ≤ 0 时
//           调用方回退整图单 tile）
//
// 线程映射：
//   local_size 8×8（HLSL [numthreads(8,8,1)]），
//   每本层输出像素一个全局 ID，coord = tile_offset + 全局 ID，
//   coord.x ≥ tile_end_x 或 coord.y ≥ tile_end_y 直接返回
//
// ═════════════ 倍率自适应变体（k_flow_upsample_scale_*，R1 修复）═════════════
//
// 职责（与 2× 专用算子的差异仅采样坐标与幅值缩放数学）：
// - 任意整数倍率上采样（dst = src × k，k∈{2,4,8}，金字塔顶层流 → 整图流），
//   供 DX12 合并插帧 low_res_backward 的反向整图 upsample 批使用——2× 专用
//   算子写死 s=coord*0.5 / up*2.0，levels>=3 时（src/dst 为 1/4、1/8）采样
//   坐标错倍、流幅值应 ×dst/src 实仅 ×2，反向流全链被污染，故独立成算子，
//   原金字塔 2× 路径不动（逐位不变）
// - 采样坐标（像素中心对齐）：s = (coord+0.5) × src/dst − 0.5，
//   双线性 4 邻域（floor/fract + clamp），与 2× 算子同风格；
// - 流幅值按分辨率倍率缩放：×(dst/src)（逐维独立），2× 时恰为 ×2 与
//   2× 算子幅值语义一致
// - binding / push constant / cbuffer / 线程映射与 2× 算子完全一致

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
// Flow Upsample（GLSL 430，R5 金字塔层间初值流上采样）
// binding: [0]=src_flow, [1]=dst_flow
// push_constants: [1_0]=src_width, [1_1]=src_height, [1_2]=dst_width,
//   [1_3]=dst_height, [1_4]=tile_offset_x, [1_5]=tile_offset_y,
//   [1_6]=tile_end_x, [1_7]=tile_end_y（8 个全 int，无 float 参数）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_upsample_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(rg16f, binding = 0) uniform image2D src_flow;
layout(rg16f, binding = 1) uniform writeonly image2D dst_flow;

uniform int push_constant_1_0;  // src_width
uniform int push_constant_1_1;  // src_height
uniform int push_constant_1_2;  // dst_width
uniform int push_constant_1_3;  // dst_height
uniform int push_constant_1_4;  // tile_offset_x
uniform int push_constant_1_5;  // tile_offset_y
uniform int push_constant_1_6;  // tile_end_x
uniform int push_constant_1_7;  // tile_end_y

void main() {
    int src_width = push_constant_1_0;
    int src_height = push_constant_1_1;
    int tile_offset_x = push_constant_1_4;
    int tile_offset_y = push_constant_1_5;
    int tile_end_x = push_constant_1_6;
    int tile_end_y = push_constant_1_7;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 本层像素对应上层坐标：src = coord * 0.5
    vec2 s = vec2(coord) * 0.5;
    ivec2 p0 = ivec2(floor(s));
    vec2 f = fract(s);

    // 双线性 4 邻域（clamp 到上层流场边界）
    ivec2 c00 = clamp(p0,                 ivec2(0), ivec2(src_width-1, src_height-1));
    ivec2 c10 = clamp(p0 + ivec2(1, 0),   ivec2(0), ivec2(src_width-1, src_height-1));
    ivec2 c01 = clamp(p0 + ivec2(0, 1),   ivec2(0), ivec2(src_width-1, src_height-1));
    ivec2 c11 = clamp(p0 + ivec2(1, 1),   ivec2(0), ivec2(src_width-1, src_height-1));

    vec2 v00 = imageLoad(src_flow, c00).xy;
    vec2 v10 = imageLoad(src_flow, c10).xy;
    vec2 v01 = imageLoad(src_flow, c01).xy;
    vec2 v11 = imageLoad(src_flow, c11).xy;

    vec2 up = mix(mix(v00, v10, f.x), mix(v01, v11, f.x), f.y);
    // 上层位移对应本层分辨率翻倍
    imageStore(dst_flow, coord, vec4(up * 2.0, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Flow Upsample（DX12/HLSL，R5）
// 与 k_flow_upsample_glsl 语义一致
// register: u0=src_flow, u1=dst_flow
// cbuffer b0 (FlowUpsampleParams)：src_width, src_height, dst_width,
//   dst_height, tile_offset_x, tile_offset_y, tile_end_x, tile_end_y
//   （8 个 int，无 float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_upsample_hlsl = R"(
RWTexture2D<float2> src_flow : register(u0);
RWTexture2D<float2> dst_flow : register(u1);

cbuffer FlowUpsampleParams : register(b0) {
    int src_width;
    int src_height;
    int dst_width;
    int dst_height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
};

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    float2 s = float2(coord) * 0.5;
    int2 p0 = int2(floor(s));
    float2 f = frac(s);

    int2 c00 = clamp(p0,               int2(0, 0), int2(src_width-1, src_height-1));
    int2 c10 = clamp(p0 + int2(1, 0),  int2(0, 0), int2(src_width-1, src_height-1));
    int2 c01 = clamp(p0 + int2(0, 1),  int2(0, 0), int2(src_width-1, src_height-1));
    int2 c11 = clamp(p0 + int2(1, 1),  int2(0, 0), int2(src_width-1, src_height-1));

    float2 v00 = src_flow[c00];
    float2 v10 = src_flow[c10];
    float2 v01 = src_flow[c01];
    float2 v11 = src_flow[c11];

    float2 up = lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y);
    dst_flow[coord] = up * 2.0;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Flow Upsample Scale（GLSL 430，R1 倍率自适应变体）
// 任意整数倍率（dst = src × k）上采样：采样坐标像素中心对齐
// s = (coord+0.5) × src/dst − 0.5，双线性 4 邻域（与 2× 算子同风格），
// 流幅值 ×(dst/src)；binding / push constants 与 k_flow_upsample_glsl 一致
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_upsample_scale_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(rg16f, binding = 0) uniform image2D src_flow;
layout(rg16f, binding = 1) uniform writeonly image2D dst_flow;

uniform int push_constant_1_0;  // src_width
uniform int push_constant_1_1;  // src_height
uniform int push_constant_1_2;  // dst_width
uniform int push_constant_1_3;  // dst_height
uniform int push_constant_1_4;  // tile_offset_x
uniform int push_constant_1_5;  // tile_offset_y
uniform int push_constant_1_6;  // tile_end_x
uniform int push_constant_1_7;  // tile_end_y

void main() {
    int src_width = push_constant_1_0;
    int src_height = push_constant_1_1;
    int dst_width = push_constant_1_2;
    int dst_height = push_constant_1_3;
    int tile_offset_x = push_constant_1_4;
    int tile_offset_y = push_constant_1_5;
    int tile_end_x = push_constant_1_6;
    int tile_end_y = push_constant_1_7;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 倍率自适应采样坐标（像素中心对齐）：2× 时 s = coord*0.5 − 0.25，
    // k 倍时 s = (coord+0.5)/k − 0.5
    vec2 s = (vec2(coord) + 0.5) * vec2(src_width, src_height)
             / vec2(dst_width, dst_height) - 0.5;
    ivec2 p0 = ivec2(floor(s));
    vec2 f = fract(s);

    // 双线性 4 邻域（clamp 到上层流场边界，与 2× 算子同风格）
    ivec2 c00 = clamp(p0,                 ivec2(0), ivec2(src_width-1, src_height-1));
    ivec2 c10 = clamp(p0 + ivec2(1, 0),   ivec2(0), ivec2(src_width-1, src_height-1));
    ivec2 c01 = clamp(p0 + ivec2(0, 1),   ivec2(0), ivec2(src_width-1, src_height-1));
    ivec2 c11 = clamp(p0 + ivec2(1, 1),   ivec2(0), ivec2(src_width-1, src_height-1));

    vec2 v00 = imageLoad(src_flow, c00).xy;
    vec2 v10 = imageLoad(src_flow, c10).xy;
    vec2 v01 = imageLoad(src_flow, c01).xy;
    vec2 v11 = imageLoad(src_flow, c11).xy;

    vec2 up = mix(mix(v00, v10, f.x), mix(v01, v11, f.x), f.y);
    // 流幅值按分辨率倍率缩放（逐维）：k 倍分辨率对应 k 倍位移
    vec2 scale = vec2(dst_width, dst_height) / vec2(src_width, src_height);
    imageStore(dst_flow, coord, vec4(up * scale, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Flow Upsample Scale（DX12/HLSL，R1 倍率自适应变体）
// 与 k_flow_upsample_scale_glsl 语义一致
// register: u0=src_flow, u1=dst_flow
// cbuffer b0 (FlowUpsampleParams)：与 k_flow_upsample_hlsl 同序（8 个 int）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_upsample_scale_hlsl = R"(
RWTexture2D<float2> src_flow : register(u0);
RWTexture2D<float2> dst_flow : register(u1);

cbuffer FlowUpsampleParams : register(b0) {
    int src_width;
    int src_height;
    int dst_width;
    int dst_height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
};

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 倍率自适应采样坐标（像素中心对齐），双线性 4 邻域
    float2 s = (float2(coord) + 0.5) * float2(src_width, src_height)
               / float2(dst_width, dst_height) - 0.5;
    int2 p0 = int2(floor(s));
    float2 f = frac(s);

    int2 c00 = clamp(p0,               int2(0, 0), int2(src_width-1, src_height-1));
    int2 c10 = clamp(p0 + int2(1, 0),  int2(0, 0), int2(src_width-1, src_height-1));
    int2 c01 = clamp(p0 + int2(0, 1),  int2(0, 0), int2(src_width-1, src_height-1));
    int2 c11 = clamp(p0 + int2(1, 1),  int2(0, 0), int2(src_width-1, src_height-1));

    float2 v00 = src_flow[c00];
    float2 v10 = src_flow[c10];
    float2 v01 = src_flow[c01];
    float2 v11 = src_flow[c11];

    float2 up = lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y);
    // 流幅值按分辨率倍率缩放（逐维）
    float2 scale = float2(dst_width, dst_height) / float2(src_width, src_height);
    dst_flow[coord] = up * scale;
}
)";

} // namespace CV::gpu::shaders
