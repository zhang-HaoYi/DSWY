// stereo_depth_shader.h - 双目 SAD 块匹配视差计算着色器（GLSL）
//
// 职责：
// - 双目立体匹配：对已校正的左右目灰度图做 SAD（绝对差之和）块匹配，
//   为每个输出像素在 [min_disparity, max_disparity) 视差范围内穷举候选视差 d，
//   对右目按 (x - d, y) 采样，取块内 SAD 最小的 d 作为该像素视差输出
// - 大图分块（tile）：local_size 16×16，每个 workgroup 处理一个 16×16 输出 tile；
//   装载阶段以协作方式把 tile 邻域（含光圈与视差扩展的 halo）读入共享内存，
//   匹配阶段全部命中共享内存，显著减少全局内存重复访问
// - 边界处理：装载时源坐标 clamp 到 [0, width-1] × [0, height-1]（边缘复制）
// - 越界的输出线程也参与共享内存装载（tile halo 依赖全组协作），仅跳过最终写入
//
// binding 布局（image2D）：
//   GLSL: [0] = left_image      (r8,   readonly，左目灰度，归一化 [0,1])
//         [1] = right_image     (r8,   readonly，右目灰度，归一化 [0,1])
//         [2] = disparity_image (r32f, writeonly，输出视差图，单通道浮点)
//
// uniform 约束（沿用 AI 模块旧框架约束：uniform 必须命名为 push_constant_1_N，
// 全部为 int 类型，经 set_push_constants 以 uint32 位模式上传、着色器内按 int 解读）：
//   push_constant_1_0 = width          图像宽（像素，>0）
//   push_constant_1_1 = height         图像高（像素，>0）
//   push_constant_1_2 = block_size     匹配块边长（1~16，偶数时按 half = block_size/2
//                                      处理；块内遍历 [-half, half) 半开区间）
//   push_constant_1_3 = min_disparity  最小视差（可为负，按位模式经 uint 传入）
//   push_constant_1_4 = max_disparity  最大视差（遍历上界，> min_disparity）
//   【约束】max_disparity - min_disparity ≤ 96（DISP_MAX_RANGE，共享内存容量上限）
//   【约束】block_size ≤ 16（HALF_MAX = 8，共享内存光圈上限）
//
// 线程映射：
//   local_size 16×16，每输出像素一个全局 ID，坐标 ≥ width/height 直接返回；
//   共享内存装载按 gl_LocalInvocationIndex 跨步分工，装载后 barrier() 同步
//
// 共享内存布局（编译期定长，运行期参数不得超过上限，见上方【约束】）：
//   s_left  : tile ± HALF_MAX 光圈，32×32 float
//   s_right : tile ± HALF_MAX 光圈 + x 方向扩展 DISP_MAX_RANGE，128×32 float
//   合计 5120 float ≈ 20KB（低于 GLSL 430 保证的 32KB 最低共享内存）

#pragma once

namespace CV::gpu::shaders {

// ═══════════════════════════════════════════════════════════════════════════
// Stereo Depth（SAD 块匹配，GLSL 430）
// binding: [0]=left_image, [1]=right_image, [2]=disparity_image
// uniform: push_constant_1_0..1_4（width, height, block_size,
//          min_disparity, max_disparity，全部 int）
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_stereo_depth_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(r8,   binding = 0) uniform readonly  image2D left_image;
layout(r8,   binding = 1) uniform readonly  image2D right_image;
layout(r32f, binding = 2) uniform writeonly image2D disparity_image;

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // width：图像宽
uniform int push_constant_1_1;  // height：图像高
uniform int push_constant_1_2;  // block_size：匹配块边长（1~16）
uniform int push_constant_1_3;  // min_disparity：最小视差
uniform int push_constant_1_4;  // max_disparity：最大视差（遍历上界）

// ---------- 编译期 tile / 共享内存参数 ----------
const int TILE         = 16;  // 与 local_size 一致，每 workgroup 处理一个 tile
const int HALF_MAX     = 8;   // block_size 上限 16 对应的最大半块
const int DISP_MAX_RANGE = 96; // 视差搜索范围上限

const int LEFT_W  = TILE + 2 * HALF_MAX;        // 32
const int LEFT_H  = TILE + 2 * HALF_MAX;        // 32
const int RIGHT_W = TILE + 2 * HALF_MAX + DISP_MAX_RANGE; // 128（x 方向含视差扩展）
const int RIGHT_H = TILE + 2 * HALF_MAX;        // 32
const int LEFT_SIZE  = LEFT_W * LEFT_H;
const int RIGHT_SIZE = RIGHT_W * RIGHT_H;
const int LOCAL_THREADS = 256;                  // 16×16

shared float s_left[LEFT_SIZE];    // 左目 tile 邻域缓存
shared float s_right[RIGHT_SIZE];  // 右目 tile 邻域缓存（x 方向扩展视差范围）

void main() {
    int width          = push_constant_1_0;
    int height         = push_constant_1_1;
    int block_size     = push_constant_1_2;
    int min_disparity  = push_constant_1_3;
    int max_disparity  = push_constant_1_4;

    int disp_range = max_disparity - min_disparity;

    // 参数约束校验：workgroup 内一致成立（workgroup-uniform），可整体提前返回
    if (width <= 0 || height <= 0) return;
    if (block_size < 1 || block_size > 2 * HALF_MAX) return;
    if (disp_range <= 0 || disp_range > DISP_MAX_RANGE) return;

    int half_block = block_size / 2;
    int tile_x = int(gl_WorkGroupID.x) * TILE;
    int tile_y = int(gl_WorkGroupID.y) * TILE;

    // ---------- 协作装载左目 tile 邻域（含光圈，边界 clamp） ----------
    // s_left[i][j] 对应源图 (tile_x - HALF_MAX + j, tile_y - HALF_MAX + i)
    for (int idx = int(gl_LocalInvocationIndex); idx < LEFT_SIZE; idx += LOCAL_THREADS) {
        int i = idx / LEFT_W;
        int j = idx - i * LEFT_W;
        int ix = clamp(tile_x - HALF_MAX + j, 0, width - 1);
        int iy = clamp(tile_y - HALF_MAX + i, 0, height - 1);
        s_left[idx] = imageLoad(left_image, ivec2(ix, iy)).r;
    }

    // ---------- 协作装载右目 tile 邻域（x 方向扩展视差范围，边界 clamp） ----------
    // s_right[i][j] 对应源图 (tile_x - HALF_MAX - max_disparity + j, tile_y - HALF_MAX + i)
    for (int idx = int(gl_LocalInvocationIndex); idx < RIGHT_SIZE; idx += LOCAL_THREADS) {
        int i = idx / RIGHT_W;
        int j = idx - i * RIGHT_W;
        int ix = clamp(tile_x - HALF_MAX - max_disparity + j, 0, width - 1);
        int iy = clamp(tile_y - HALF_MAX + i, 0, height - 1);
        s_right[idx] = imageLoad(right_image, ivec2(ix, iy)).r;
    }

    barrier();  // 共享内存装载同步

    // 越界输出线程只参与装载，不产出视差
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    // 本线程在共享数组中的基准索引
    int lx = int(gl_LocalInvocationID.x);
    int ly = int(gl_LocalInvocationID.y);
    int l_base = (ly + HALF_MAX) * LEFT_W + (lx + HALF_MAX);
    int r_base = (ly + HALF_MAX) * RIGHT_W + (lx + HALF_MAX + max_disparity);

    // ---------- SAD 块匹配：穷举视差取最小代价 ----------
    float best_cost = 1e30;
    int   best_d    = min_disparity;
    for (int d = min_disparity; d < max_disparity; ++d) {
        float sad = 0.0;
        for (int dy = -half_block; dy < half_block; ++dy) {
            for (int dx = -half_block; dx < half_block; ++dx) {
                float lv = s_left[l_base + dy * LEFT_W + dx];
                float rv = s_right[r_base - d + dy * RIGHT_W + dx];
                sad += abs(lv - rv);
            }
        }
        if (sad < best_cost) {
            best_cost = sad;
            best_d = d;
        }
    }

    imageStore(disparity_image, coord, vec4(float(best_d), 0.0, 0.0, 1.0));
}
)";

} // namespace CV::gpu::shaders
