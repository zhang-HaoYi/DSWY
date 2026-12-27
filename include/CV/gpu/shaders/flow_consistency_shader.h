// flow_consistency_shader.h - 光流前后向一致性可见性图计算着色器
// （GLSL + HLSL，R10 新增）
//
// 职责：
// - 前后向光流一致性检测：对正向流每像素 p，取 f = flow_fwd[p]，目标点
//   q = p + f（clamp 到整图边界后）对 flow_bwd 做手动双线性采样得 bwd_q，
//   一致性误差 err = length(f + bwd_q)——理想光流下反向量相加为 0（f 遮挡/
//   边界失配处 err 显著增大）；vis 按软坡度线性衰减写 vis_map[p].x：
//   err ≤ k_vis_err_low 全可靠（1.0）、≥ k_vis_err_high 全不可靠（0.0）、
//   中间线性过渡
// - 反向分支完全对称：f' = flow_bwd[p]，对 flow_fwd 在 p + f' 双线性采样，
//   误差同式计算 vis 写 vis_map[p].y（单 pass 一次 dispatch 同时产出正反
//   两通道可见性，3 个绑定各司其职，无批内写读依赖）
// - 输出单张 rg16f（R13：原两张 r32f 合并，x=vis_fwd/y=vis_bwd——下游
//   ⑦¾ vis 中值批复用同格式算子 flow_median，需 RG 双通道打包；R2 光流链
//   全链半精度 rg32f→rg16f，FP16 存储、FP32 计算；rg16f 的
//   UAV load 依赖 TypedUAVLoadAdditionalFormats，调用方以同一 flag 门控
//   occlusion_aware）
// - 动机（R10）：blend 固定权重无视遮挡，运动边缘处前后向两张补偿图内容
//   互斥（前向补偿图里被遮挡区域来自错误的源像素），混合后边缘沿运动方向
//   拖成长条（"面条"）；可见性图供遮挡感知混合按可见性自适应权重。
//   软坡度而非二值硬阈值：边缘像素 err 逐帧抖动，二值 vis 在 0/1 间跳变 +
//   blend 归一化权重随 vis 突变产生果冻感（R10 实测修复），线性衰减使
//   权重随误差平滑过渡
// - 采样 clamp 到整图边界 [0, width-1] × [0, height-1]（与光流/中值着色器
//   clamp 逻辑一致——注意是整图边界不是 tile 边界）
// - 输出 rg16f（R2 全链半精度；DX12 非保证 typed UAV load 格式，依赖可选
//   特性 TypedUAVLoadAdditionalFormats，调用方与流读取同一 flag 门控）
// - 读流依赖 DX12 可选特性 TypedUAVLoadAdditionalFormats（调用方已用
//   同一 flag 门控，着色器内不管）
// - tile 窗口切分：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高；tile 窗口覆盖整图时与整图单次 dispatch
//   完全等价
//
// binding 布局（image2D）：
//   GLSL: [0] = flow_fwd    （rg16f，正向光流，可读不写）
//         [1] = flow_bwd    （rg16f，反向光流，可读不写）
//         [2] = vis_map     （rg16f，可见性图 x=vis_fwd/y=vis_bwd，writeonly；
//                             R13 由两张 r32f 合并为单张——下游 vis 中值批复用
//                             同格式算子 flow_median 需 RG 双通道打包）
//   HLSL: u0 = flow_fwd, u1 = flow_bwd, u2 = vis_map
//   （DX12 侧 flow_fwd/flow_bwd 读与 vis_map 读写均为 R16G16_FLOAT UAV，
//   依赖可选特性 TypedUAVLoadAdditionalFormats，与 median/refine/upsample
//   读流同一约束）
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序
//   严格一致，6 个全 int（无 float 参数）：
//     1_0=width, 1_1=height, 1_2=tile_offset_x, 1_3=tile_offset_y,
//     1_4=tile_end_x, 1_5=tile_end_y
//   HLSL cbuffer b0 (FlowConsistencyParams)：6 个 int 同序
//   【约束】width/height 为流场/可见性图整图尺寸（采样 clamp 边界）；
//   【约束】tile_offset 为 tile 左上角全局坐标，tile_end 为右下开区间边界
//           （tile_end 须与整图边界取 min；tile 宽高 ≤ 0 时调用方回退整图单 tile）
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
// Flow Consistency（GLSL 430，R10 前后向流一致性可见性图，R13 输出合单张
// rg16f（R2 半精度））
// binding: [0]=flow_fwd, [1]=flow_bwd, [2]=vis_map（x=vis_fwd/y=vis_bwd）
// push_constants: [1_0]=width, [1_1]=height, [1_2]=tile_offset_x,
//   [1_3]=tile_offset_y, [1_4]=tile_end_x, [1_5]=tile_end_y
//   （6 个全 int，无 float 参数）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_consistency_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rg16f, binding = 0) uniform readonly image2D flow_fwd;
layout(rg16f, binding = 1) uniform readonly image2D flow_bwd;
layout(rg16f, binding = 2) uniform writeonly image2D vis_map;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // tile_offset_x
uniform int push_constant_1_3;  // tile_offset_y
uniform int push_constant_1_4;  // tile_end_x
uniform int push_constant_1_5;  // tile_end_y

// 可靠度软坡度阈值（像素单位，可调）：err = |fwd + bwd_at_target| 为前后向
// 一致性误差——err ≤ k_vis_err_low 全可靠（vis=1）、≥ k_vis_err_high 全不可靠
//（vis=0）、中间线性衰减（vis = (high-err)/(high-low) clamp 到 [0,1]）。
// 二值硬阈值会在边缘像素逐帧 0/1 跳变 + blend 权重突变产生果冻感，软坡度
// 使权重随误差平滑过渡
const float k_vis_err_low = 0.5;
const float k_vis_err_high = 2.0;

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int tile_offset_x = push_constant_1_2;
    int tile_offset_y = push_constant_1_3;
    int tile_end_x = push_constant_1_4;
    int tile_end_y = push_constant_1_5;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 正向分支：f = flow_fwd[p]，对 flow_bwd 在 p + f 双线性采样（仿
    // motion_compensate 的 4 邻域 imageLoad + mix 写法）
    vec2 f = imageLoad(flow_fwd, coord).xy;
    vec2 target = clamp(vec2(coord) + f, vec2(0.0), vec2(width-1, height-1));
    ivec2 p0 = ivec2(floor(target));
    vec2 frac_v = fract(target);
    vec2 b00 = imageLoad(flow_bwd, clamp(p0, ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 b10 = imageLoad(flow_bwd, clamp(p0 + ivec2(1, 0), ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 b01 = imageLoad(flow_bwd, clamp(p0 + ivec2(0, 1), ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 b11 = imageLoad(flow_bwd, clamp(p0 + ivec2(1, 1), ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 bwd_q = mix(mix(b00, b10, frac_v.x), mix(b01, b11, frac_v.x), frac_v.y);
    float err_fwd = length(f + bwd_q);
    float vis_fwd = clamp((k_vis_err_high - err_fwd) /
                          (k_vis_err_high - k_vis_err_low), 0.0, 1.0);

    // 反向分支（对称）：f' = flow_bwd[p]，对 flow_fwd 在 p + f' 双线性采样
    vec2 f_bwd = imageLoad(flow_bwd, coord).xy;
    vec2 target_bwd = clamp(vec2(coord) + f_bwd, vec2(0.0), vec2(width-1, height-1));
    ivec2 p0_bwd = ivec2(floor(target_bwd));
    vec2 frac_bwd = fract(target_bwd);
    vec2 f00 = imageLoad(flow_fwd, clamp(p0_bwd, ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 f10 = imageLoad(flow_fwd, clamp(p0_bwd + ivec2(1, 0), ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 f01 = imageLoad(flow_fwd, clamp(p0_bwd + ivec2(0, 1), ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 f11 = imageLoad(flow_fwd, clamp(p0_bwd + ivec2(1, 1), ivec2(0), ivec2(width-1, height-1))).xy;
    vec2 fwd_q = mix(mix(f00, f10, frac_bwd.x), mix(f01, f11, frac_bwd.x), frac_bwd.y);
    float err_bwd = length(f_bwd + fwd_q);
    float vis_bwd = clamp((k_vis_err_high - err_bwd) /
                          (k_vis_err_high - k_vis_err_low), 0.0, 1.0);
    // 正反两通道一次写入（x=vis_fwd/y=vis_bwd）
    imageStore(vis_map, coord, vec4(vis_fwd, vis_bwd, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Flow Consistency（DX12/HLSL，R10，R13 输出合单张 rg16f（R2 半精度））
// 与 k_flow_consistency_glsl 语义一致
// register: u0=flow_fwd, u1=flow_bwd, u2=vis_map（x=vis_fwd/y=vis_bwd）
// cbuffer b0 (FlowConsistencyParams)：width, height, tile_offset_x,
//   tile_offset_y, tile_end_x, tile_end_y（6 个 int，无 float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_consistency_hlsl = R"(
RWTexture2D<float2> flow_fwd : register(u0);
RWTexture2D<float2> flow_bwd : register(u1);
RWTexture2D<float2> vis_map : register(u2);

cbuffer FlowConsistencyParams : register(b0) {
    int width;
    int height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
};

// 可靠度软坡度阈值（像素单位，可调）：err = |fwd + bwd_at_target| 为前后向
// 一致性误差——err ≤ k_vis_err_low 全可靠（vis=1）、≥ k_vis_err_high 全不可靠
//（vis=0）、中间线性衰减（vis = (high-err)/(high-low) clamp 到 [0,1]）。
// 二值硬阈值会在边缘像素逐帧 0/1 跳变 + blend 权重突变产生果冻感，软坡度
// 使权重随误差平滑过渡
static const float k_vis_err_low = 0.5f;
static const float k_vis_err_high = 2.0f;

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 正向分支：f = flow_fwd[p]，对 flow_bwd 在 p + f 双线性采样（仿
    // motion_compensate 的 4 邻域读取 + lerp 写法）
    float2 f = flow_fwd[coord];
    float2 target = clamp(float2(coord) + f, float2(0.0, 0.0), float2(width-1, height-1));
    int2 p0 = int2(floor(target));
    float2 frac_v = frac(target);
    float2 b00 = flow_bwd[clamp(p0, int2(0, 0), int2(width-1, height-1))];
    float2 b10 = flow_bwd[clamp(p0 + int2(1, 0), int2(0, 0), int2(width-1, height-1))];
    float2 b01 = flow_bwd[clamp(p0 + int2(0, 1), int2(0, 0), int2(width-1, height-1))];
    float2 b11 = flow_bwd[clamp(p0 + int2(1, 1), int2(0, 0), int2(width-1, height-1))];
    float2 bwd_q = lerp(lerp(b00, b10, frac_v.x), lerp(b01, b11, frac_v.x), frac_v.y);
    float err_fwd = length(f + bwd_q);
    float vis_fwd = clamp((k_vis_err_high - err_fwd) /
                          (k_vis_err_high - k_vis_err_low), 0.0f, 1.0f);

    // 反向分支（对称）：f' = flow_bwd[p]，对 flow_fwd 在 p + f' 双线性采样
    float2 f_bwd = flow_bwd[coord];
    float2 target_bwd = clamp(float2(coord) + f_bwd, float2(0.0, 0.0), float2(width-1, height-1));
    int2 p0_bwd = int2(floor(target_bwd));
    float2 frac_bwd = frac(target_bwd);
    float2 f00 = flow_fwd[clamp(p0_bwd, int2(0, 0), int2(width-1, height-1))];
    float2 f10 = flow_fwd[clamp(p0_bwd + int2(1, 0), int2(0, 0), int2(width-1, height-1))];
    float2 f01 = flow_fwd[clamp(p0_bwd + int2(0, 1), int2(0, 0), int2(width-1, height-1))];
    float2 f11 = flow_fwd[clamp(p0_bwd + int2(1, 1), int2(0, 0), int2(width-1, height-1))];
    float2 fwd_q = lerp(lerp(f00, f10, frac_bwd.x), lerp(f01, f11, frac_bwd.x), frac_bwd.y);
    float err_bwd = length(f_bwd + fwd_q);
    float vis_bwd = clamp((k_vis_err_high - err_bwd) /
                          (k_vis_err_high - k_vis_err_low), 0.0f, 1.0f);
    // 正反两通道一次写入（x=vis_fwd/y=vis_bwd）
    vis_map[coord] = float2(vis_fwd, vis_bwd);
}
)";

} // namespace CV::gpu::shaders
