// frame_blend_occlusion_shader.h - 遮挡感知帧加权混合计算着色器
// （GLSL + HLSL，R10 新增）
//
// 职责：
// - 两帧逐像素加权混合（R9 固定权重的遮挡感知扩展）：每输出像素一线程，
//   权重不再固定 (1-t, t)，而是按可见性图自适应：
//     vis1 = vis_map[coord].x——coord 处像素的前向光流可靠度（前后向流一致性
//         软值 0..1，由一致性着色器产出并经 3×3 中值滤波，R13 起单张
//         rg16f（R2 半精度））
//     vis2 = vis_map[coord].y——同理为反向光流可靠度
//     w1 = (1-t)*vis1, w2 = t*vis2, sum = w1+w2；
//     sum < 1e-4（双侧 vis 均趋 0，如双向遮挡）回退 w1=1-t, w2=t 再归一化
//         ——数学上与 R9 固定权重混合完全一致（sum=1），保证最坏情况不劣于
//         原行为
//     out = (w1*c1 + w2*c2) / sum（w1/w2 先归一化再与 c1/c2 相加，回退时
//     w1/sum = 1-t、w2/sum = t，两支数学一致）
// - 动机（R10）：运动边缘处前后向两张补偿图内容互斥（一侧来自被遮挡的
//   错误源像素），固定权重混合使边缘沿运动方向拖成长条（"面条"）；
//   可见性权重将被遮挡侧权重压低，边缘主要取未遮挡侧内容
// - vis 在 coord 直读（不做经 s1 = coord + flow*t 的间接采样）：warp 用的
//   就是 coord 处的流，光流可靠度同样定义在 coord 处像素上——间接采样在
//   运动边缘处与实际所用流错位 1~2px，门控与内容错配致碎片化（R10 修复轮
//   修复；原双线性采样 helper 已删）
// - 输入 vis_map 为单张 rg16f（R13：原两张 r32f 合并，x=vis_fwd/y=vis_bwd；
//   R2 光流链全链半精度；rg16f 的 UAV load 依赖 TypedUAVLoadAdditionalFormats，
//   调用方与一致性/vis 中值批用同一 flag 门控）
// - 纯逐像素操作，无邻域采样，各图坐标一一对应（同 R9 frame_blend）
// - tile 窗口切分：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高；tile 窗口覆盖整图时与整图单次 dispatch
//   完全等价
//
// binding 布局（image2D）：
//   GLSL: [0] = frame1    （rgba8，前向补偿帧 warp(prev,flow_fwd,t)，readonly）
//         [1] = frame2    （rgba8，反向补偿帧 warp(curr,flow_bwd,1-t)，readonly）
//         [2] = vis_map   （rg16f，可见性图 x=vis_fwd/y=vis_bwd，readonly；
//                           R13 起为 ⑦¾ 中值滤波后的输出）
//         [3] = output_frame（rgba8，writeonly）
//   HLSL: u0 = frame1, u1 = frame2, u2 = vis_map, u3 = output_frame
//   （R10 修复轮移除 flow_fwd/flow_bwd 绑定：光流场不再被本着色器读取，
//   可靠度已由一致性着色器编码进 vis 图）
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序
//   严格一致，7 个参数（6 int + 1 float）：
//     1_0=width, 1_1=height, 1_2=tile_offset_x, 1_3=tile_offset_y,
//     1_4=tile_end_x, 1_5=tile_end_y, 1_6=time_ratio（float 的 uint32 位表示）
//   HLSL cbuffer b0 (BlendOcclusionParams)：6 个 int（width/height + tile 4
//   参数，int 全部在前）+ 1 个 float（time_ratio 收尾）
//   【约束】push_constant_1_N 全部为 int 类型（float 参数以 uint32 位表示传入、
//           着色器内 intBitsToFloat 还原）；
//   【约束】width/height 为帧/可见性图整图尺寸（像素，各图尺寸须一致）；
//   【约束】time_ratio ∈ [0,1] 为插值时刻比例；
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
// Frame Blend Occlusion（GLSL 430，R10 遮挡感知帧混合，R13 vis 合单张
// rg16f（R2 半精度））
// binding: [0]=frame1, [1]=frame2, [2]=vis_map（x=vis_fwd/y=vis_bwd）,
//          [3]=output_frame
// push_constants: [1_0]=width, [1_1]=height, [1_2]=tile_offset_x,
//   [1_3]=tile_offset_y, [1_4]=tile_end_x, [1_5]=tile_end_y,
//   [1_6]=time_ratio（float 的 uint32 位表示）,
//   [1_7]=hole_filling（0/1，R3 空洞填充开关）,
//   [1_8]=edge_aware_blend（0/1，R3 边缘感知软切换开关）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_frame_blend_occlusion_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rgba8, binding = 0) uniform readonly image2D frame1;
layout(rgba8, binding = 1) uniform readonly image2D frame2;
layout(rg16f, binding = 2) uniform readonly image2D vis_map;
layout(rgba8, binding = 3) uniform writeonly image2D output_frame;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // tile_offset_x
uniform int push_constant_1_3;  // tile_offset_y
uniform int push_constant_1_4;  // tile_end_x
uniform int push_constant_1_5;  // tile_end_y
uniform int push_constant_1_6;  // time_ratio (float的uint32位表示)
uniform int push_constant_1_7;  // hole_filling (0/1, R3空洞填充开关)
uniform int push_constant_1_8;  // edge_aware_blend (0/1, R3边缘感知软切换开关)

// 边缘感知色差阈值（R3，可调）：d = |c1-c2|/255，d ≥ high（跨物体边缘）时
// 完全用胜者，d ≤ low（平滑区）时完全用归一混合，中间 smoothstep 过渡
static const float k_edge_diff_low = 0.10;
static const float k_edge_diff_high = 0.25;

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int tile_offset_x = push_constant_1_2;
    int tile_offset_y = push_constant_1_3;
    int tile_end_x = push_constant_1_4;
    int tile_end_y = push_constant_1_5;
    int time_ratio_bits = push_constant_1_6;
    float time_ratio = intBitsToFloat(time_ratio_bits);
    int hole_filling = push_constant_1_7;
    int edge_aware_blend = push_constant_1_8;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 前向光流可靠度：coord 直读 vis_map.x——warp 用的就是 coord 处的
    // flow_fwd，可靠度同定义在 coord 处像素上（经源点间接采样会与实际所用
    // 流错位致碎片化）；vis 已由 ⑦¾ 批 3×3 中值滤波（空间平滑去孤立翻转）
    float vis1 = imageLoad(vis_map, coord).x;
    // 反向光流可靠度：同理 coord 直读 vis_map.y
    float vis2 = imageLoad(vis_map, coord).y;

    // 可见性自适应权重：被遮挡侧权重压低；双侧 vis 均趋 0（sum < 1e-4）回退
    // 固定权重 (1-t, t)，归一化后与 R9 固定权重混合数学一致
    float w1 = (1.0 - time_ratio) * vis1;
    float w2 = time_ratio * vis2;
    float sum = w1 + w2;
    if (sum < 1e-4) {
        w1 = 1.0 - time_ratio;
        w2 = time_ratio;
        sum = w1 + w2;
    }

    vec4 c1 = imageLoad(frame1, coord);
    vec4 c2 = imageLoad(frame2, coord);

    // R3 空洞填充：warp alpha 有效性标记（0..1）按权重衰减后归一化；
    // 开关关闭时跳过（a 恒按 1 参与，w1/w2 不变——与现行行为等价）
    float a1 = (hole_filling != 0) ? c1.a : 1.0;
    float a2 = (hole_filling != 0) ? c2.a : 1.0;
    w1 *= a1;
    w2 *= a2;
    sum = w1 + w2;
    // 双侧皆空洞 → 回退固定权重原样混合兜底（仅空洞填充开启时可达：
    // hole_filling 关闭时 alpha 不参与，sum ≥ 1e-4 恒走归一化分支，
    // 与旧行为逐位一致——归一化运算顺序 c1·(w1/sum) 与旧实现严格相同）
    vec3 mixed;
    if (hole_filling != 0 && sum < 1e-3) {
        mixed = clamp((1.0 - time_ratio) * c1.rgb + time_ratio * c2.rgb, 0.0, 1.0);
    } else {
        float w1n = w1 / sum;
        float w2n = w2 / sum;
        mixed = clamp(c1.rgb * w1n + c2.rgb * w2n, 0.0, 1.0);
    }

    // R3 边缘感知软切换：两补偿帧色差大（跨物体运动边缘/遮挡边界）时权重
    // 向 vis 更高侧的胜者偏移，平滑区维持归一混合，避免跨边缘交叉混色；
    // 开关关闭时 conf 不参与（color = mixed，与归一混合现行行为一致）
    vec3 color = mixed;
    if (edge_aware_blend != 0) {
        float d = length(c1.rgb - c2.rgb) / 255.0;
        float conf = 1.0 - smoothstep(k_edge_diff_low, k_edge_diff_high, d);
        vec3 dominant = (w1 >= w2) ? c1.rgb : c2.rgb;
        color = clamp(mix(dominant, mixed, conf), 0.0, 1.0);
    }

    imageStore(output_frame, coord, vec4(color, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Frame Blend Occlusion（DX12/HLSL，R10，R13 vis 合单张 rg16f（R2 半精度））
// 与 k_frame_blend_occlusion_glsl 语义一致
// register: u0=frame1, u1=frame2, u2=vis_map（x=vis_fwd/y=vis_bwd）,
//           u3=output_frame
// cbuffer b0 (BlendOcclusionParams)：width, height, tile_offset_x,
//   tile_offset_y, tile_end_x, tile_end_y（6 个 int）+ time_ratio（float）
//   + hole_filling（int，R3 空洞填充开关）+ edge_aware_blend（int，R3 边缘
//   感知软切换开关）——与 GLSL 1_0..1_8 顺序严格一致
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_frame_blend_occlusion_hlsl = R"(
RWTexture2D<float4> frame1 : register(u0);
RWTexture2D<float4> frame2 : register(u1);
RWTexture2D<float2> vis_map : register(u2);
RWTexture2D<float4> output_frame : register(u3);

cbuffer BlendOcclusionParams : register(b0) {
    int width;
    int height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
    float time_ratio;
    int hole_filling;
    int edge_aware_blend;
};

// 边缘感知色差阈值（R3，可调）：d = |c1-c2|/255，d ≥ high（跨物体边缘）时
// 完全用胜者，d ≤ low（平滑区）时完全用归一混合，中间 smoothstep 过渡
static const float k_edge_diff_low = 0.10;
static const float k_edge_diff_high = 0.25;

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 前向光流可靠度：coord 直读 vis_map.x——warp 用的就是 coord 处的
    // flow_fwd，可靠度同定义在 coord 处像素上（经源点间接采样会与实际所用
    // 流错位致碎片化）；vis 已由 ⑦¾ 批 3×3 中值滤波（空间平滑去孤立翻转）
    float vis1 = vis_map[coord].x;
    // 反向光流可靠度：同理 coord 直读 vis_map.y
    float vis2 = vis_map[coord].y;

    // 可见性自适应权重：被遮挡侧权重压低；双侧 vis 均趋 0（sum < 1e-4）回退
    // 固定权重 (1-t, t)，归一化后与 R9 固定权重混合数学一致
    float w1 = (1.0 - time_ratio) * vis1;
    float w2 = time_ratio * vis2;
    float sum = w1 + w2;
    if (sum < 1e-4) {
        w1 = 1.0 - time_ratio;
        w2 = time_ratio;
        sum = w1 + w2;
    }

    float4 c1 = frame1[coord];
    float4 c2 = frame2[coord];

    // R3 空洞填充：warp alpha 有效性标记（0..1）按权重衰减后归一化；
    // 开关关闭时跳过（a 恒按 1 参与，w1/w2 不变——与现行行为等价）
    float a1 = (hole_filling != 0) ? c1.a : 1.0;
    float a2 = (hole_filling != 0) ? c2.a : 1.0;
    w1 *= a1;
    w2 *= a2;
    sum = w1 + w2;
    // 双侧皆空洞 → 回退固定权重原样混合兜底（仅空洞填充开启时可达：
    // hole_filling 关闭时 alpha 不参与，sum ≥ 1e-4 恒走归一化分支，
    // 与旧行为逐位一致——归一化运算顺序 c1·(w1/sum) 与旧实现严格相同）
    float3 mixed;
    if (hole_filling != 0 && sum < 1e-3) {
        mixed = clamp((1.0 - time_ratio) * c1.rgb + time_ratio * c2.rgb,
                      float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    } else {
        float w1n = w1 / sum;
        float w2n = w2 / sum;
        mixed = clamp(c1.rgb * w1n + c2.rgb * w2n,
                      float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    }

    // R3 边缘感知软切换：两补偿帧色差大（跨物体运动边缘/遮挡边界）时权重
    // 向 vis 更高侧的胜者偏移，平滑区维持归一混合，避免跨边缘交叉混色；
    // 开关关闭时 conf 不参与（color = mixed，与归一混合现行行为一致）
    float3 color = mixed;
    if (edge_aware_blend != 0) {
        float d = length(c1.rgb - c2.rgb) / 255.0;
        float conf = 1.0 - smoothstep(k_edge_diff_low, k_edge_diff_high, d);
        float3 dominant = (w1 >= w2) ? c1.rgb : c2.rgb;
        color = clamp(lerp(dominant, mixed, conf),
                      float3(0.0, 0.0, 0.0), float3(1.0, 1.0, 1.0));
    }

    output_frame[coord] = float4(color, 1.0);
}
)";

} // namespace CV::gpu::shaders
