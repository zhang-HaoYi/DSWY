// flow_median_shader.h - rg16f 二维向量场 3×3 中值滤波计算着色器
// （GLSL + HLSL，R8 新增；R13 泛化命名：本算子对任意 rg16f 场通用——
// 光流场、R13 的可见性图（x=vis_fwd/y=vis_bwd）均适用，代码无「仅光流」
// 硬编码语义，仅注释曾写死「光流」；R2 光流链全链 rg32f→rg16f 半精度化，
// FP16 存储、FP32 计算，带宽减半）
//
// 职责：
// - 3×3 邻域中值滤波 rg16f 二维向量场（edge-preserving 去噪）：x/y 两分量各自
//   独立取中值——将 9 个采样的 x 分量做 9 元素插入排序升序取中间元素
//   （索引 4），y 分量同样独立排序取中值，两分量排序互不影响（与
//   "对 9 个 vec2 按 x 排序取中、按 y 排序取中"语义一致，实现取分量独立
//   排序这一最简清晰形式，注释见 median9）
// - 动机（R8 实机反馈）：块匹配光流为整数量化 + 每像素独立 SAD，存在孤立
//   噪点，经 warp 双线性采样放大后表现为边缘抖动；中值滤波保边去噪后
//   的光流再进 warp（只对 L0 最终层做一次，中间层不做，省成本）。
//   R13 起亦用于可见性图 visMap（⑦¾ 批）：消除遮挡边界逐像素 vis 跳变
// - 邻域采样 clamp 到整图边界 [0, width-1] × [0, height-1]（与光流着色器
//   采样 clamp 逻辑一致——注意是整图边界不是 tile 边界）
// - 输出：中值后的 vec2 经 rg16f 存储（GLSL 写 vec4(median, 0, 1)，
//   HLSL 直接写 float2）
// - tile 窗口切分：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高；整图纹理常驻时邻域 clamp 天然全局正确，
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// binding 布局（image2D）：
//   GLSL: [0] = src_flow（rg16f，输入向量场，可读不写）
//         [1] = dst_flow（rg16f，输出向量场，writeonly）
//   HLSL: u0 = src_flow, u1 = dst_flow
//   （DX12 侧 src_flow 为 R16G16_FLOAT UAV load，依赖可选特性
//   TypedUAVLoadAdditionalFormats，与 refine/upsample 读流同一约束）
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序
//   严格一致，6 个全 int（无 float 参数）：
//     1_0=width, 1_1=height, 1_2=tile_offset_x, 1_3=tile_offset_y,
//     1_4=tile_end_x, 1_5=tile_end_y
//   HLSL cbuffer b0 (FlowMedianParams)：6 个 int 同序
//   【约束】width/height 为向量场整图尺寸（邻域采样 clamp 边界）；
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
// Flow Median（GLSL 430，R8 rg16f 向量场 3×3 中值滤波）
// binding: [0]=src_flow, [1]=dst_flow
// push_constants: [1_0]=width, [1_1]=height, [1_2]=tile_offset_x,
//   [1_3]=tile_offset_y, [1_4]=tile_end_x, [1_5]=tile_end_y
//   （6 个全 int，无 float 参数）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_median_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(rg16f, binding = 0) uniform image2D src_flow;
layout(rg16f, binding = 1) uniform writeonly image2D dst_flow;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // tile_offset_x
uniform int push_constant_1_3;  // tile_offset_y
uniform int push_constant_1_4;  // tile_end_x
uniform int push_constant_1_5;  // tile_end_y

// 9 元素插入排序升序后取中间元素（索引 4）= 中值；
// x/y 两分量各自独立调用本函数（两分量排序互不影响）
float median9(float v[9]) {
    for (int i = 1; i < 9; ++i) {
        float key = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > key) {
            v[j + 1] = v[j];
            --j;
        }
        v[j + 1] = key;
    }
    return v[4];
}

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int tile_offset_x = push_constant_1_2;
    int tile_offset_y = push_constant_1_3;
    int tile_end_x = push_constant_1_4;
    int tile_end_y = push_constant_1_5;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 3×3 邻域采样，clamp 到整图边界（与光流着色器采样 clamp 逻辑一致）
    float nx[9];
    float ny[9];
    int idx = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            ivec2 p = clamp(coord + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));
            vec2 f = imageLoad(src_flow, p).xy;
            nx[idx] = f.x;
            ny[idx] = f.y;
            ++idx;
        }
    }

    vec2 median = vec2(median9(nx), median9(ny));
    imageStore(dst_flow, coord, vec4(median, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Flow Median（DX12/HLSL，R8）
// 与 k_flow_median_glsl 语义一致
// register: u0=src_flow, u1=dst_flow
// cbuffer b0 (FlowMedianParams)：width, height, tile_offset_x,
//   tile_offset_y, tile_end_x, tile_end_y（6 个 int，无 float）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_flow_median_hlsl = R"(
RWTexture2D<float2> src_flow : register(u0);
RWTexture2D<float2> dst_flow : register(u1);

cbuffer FlowMedianParams : register(b0) {
    int width;
    int height;
    int tile_offset_x;
    int tile_offset_y;
    int tile_end_x;
    int tile_end_y;
};

// 9 元素插入排序升序后取中间元素（索引 4）= 中值；
// x/y 两分量各自独立调用本函数（两分量排序互不影响）
float median9(float v[9]) {
    for (int i = 1; i < 9; ++i) {
        float key = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > key) {
            v[j + 1] = v[j];
            --j;
        }
        v[j + 1] = key;
    }
    return v[4];
}

[numthreads(16, 16, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    // 3×3 邻域采样，clamp 到整图边界（与光流着色器采样 clamp 逻辑一致）
    float nx[9];
    float ny[9];
    int idx = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            int2 p = clamp(coord + int2(dx, dy), int2(0, 0), int2(width-1, height-1));
            float2 f = src_flow[p];
            nx[idx] = f.x;
            ny[idx] = f.y;
            ++idx;
        }
    }

    dst_flow[coord] = float2(median9(nx), median9(ny));
}
)";

} // namespace CV::gpu::shaders
