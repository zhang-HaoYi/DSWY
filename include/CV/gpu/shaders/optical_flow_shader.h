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
// - 输出：vec2(best_flow)，经 rg16f 存储（GLSL 写 vec4(flow, 0, 1)，HLSL 直接写
//   float2；R2 光流链全链半精度：FP16 存储、FP32 计算，带宽减半；半精度尾数
//   10 bit 对 ±128px 位移的量化误差 < 0.01px，质量可接受）
// - tile 窗口切分（R2）：仅处理 [tile_offset, tile_end) 窗口内的输出像素，
//   dispatch 维度为 tile 宽高（大图按 tile 网格分多次 dispatch）；
//   整图纹理常驻时块匹配采样 clamp 天然全局正确，tile 无需 overlap 余量；
//   tile 窗口覆盖整图时与整图单次 dispatch 完全等价
//
// 亚像素抛物线拟合（R11）：
// - 整数最优偏移 (dx, dy) 及其最小 SAD（sad0）求得后，取 x 轴 ±1 邻域
//   sad_xm = SAD(dx-1, dy)、sad_xp = SAD(dx+1, dy)（y 轴同理），三点拟合
//   抛物线顶点作为亚像素修正：
//     denom   = sad_xm - 2·sad0 + sad_xp
//     delta_x = 0.5·(sad_xm - sad_xp) / denom，clamp 到 [-0.5, 0.5]
//   denom 不大于 k_sad_parabola_epsilon（=1e-3，着色器内部常量）时视为
//   平顶/退化，delta 直接取 0；输出流 = (dx + delta_x, dy + delta_y)
// - ±1 邻域候选越出搜索范围（full-search 的 ±search_range 边界、refine 的
//   round(init) ± search_radius 边界）时，先 clamp 回合法搜索范围再算 SAD，
//   保证 sad_xm/sad_xp 总有定义；邻域 SAD 与主循环共用同一 block_sad 实现，
//   保证拟合点与 argmin 语义逐位一致
// - flow_subpixel 开关（push constant，0/1）为 0 时整段拟合跳过
//   （省 4 次块 SAD 计算），delta 恒为 0，行为与 R10 及之前完全一致
//
// binding 布局（image2D）：
//   GLSL: [0] = prev_frame  (rgba8, readonly)
//         [1] = curr_frame  (rgba8, readonly)
//         [2] = flow_output (rg16f, writeonly，R2 全链半精度)
//   HLSL: u0 = prev_frame, u1 = curr_frame, u2 = flow_output
//
// push_constant / cbuffer 约束：
//   GLSL: uniform 必须命名为 push_constant_1_N，N 与 HLSL cbuffer 字段顺序严格一致：
//     1_0=width, 1_1=height, 1_2=block_size, 1_3=tile_offset_x, 1_4=tile_offset_y,
//     1_5=tile_end_x, 1_6=tile_end_y, 1_7=max_disp（float 的 uint32 位表示）,
//     1_8=flow_subpixel（0/1，R11 亚像素抛物线拟合开关）
//   HLSL cbuffer b0 (FlowParams)：7 个 int（width/height/block_size + tile 4 参数，
//   int 全部在前）+ 1 个 float（max_disp）+ 1 个 int（flow_subpixel 收尾）
//   【约束】push_constant_1_N 全部为 int 类型（float 参数以 uint32 位表示传入、
//           着色器内 intBitsToFloat 还原）；
//   【约束】width/height 为帧宽高（像素）；block_size 为匹配块边长（偶数）；
//   【约束】tile_offset 为 tile 左上角全局坐标，tile_end 为右下开区间边界
//           （tile_end 须与整图边界取 min；tile 宽高 ≤ 0 时调用方回退整图单 tile）；
//   【约束】max_disp 为最大搜索位移（像素），SAD 阈值 1e10 与拟合分母阈值
//           k_sad_parabola_epsilon = 1e-3 定义在着色器内部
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
// - 初值光流经 rg16f 可读 image（R2 全链半精度；GLSL 去掉 writeonly 的
//   imageLoad 合法；DX12 侧 rg16f 与 rg32f 同属可选特性
//   TypedUAVLoadAdditionalFormats 的保证范围，调用方已按同一 flag 门控）
// - 边界 clamp、tile 切分、SAD 阈值 1e10、输出格式均与 full-search 一致
// - 亚像素抛物线拟合（R11）与 full-search 完全一致，差异仅在合法搜索范围：
//   x 轴 [base_x - search_radius, base_x + search_radius]，y 轴同理
//
// binding 布局（image2D）：
//   GLSL: [0] = prev_level   (rgba8, readonly)
//         [1] = curr_level   (rgba8, readonly)
//         [2] = initial_flow (rg16f, 可读不写，R2 全链半精度)
//         [3] = flow_output  (rg16f, writeonly，R2 全链半精度)
//   HLSL: u0 = prev_level, u1 = curr_level, u2 = initial_flow, u3 = flow_output
//
// push_constant / cbuffer 约束：
//   GLSL: 1_0=width, 1_1=height, 1_2=block_size, 1_3=search_radius,
//         1_4=tile_offset_x, 1_5=tile_offset_y, 1_6=tile_end_x, 1_7=tile_end_y,
//         1_8=flow_subpixel（0/1，R11 亚像素抛物线拟合开关）,
//         1_9=refine_static_skip（0/1，R1 静态像素跳过开关）
//         （10 个全 int，无 float 参数）
//   HLSL cbuffer b0 (FlowRefineParams)：10 个 int 顺序与上严格一致
//   （flow_subpixel/refine_static_skip 收尾，无 float 参数）
//
// 线程映射：与 full-search 相同，local_size 8×8，coord = tile_offset + 全局 ID
//
// R1 减计算量改动：
// - SAD 早退：block_sad 增加 sad_limit 上限参数，累加中达到上限立即返回
//   （主循环传当前 min_sad、拟合段传 1e10），仅省无效累加，argmin 结果不变
// - refine 静态像素跳过（refine_static_skip）：初值光流 L1 范数 < 0.25 的
//   像素直接输出初值，跳过邻域穷举与亚像素拟合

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
// Optical Flow（GLSL 430）
// binding: [0]=prev_frame, [1]=curr_frame, [2]=flow_output
// push_constants: [1_0]=width, [1_1]=height, [1_2]=block_size,
//   [1_3]=tile_offset_x, [1_4]=tile_offset_y, [1_5]=tile_end_x,
//   [1_6]=tile_end_y, [1_7]=max_disp（float 的 uint32 位表示）,
//   [1_8]=flow_subpixel（0/1，R11 亚像素抛物线拟合开关）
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
uniform int push_constant_1_8;  // flow_subpixel (0/1, R11亚像素抛物线拟合开关)

// 亚像素抛物线拟合分母阈值：denom 不大于该值时视为平顶/退化，delta 取 0
const float k_sad_parabola_epsilon = 1e-3;

// 块匹配 SAD：prev 块（中心 coord）与 curr 块（中心 coord+disp）的
// RGB 三通道绝对差之和，块内采样坐标 clamp 到图像边界；
// sad_limit 为早退上限（R1）：SAD 单调递增，累加中一旦达到上限立即返回——
// 返回值 ≥ sad_limit ≥ 主循环当前 min_sad，比较逻辑（严格 <）天然丢弃，
// 不影响 argmin 结果（终值 < limit 的候选中途不可能触发早退）；
// 主循环传当前 min_sad，首个候选与亚像素拟合段传 1e10（等效不早退）；
// 主循环与亚像素拟合共用同一实现，保证 argmin 与拟合点语义逐位一致
float block_sad(ivec2 coord, ivec2 disp, int half_block, float sad_limit) {
    float sad = 0.0;
    for (int dy = -half_block; dy < half_block; ++dy) {
        for (int dx = -half_block; dx < half_block; ++dx) {
            ivec2 pp = clamp(coord + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));
            ivec2 cp = clamp(coord + disp + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));

            vec4 prev_p = imageLoad(prev_frame, pp);
            vec4 curr_p = imageLoad(curr_frame, cp);
            sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
            // 早退（R1）：已达上限即不可能优于当前最优候选，提前返回省剩余累加
            if (sad >= sad_limit) return sad;
        }
    }
    return sad;
}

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
    int flow_subpixel = push_constant_1_8;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    vec2 best_flow = vec2(0.0);
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int search_range = int(max_disp);

    for (int sy = -search_range; sy <= search_range; ++sy) {
        for (int sx = -search_range; sx <= search_range; ++sx) {
            // R1 SAD 早退：上限传当前 min_sad（首个候选 min_sad=1e10 等效不早退）
            float sad = block_sad(coord, ivec2(sx, sy), half_block, min_sad);

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = vec2(float(sx), float(sy));
            }
        }
    }

    // 亚像素抛物线拟合（R11）：整数最优 (bx,by) 与 x/y 轴 ±1 邻域 SAD 拟合
    // 抛物线顶点 delta = 0.5·(sad_m - sad_p) / (sad_m - 2·sad0 + sad_p)，
    // clamp 到 [-0.5, 0.5]；±1 候选越出 ±search_range 搜索范围时先 clamp 回
    // 合法范围再算 SAD（保证 sad_m/sad_p 总有定义）；denom 过小（平顶/退化）
    // 时 delta 取 0；开关关闭时跳过整段（省 4 次块 SAD），delta 恒为 0
    if (flow_subpixel != 0) {
        int bx = int(best_flow.x);
        int by = int(best_flow.y);
        float sad0 = min_sad;
        // 拟合段传 1e10 不早退（R1）：不影响 argmin，保持 R11 拟合语义不变
        float sad_xm = block_sad(coord, ivec2(clamp(bx - 1, -search_range, search_range), by), half_block, 1e10);
        float sad_xp = block_sad(coord, ivec2(clamp(bx + 1, -search_range, search_range), by), half_block, 1e10);
        float sad_ym = block_sad(coord, ivec2(bx, clamp(by - 1, -search_range, search_range)), half_block, 1e10);
        float sad_yp = block_sad(coord, ivec2(bx, clamp(by + 1, -search_range, search_range)), half_block, 1e10);

        float denom_x = sad_xm - 2.0 * sad0 + sad_xp;
        float denom_y = sad_ym - 2.0 * sad0 + sad_yp;
        float delta_x = (denom_x > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_xm - sad_xp) / denom_x, -0.5, 0.5) : 0.0;
        float delta_y = (denom_y > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_ym - sad_yp) / denom_y, -0.5, 0.5) : 0.0;
        best_flow = vec2(float(bx) + delta_x, float(by) + delta_y);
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
//   + flow_subpixel（int，R11 亚像素拟合开关）——与 GLSL 1_0..1_8 顺序严格一致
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
    int flow_subpixel;
};

// 亚像素抛物线拟合分母阈值：denom 不大于该值时视为平顶/退化，delta 取 0
static const float k_sad_parabola_epsilon = 1e-3;

// 块匹配 SAD：prev 块（中心 coord）与 curr 块（中心 coord+disp）的
// RGB 三通道绝对差之和，块内采样坐标 clamp 到图像边界；
// sad_limit 为早退上限（R1）：SAD 单调递增，累加中一旦达到上限立即返回——
// 返回值 ≥ sad_limit ≥ 主循环当前 min_sad，比较逻辑（严格 <）天然丢弃，
// 不影响 argmin 结果（终值 < limit 的候选中途不可能触发早退）；
// 主循环传当前 min_sad，首个候选与亚像素拟合段传 1e10（等效不早退）；
// 主循环与亚像素拟合共用同一实现，保证 argmin 与拟合点语义逐位一致
float block_sad(int2 coord, int2 disp, int half_block, float sad_limit) {
    float sad = 0.0;
    for (int dy = -half_block; dy < half_block; ++dy) {
        for (int dx = -half_block; dx < half_block; ++dx) {
            int2 pp = clamp(coord + int2(dx, dy), int2(0, 0), int2(width-1, height-1));
            int2 cp = clamp(coord + disp + int2(dx, dy), int2(0, 0), int2(width-1, height-1));

            float4 prev_p = prev_frame[pp];
            float4 curr_p = curr_frame[cp];
            sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
            // 早退（R1）：已达上限即不可能优于当前最优候选，提前返回省剩余累加
            if (sad >= sad_limit) return sad;
        }
    }
    return sad;
}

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
            // R1 SAD 早退：上限传当前 min_sad（首个候选 min_sad=1e10 等效不早退）
            float sad = block_sad(coord, int2(sx, sy), half_block, min_sad);

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = float2(float(sx), float(sy));
            }
        }
    }

    // 亚像素抛物线拟合（R11）：整数最优 (bx,by) 与 x/y 轴 ±1 邻域 SAD 拟合
    // 抛物线顶点 delta = 0.5·(sad_m - sad_p) / (sad_m - 2·sad0 + sad_p)，
    // clamp 到 [-0.5, 0.5]；±1 候选越出 ±search_range 搜索范围时先 clamp 回
    // 合法范围再算 SAD（保证 sad_m/sad_p 总有定义）；denom 过小（平顶/退化）
    // 时 delta 取 0；开关关闭时跳过整段（省 4 次块 SAD），delta 恒为 0
    if (flow_subpixel != 0) {
        int bx = (int)best_flow.x;
        int by = (int)best_flow.y;
        float sad0 = min_sad;
        // 拟合段传 1e10 不早退（R1）：不影响 argmin，保持 R11 拟合语义不变
        float sad_xm = block_sad(coord, int2(clamp(bx - 1, -search_range, search_range), by), half_block, 1e10);
        float sad_xp = block_sad(coord, int2(clamp(bx + 1, -search_range, search_range), by), half_block, 1e10);
        float sad_ym = block_sad(coord, int2(bx, clamp(by - 1, -search_range, search_range)), half_block, 1e10);
        float sad_yp = block_sad(coord, int2(bx, clamp(by + 1, -search_range, search_range)), half_block, 1e10);

        float denom_x = sad_xm - 2.0 * sad0 + sad_xp;
        float denom_y = sad_ym - 2.0 * sad0 + sad_yp;
        float delta_x = (denom_x > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_xm - sad_xp) / denom_x, -0.5, 0.5) : 0.0;
        float delta_y = (denom_y > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_ym - sad_yp) / denom_y, -0.5, 0.5) : 0.0;
        best_flow = float2((float)bx + delta_x, (float)by + delta_y);
    }

    flow_output[coord] = best_flow;
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Optical Flow Refine（GLSL 430，R4 金字塔细化）
// 与 k_optical_flow_glsl 的差异：候选范围收窄为初值 ±search_radius，
// 初值来自 binding[2]（上层 flow ×2 上采样结果），binding[3] 为输出；
// 亚像素抛物线拟合（R11）与 full-search 一致，合法范围为
// [base - search_radius, base + search_radius]
// binding: [0]=prev_level, [1]=curr_level, [2]=initial_flow, [3]=flow_output
// push_constants: [1_0]=width, [1_1]=height, [1_2]=block_size, [1_3]=search_radius,
//   [1_4]=tile_offset_x, [1_5]=tile_offset_y, [1_6]=tile_end_x, [1_7]=tile_end_y,
//   [1_8]=flow_subpixel（0/1，R11 亚像素抛物线拟合开关）,
//   [1_9]=refine_static_skip（0/1，R1 静态像素跳过开关）
//   （10 个全 int，无 float 参数）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_optical_flow_refine_glsl = R"(
#version 430
layout(local_size_x = 8, local_size_y = 8) in;

layout(rgba8, binding = 0) uniform readonly image2D prev_level;
layout(rgba8, binding = 1) uniform readonly image2D curr_level;
layout(rg16f, binding = 2) uniform image2D initial_flow;
layout(rg16f, binding = 3) uniform writeonly image2D flow_output;

uniform int push_constant_1_0;  // width
uniform int push_constant_1_1;  // height
uniform int push_constant_1_2;  // block_size
uniform int push_constant_1_3;  // search_radius
uniform int push_constant_1_4;  // tile_offset_x
uniform int push_constant_1_5;  // tile_offset_y
uniform int push_constant_1_6;  // tile_end_x
uniform int push_constant_1_7;  // tile_end_y
uniform int push_constant_1_8;  // flow_subpixel (0/1, R11亚像素抛物线拟合开关)
uniform int push_constant_1_9;  // refine_static_skip (0/1, R1静态像素跳过开关)

// 亚像素抛物线拟合分母阈值：denom 不大于该值时视为平顶/退化，delta 取 0
const float k_sad_parabola_epsilon = 1e-3;

// 块匹配 SAD：prev 块（中心 coord）与 curr 块（中心 coord+disp）的
// RGB 三通道绝对差之和，块内采样坐标 clamp 到图像边界；
// sad_limit 为早退上限（R1）：SAD 单调递增，累加中一旦达到上限立即返回——
// 返回值 ≥ sad_limit ≥ 主循环当前 min_sad，比较逻辑（严格 <）天然丢弃，
// 不影响 argmin 结果（终值 < limit 的候选中途不可能触发早退）；
// 主循环传当前 min_sad，首个候选与亚像素拟合段传 1e10（等效不早退）；
// 主循环与亚像素拟合共用同一实现，保证 argmin 与拟合点语义逐位一致
float block_sad(ivec2 coord, ivec2 disp, int half_block, float sad_limit) {
    float sad = 0.0;
    for (int dy = -half_block; dy < half_block; ++dy) {
        for (int dx = -half_block; dx < half_block; ++dx) {
            ivec2 pp = clamp(coord + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));
            ivec2 cp = clamp(coord + disp + ivec2(dx, dy), ivec2(0), ivec2(width-1, height-1));

            vec4 prev_p = imageLoad(prev_level, pp);
            vec4 curr_p = imageLoad(curr_level, cp);
            sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
            // 早退（R1）：已达上限即不可能优于当前最优候选，提前返回省剩余累加
            if (sad >= sad_limit) return sad;
        }
    }
    return sad;
}

void main() {
    int width = push_constant_1_0;
    int height = push_constant_1_1;
    int block_size = push_constant_1_2;
    int search_radius = push_constant_1_3;
    int tile_offset_x = push_constant_1_4;
    int tile_offset_y = push_constant_1_5;
    int tile_end_x = push_constant_1_6;
    int tile_end_y = push_constant_1_7;
    int flow_subpixel = push_constant_1_8;
    int refine_static_skip = push_constant_1_9;

    ivec2 coord = ivec2(tile_offset_x, tile_offset_y) + ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    vec2 init = imageLoad(initial_flow, coord).xy;
    // R1 静态像素跳过：初值光流亚像素级静止（L1 范数 < 0.25）且开关打开时，
    // 直接输出初值，跳过 ±search_radius 邻域穷举（(2r+1)² 次块 SAD）与亚像素拟合
    if (refine_static_skip != 0 && abs(init.x) + abs(init.y) < 0.25) {
        imageStore(flow_output, coord, vec4(init, 0.0, 1.0));
        return;
    }
    vec2 best_flow = init;
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int base_x = int(round(init.x));
    int base_y = int(round(init.y));

    for (int sy = -search_radius; sy <= search_radius; ++sy) {
        for (int sx = -search_radius; sx <= search_radius; ++sx) {
            ivec2 disp = ivec2(base_x + sx, base_y + sy);
            // R1 SAD 早退：上限传当前 min_sad（首个候选 min_sad=1e10 等效不早退）
            float sad = block_sad(coord, disp, half_block, min_sad);

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = vec2(disp);
            }
        }
    }

    // 亚像素抛物线拟合（R11）：整数最优 (bx,by) 与 x/y 轴 ±1 邻域 SAD 拟合
    // 抛物线顶点 delta = 0.5·(sad_m - sad_p) / (sad_m - 2·sad0 + sad_p)，
    // clamp 到 [-0.5, 0.5]；±1 候选越出 round(init) ± search_radius 搜索范围
    // 时先 clamp 回合法范围再算 SAD（保证 sad_m/sad_p 总有定义）；
    // denom 过小（平顶/退化）时 delta 取 0；开关关闭时跳过整段
    // （省 4 次块 SAD），delta 恒为 0
    if (flow_subpixel != 0) {
        int bx = int(best_flow.x);
        int by = int(best_flow.y);
        int x_lo = base_x - search_radius;
        int x_hi = base_x + search_radius;
        int y_lo = base_y - search_radius;
        int y_hi = base_y + search_radius;
        float sad0 = min_sad;
        // 拟合段传 1e10 不早退（R1）：不影响 argmin，保持 R11 拟合语义不变
        float sad_xm = block_sad(coord, ivec2(clamp(bx - 1, x_lo, x_hi), by), half_block, 1e10);
        float sad_xp = block_sad(coord, ivec2(clamp(bx + 1, x_lo, x_hi), by), half_block, 1e10);
        float sad_ym = block_sad(coord, ivec2(bx, clamp(by - 1, y_lo, y_hi)), half_block, 1e10);
        float sad_yp = block_sad(coord, ivec2(bx, clamp(by + 1, y_lo, y_hi)), half_block, 1e10);

        float denom_x = sad_xm - 2.0 * sad0 + sad_xp;
        float denom_y = sad_ym - 2.0 * sad0 + sad_yp;
        float delta_x = (denom_x > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_xm - sad_xp) / denom_x, -0.5, 0.5) : 0.0;
        float delta_y = (denom_y > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_ym - sad_yp) / denom_y, -0.5, 0.5) : 0.0;
        best_flow = vec2(float(bx) + delta_x, float(by) + delta_y);
    }

    imageStore(flow_output, coord, vec4(best_flow, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Optical Flow Refine（DX12/HLSL，R4 金字塔细化）
// 与 k_optical_flow_refine_glsl 语义一致
// register: u0=prev_level, u1=curr_level, u2=initial_flow, u3=flow_output
// cbuffer b0 (FlowRefineParams)：width, height, block_size, search_radius,
//   tile_offset_x, tile_offset_y, tile_end_x, tile_end_y（8 个 int）
//   + flow_subpixel（int，R11 亚像素拟合开关）+ refine_static_skip（int，
//   R1 静态像素跳过开关）——与 GLSL 1_0..1_9 顺序严格一致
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
    int flow_subpixel;
    int refine_static_skip;
};

// 亚像素抛物线拟合分母阈值：denom 不大于该值时视为平顶/退化，delta 取 0
static const float k_sad_parabola_epsilon = 1e-3;

// 块匹配 SAD：prev 块（中心 coord）与 curr 块（中心 coord+disp）的
// RGB 三通道绝对差之和，块内采样坐标 clamp 到图像边界；
// sad_limit 为早退上限（R1）：SAD 单调递增，累加中一旦达到上限立即返回——
// 返回值 ≥ sad_limit ≥ 主循环当前 min_sad，比较逻辑（严格 <）天然丢弃，
// 不影响 argmin 结果（终值 < limit 的候选中途不可能触发早退）；
// 主循环传当前 min_sad，首个候选与亚像素拟合段传 1e10（等效不早退）；
// 主循环与亚像素拟合共用同一实现，保证 argmin 与拟合点语义逐位一致
float block_sad(int2 coord, int2 disp, int half_block, float sad_limit) {
    float sad = 0.0;
    for (int dy = -half_block; dy < half_block; ++dy) {
        for (int dx = -half_block; dx < half_block; ++dx) {
            int2 pp = clamp(coord + int2(dx, dy), int2(0, 0), int2(width-1, height-1));
            int2 cp = clamp(coord + disp + int2(dx, dy), int2(0, 0), int2(width-1, height-1));

            float4 prev_p = prev_level[pp];
            float4 curr_p = curr_level[cp];
            sad += abs(prev_p.r - curr_p.r) + abs(prev_p.g - curr_p.g) + abs(prev_p.b - curr_p.b);
            // 早退（R1）：已达上限即不可能优于当前最优候选，提前返回省剩余累加
            if (sad >= sad_limit) return sad;
        }
    }
    return sad;
}

[numthreads(8, 8, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    int2 coord = int2(tile_offset_x, tile_offset_y) + int2(DTid.xy);
    if (coord.x >= tile_end_x || coord.y >= tile_end_y) return;

    float2 init = initial_flow[coord];
    // R1 静态像素跳过：初值光流亚像素级静止（L1 范数 < 0.25）且开关打开时，
    // 直接输出初值，跳过 ±search_radius 邻域穷举（(2r+1)² 次块 SAD）与亚像素拟合
    if (refine_static_skip != 0 && abs(init.x) + abs(init.y) < 0.25f) {
        flow_output[coord] = init;
        return;
    }
    float2 best_flow = init;
    float min_sad = 1e10;
    int half_block = block_size / 2;
    int base_x = (int)round(init.x);
    int base_y = (int)round(init.y);

    for (int sy = -search_radius; sy <= search_radius; ++sy) {
        for (int sx = -search_radius; sx <= search_radius; ++sx) {
            int2 disp = int2(base_x + sx, base_y + sy);
            // R1 SAD 早退：上限传当前 min_sad（首个候选 min_sad=1e10 等效不早退）
            float sad = block_sad(coord, disp, half_block, min_sad);

            if (sad < min_sad) {
                min_sad = sad;
                best_flow = float2(disp);
            }
        }
    }

    // 亚像素抛物线拟合（R11）：整数最优 (bx,by) 与 x/y 轴 ±1 邻域 SAD 拟合
    // 抛物线顶点 delta = 0.5·(sad_m - sad_p) / (sad_m - 2·sad0 + sad_p)，
    // clamp 到 [-0.5, 0.5]；±1 候选越出 round(init) ± search_radius 搜索范围
    // 时先 clamp 回合法范围再算 SAD（保证 sad_m/sad_p 总有定义）；
    // denom 过小（平顶/退化）时 delta 取 0；开关关闭时跳过整段
    // （省 4 次块 SAD），delta 恒为 0
    if (flow_subpixel != 0) {
        int bx = (int)best_flow.x;
        int by = (int)best_flow.y;
        int x_lo = base_x - search_radius;
        int x_hi = base_x + search_radius;
        int y_lo = base_y - search_radius;
        int y_hi = base_y + search_radius;
        float sad0 = min_sad;
        // 拟合段传 1e10 不早退（R1）：不影响 argmin，保持 R11 拟合语义不变
        float sad_xm = block_sad(coord, int2(clamp(bx - 1, x_lo, x_hi), by), half_block, 1e10);
        float sad_xp = block_sad(coord, int2(clamp(bx + 1, x_lo, x_hi), by), half_block, 1e10);
        float sad_ym = block_sad(coord, int2(bx, clamp(by - 1, y_lo, y_hi)), half_block, 1e10);
        float sad_yp = block_sad(coord, int2(bx, clamp(by + 1, y_lo, y_hi)), half_block, 1e10);

        float denom_x = sad_xm - 2.0 * sad0 + sad_xp;
        float denom_y = sad_ym - 2.0 * sad0 + sad_yp;
        float delta_x = (denom_x > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_xm - sad_xp) / denom_x, -0.5, 0.5) : 0.0;
        float delta_y = (denom_y > k_sad_parabola_epsilon)
            ? clamp(0.5 * (sad_ym - sad_yp) / denom_y, -0.5, 0.5) : 0.0;
        best_flow = float2((float)bx + delta_x, (float)by + delta_y);
    }

    flow_output[coord] = best_flow;
}
)";

} // namespace CV::gpu::shaders
