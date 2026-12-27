// stereo_depth_shader.h - 双目 SAD 块匹配视差计算着色器（GLSL）
//
// 职责：
// - 双目立体匹配：对已校正的左右目灰度图做 SAD（绝对差之和）块匹配，
//   为每个输出像素在 [min_disparity, max_disparity) 视差范围内穷举候选视差 d，
//   对右目按 (x - d, y) 采样；raw SAD 曲线沿视差轴做 [0.25, 0.5, 0.25] 三点
//   卷积平滑（滚动窗口实现，每步只新算 1 次 SAD），最优/次优选取与唯一性
//   检验均在平滑曲线上进行——等价于给每个候选汇入左右邻视差的证据，抑制
//   逐视差独立噪声（真机 A/B：raw 曲线噪声使唯一性检验过严，u=10 过度剔除）
// - 唯一性检验：两遍法精确实现——Pass A 滚动窗口求平滑最优，Pass B 同构遍历
//   对排除最优邻域（|d - best_d| <= 1）的候选取最小平滑值作次优代价；次优 <
//   最优 * (1 + uniqueness_ratio/100) 时判为歧义匹配，输出无效值。
//   ratio <= 0 时 Pass B 整遍跳过（次优无消费者，白算一遍 SAD）
// - 亚像素插值：不依赖 Pass B（ratio=0 仍保留细化）。最优视差落在搜索区间
//   内部时，用平滑曲线上 d-1/d/d+1 三点做二次曲线顶点拟合，把视差细化到
//   亚像素（delta clamp 到 [-0.5, 0.5]）；中心点复用 Pass A 的平滑最优值，
//   两邻点局部重算（去重后约 3~5 次 SAD，仅 best 邻域）；best_d 落在域端点
//   时缺一侧邻域候选，退化为整数视差（delta=0）
// - 输出约定：有效像素输出 float(best_d) + delta（亚像素视差）；无效像素输出
//   k_disp_invalid = -1000.0（远离合法视差范围 |d| <= 96；旧约定 -1.0 会在
//   min_disparity <= -1 时与合法视差 -1 撞值，故改 -1000），展示层与 CPU 侧
//   散斑过滤均按哨兵值识别无效（展示层已按 disparity <= 0 掩除，行为不变）
// - 【GPU 路径假设】min_disparity > -999 且 min_disparity + num_disparities < 999
//   （合法视差远离哨兵）：左右一致性检验（k_stereo_combine_glsl）以"视差 <= -999"
//   判无效哨兵，合法视差若逼近 -999 会被误判为无效；默认参数（min=0, num=96）
//   下 |d| <= 96，余量充足
// - 左右一致性检验（R2.2）：遮挡/误匹配产生的假视差用反向匹配剔除——正向视差
//   df(x)（左参考）与反向视差 dr(x')（右参考）应满足 dr(x - df) ≈ -df。
//   本着色器跑两遍（第二遍交换左右目、视差域取负，由 CPU 侧传参控制）产出
//   fwd_disp / rwd_disp 两张视差图，再由同文件 k_stereo_combine_glsl 在 GPU 上
//   合成最终视差图：逐像素把 df 映射到右图坐标取 dr，|dr + df| 超容差、任一侧
//   无效或映射出界（遮挡）则输出无效哨兵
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
// combine 着色器（k_stereo_combine_glsl，左右一致性检验）binding 布局：
//   GLSL: [0] = fwd_disp (r32f, readonly，正向视差图，本文件主着色器输出）
//         [1] = rwd_disp (r32f, readonly，反向视差图，主着色器交换左右目后的输出）
//         [2] = out_disp (r32f, writeonly，一致性检验后的最终视差图）
//   uniform: push_constant_1_0 = width，push_constant_1_1 = height（全 int，
//            沿用 push_constant_1_N 命名铁律）；local_size 16×16 与主着色器
//            一致，无共享内存；一致性容差在着色器内固化（不加公有参数），
//            无效输出沿用 -1000.0 哨兵
//
// EMA 着色器（k_stereo_ema_glsl，时域指数平滑）binding 布局：
//   GLSL: [0] = cur_disp  (r32f, readonly，本帧视差 = lr 开时 combine 输出 /
//                           lr 关时正向输出）
//         [1] = hist_disp (r32f, readonly，历史视差 = 上一帧 EMA 输出，ping-pong 之一）
//         [2] = out_disp  (r32f, writeonly，EMA 输出 = 下一帧的历史）
//   uniform: push_constant_1_0 = width，push_constant_1_1 = height（全 int）；
//            local_size 16×16；α/防拖影跳变阈值在着色器内固化（不加公有参数），
//            逐像素分支语义见 k_stereo_ema_glsl 上方注释
//
// Census 着色器（k_stereo_census_glsl，Census 变换预计算）binding 布局：
//   GLSL: [0] = src_image    (r8,     readonly，单目灰度源图）
//         [1] = census_image (rg32ui, writeonly，48 位描述子装 uvec2 双通道）
//   uniform: push_constant_1_0 = width，push_constant_1_1 = height（全 int）；
//            local_size 16×16；窗口 7×7 去中心 48 位、严格大于比较、边界 clamp
//            复制边缘，均为着色器内固化的语义（见 k_stereo_census_glsl 上方注释）
//   用法：左目、右目各独立 dispatch 一次，产出两张 rg32ui 描述子图，供主匹配
//         阶段以 Hamming 距离取代 SAD；本段不参与视差求解，也不读写视差图
//
// uniform 约束（沿用 AI 模块旧框架约束：uniform 必须命名为 push_constant_1_N，
// 全部为 int 类型，经 set_push_constants 以 uint32 位模式上传、着色器内按 int 解读）：
//   push_constant_1_0 = width          图像宽（像素，>0）
//   push_constant_1_1 = height         图像高（像素，>0）
//   push_constant_1_2 = block_size     匹配块边长（1~16，偶数时按 half = block_size/2
//                                      处理；块内遍历 [-half, half] 闭区间，采
//                                      2×half+1 点——奇数 block（如 9 → half=4）
//                                      恰为 block×block 点，与"边长"语义一致；
//                                      偶数 block 在此语义下采 block+1 点，CPU 侧
//                                      set_depth_params 已钳为奇数，着色器不再二次钳正）
//   push_constant_1_3 = min_disparity  最小视差（可为负，按位模式经 uint 传入）
//   push_constant_1_4 = max_disparity  最大视差（遍历上界，> min_disparity）
//   push_constant_1_5 = uniqueness_ratio 唯一性检验阈值（%，作用于视差轴平滑后的
//                       代价曲线；>0 启用检验，<=0 关闭）
//   【约束】max_disparity - min_disparity ≤ 96（DISP_MAX_RANGE，共享内存容量上限）
//   【约束】block_size ≤ 16（HALF_MAX = 8，共享内存光圈上限）
//
// 线程映射：
//   local_size 16×16，每输出像素一个全局 ID，坐标 ≥ width/height 直接返回；
//   共享内存装载按 gl_LocalInvocationIndex 跨步分工，装载后 barrier() 同步
//
// 共享内存布局（编译期定长，运行期参数不得超过上限，见上方【约束】）：
//   SAD 路径（k_stereo_depth_glsl）：
//     s_left  : tile ± HALF_MAX 光圈，32×32 float
//     s_right : tile ± HALF_MAX 光圈 + x 方向扩展 DISP_MAX_RANGE，128×32 float
//     合计 5120 float = 20480 B
//   Census 路径（k_stereo_depth_census_glsl）：
//     s_left_raw 1024 B + s_right_raw 4096 B + s_right_census 2320x8 = 18560 B
//     合计 23680 B（原值按字节打包、描述子按 uvec2 存，见该段上方注释）
//     （5x5 聚合窗口径；3x3 时右目瓦片是 18x114 = 16416 B、合计 21536 B）
//   两条路径不共存：CPU 侧按开关只上传其中一份源码，故单次 dispatch 的占用
//   取两者较大值 23680 B，而非相加。
//   容量上限：GL 4.3 规范对 MAX_COMPUTE_SHARED_MEMORY_SIZE 的下限只有 16384 B，
//   上述任一布局都可能超出，不能假定必然分配成功。真机实测 RTX 5060 Laptop 为
//   49152 B（21536 B、23680 B 与 25888 B 均可分配，65536 B 申请失败并报 C5041），
//   AMD 610M 为 65536 B。换机器或换驱动时须按实测上限复核。
//   闭区间光圈边界复核（最坏 half_block = HALF_MAX = 8，即 block_size=16）：
//   s_left 行索引 ly+8+dy 最大 15+8+8 = 31 < LEFT_H=32 OK，列 lx+8±8 ∈ [0,31] OK，
//   均未越出 32；s_right 列向 dx 仍在 ±8 内（闭区间仅比原半开区间右边界多 1 列），
//   lx+8+(max-d)+dx ∈ [1,127] < RIGHT_W=128 OK，行向与 s_left 同 OK
//   Census 路径的对应复核见 k_stereo_depth_census_glsl 的右目瓦片注释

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
// Stereo Depth（SAD 块匹配，GLSL 430）
// binding: [0]=left_image, [1]=right_image, [2]=disparity_image
// uniform: push_constant_1_0..1_5（width, height, block_size,
//          min_disparity, max_disparity, uniqueness_ratio，全部 int）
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
uniform int push_constant_1_5;  // uniqueness_ratio：唯一性检验阈值（%，<=0 关闭检验）

// ---------- 编译期 tile / 共享内存参数 ----------
const int TILE         = 16;  // 与 local_size 一致，每 workgroup 处理一个 tile
const int HALF_MAX     = 8;   // block_size 上限 16 对应的最大半块
const int DISP_MAX_RANGE = 96; // 视差搜索范围上限
const float k_disp_invalid = -1000.0; // 无效像素哨兵：远离合法视差范围（见文件头输出约定）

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

    // ---------- Pass A：视差轴滚动窗口平滑 + 平滑域最优选取 ----------
    // 真机 A/B 诊断：raw SAD 曲线逐视差独立噪声大，最优选取与唯一性检验直接
    // 作用在 raw 曲线上过严（真机 u=0 明显优于 u=10，大量真匹配被噪声次优
    // 误杀）。改为先对 SAD(d) 曲线沿视差轴做 [0.25, 0.5, 0.25] 三点卷积平滑，
    // 候选代价 = 汇入左右邻视差证据的平滑值，单点噪声被邻域摊薄。
    //
    // 候选定义（中心 c ∈ [min, max-1]，候选总数 = 域宽）：
    //   内部候选  sm(c)     = 0.25·SAD(c-1) + 0.5·SAD(c) + 0.25·SAD(c+1)
    //   左端半窗  sm(min)   = 0.75·SAD(min)   + 0.25·SAD(min+1)（域无更左邻域）
    //   右端半窗  sm(max-1) = 0.25·SAD(max-2) + 0.75·SAD(max-1)
    //
    // 滚动三元组实现：每步只新算 1 次 SAD（s_cur），平滑值由前两步滚动值组合，
    // 禁止每步重算三个 SAD——Pass A 总 SAD 次数 = N（种子 2 次 + 循环 N-2 次），
    // 与原 raw 两遍法第一遍一致，总开销不变。
    //
    // 边界退化路径：
    //   域宽 1（max-min==1）：无邻域可平滑，[0.25,0.5,0.25] 卷积在单点域上无
    //     意义，直接取 raw SAD(min) 作唯一候选
    //   域宽 2（max-min==2）：循环体空转，两个半窗候选（种子互为对方邻域）
    float best_sm = 1e30;
    int   best_d  = min_disparity;
    if (disp_range == 1) {
        best_d = min_disparity;
        float sad = 0.0;
        for (int dy = -half_block; dy <= half_block; ++dy) {
            for (int dx = -half_block; dx <= half_block; ++dx) {
                sad += abs(s_left[l_base + dy * LEFT_W + dx] -
                           s_right[r_base - min_disparity + dy * RIGHT_W + dx]);
            }
        }
        best_sm = sad;
    } else {
        // 种子：预看一个，先算 SAD(min) 与 SAD(min+1) 两个种子，供左端半窗
        // 与首个内部候选使用
        float s_prev2 = 0.0;
        for (int dy = -half_block; dy <= half_block; ++dy) {
            for (int dx = -half_block; dx <= half_block; ++dx) {
                s_prev2 += abs(s_left[l_base + dy * LEFT_W + dx] -
                               s_right[r_base - min_disparity + dy * RIGHT_W + dx]);
            }
        }
        float s_prev1 = 0.0;
        for (int dy = -half_block; dy <= half_block; ++dy) {
            for (int dx = -half_block; dx <= half_block; ++dx) {
                s_prev1 += abs(s_left[l_base + dy * LEFT_W + dx] -
                               s_right[r_base - (min_disparity + 1) + dy * RIGHT_W + dx]);
            }
        }
        // 左端半窗候选（首个候选直接落位）
        best_sm = 0.75 * s_prev2 + 0.25 * s_prev1;
        best_d  = min_disparity;
        // 内部候选：d 从 min+2 起，每步新算 SAD(d)，产出中心 d-1 的平滑值
        for (int d = min_disparity + 2; d < max_disparity; ++d) {
            float s_cur = 0.0;
            for (int dy = -half_block; dy <= half_block; ++dy) {
                for (int dx = -half_block; dx <= half_block; ++dx) {
                    s_cur += abs(s_left[l_base + dy * LEFT_W + dx] -
                                 s_right[r_base - d + dy * RIGHT_W + dx]);
                }
            }
            float cand_sm = 0.25 * s_prev2 + 0.5 * s_prev1 + 0.25 * s_cur;
            if (cand_sm < best_sm) {
                best_sm = cand_sm;
                best_d  = d - 1;
            }
            s_prev2 = s_prev1;  // 滚动：窗口右移一格
            s_prev1 = s_cur;
        }
        // 右端半窗候选（循环结束时 s_prev2=SAD(max-2)、s_prev1=SAD(max-1)）
        float end_sm = 0.25 * s_prev2 + 0.75 * s_prev1;
        if (end_sm < best_sm) {
            best_sm = end_sm;
            best_d  = max_disparity - 1;
        }
    }

    // ---------- Pass B：平滑域次优代价（唯一性检验，仅 ratio > 0 时执行） ----------
    // 次优定义与 Pass A 候选域同构：排除 best 邻域（|d - best_d| <= 1）后取最小
    // 平滑值。与原两遍法理由相同——单 pass 边匹配边维护次优在 best 链式相邻
    // 替换（如 d→d+1→d+2 平滑值递减连续夺位）时会因"与新 best 相邻"把旧 best
    // 永久丢弃，导致次优被高估、歧义漏判，故 best 确定后再整遍遍历（与 OpenCV
    // SGBM 精确语义对齐，只是代价曲线换成平滑域）。滚动三元组同款结构，总 SAD
    // 次数 N（Pass A 与 Pass B 各一整遍，合计约 2N 次整块 SAD）。这是本实现最重
    // 的一段：每次 SAD 要遍历 block_size 平方个像素，两遍合计的算术量随 block_size
    // 平方增长，是 CPU 侧 1 帧级耗时的来源。Census + Hamming 路径
    // （k_stereo_depth_census_glsl）把这两遍换成位运算，不再随 block_size 增长。
    // ratio <= 0 时整遍跳过：唯一性检验关闭、次优无消费者；亚像素不依赖本遍
    // （见下方亚像素段），关唯一性的用户不损失亚像素细化。
    // 退化：域宽 1/2 时无非邻域候选（域宽 2 的两个半窗候选都与任何 best 相邻），
    // second_sm 保持初始 1e30，检验视为通过。
    float second_sm = 1e30;
    if (push_constant_1_5 > 0 && disp_range >= 2) {
        float s_prev2 = 0.0;
        for (int dy = -half_block; dy <= half_block; ++dy) {
            for (int dx = -half_block; dx <= half_block; ++dx) {
                s_prev2 += abs(s_left[l_base + dy * LEFT_W + dx] -
                               s_right[r_base - min_disparity + dy * RIGHT_W + dx]);
            }
        }
        float s_prev1 = 0.0;
        for (int dy = -half_block; dy <= half_block; ++dy) {
            for (int dx = -half_block; dx <= half_block; ++dx) {
                s_prev1 += abs(s_left[l_base + dy * LEFT_W + dx] -
                               s_right[r_base - (min_disparity + 1) + dy * RIGHT_W + dx]);
            }
        }
        if (abs(min_disparity - best_d) > 1) {  // 左端半窗候选
            float cand_sm = 0.75 * s_prev2 + 0.25 * s_prev1;
            if (cand_sm < second_sm) second_sm = cand_sm;
        }
        for (int d = min_disparity + 2; d < max_disparity; ++d) {
            float s_cur = 0.0;
            for (int dy = -half_block; dy <= half_block; ++dy) {
                for (int dx = -half_block; dx <= half_block; ++dx) {
                    s_cur += abs(s_left[l_base + dy * LEFT_W + dx] -
                                 s_right[r_base - d + dy * RIGHT_W + dx]);
                }
            }
            if (abs((d - 1) - best_d) > 1) {  // 中心 d-1 的内部候选
                float cand_sm = 0.25 * s_prev2 + 0.5 * s_prev1 + 0.25 * s_cur;
                if (cand_sm < second_sm) second_sm = cand_sm;
            }
            s_prev2 = s_prev1;
            s_prev1 = s_cur;
        }
        if (abs((max_disparity - 1) - best_d) > 1) {  // 右端半窗候选
            float cand_sm = 0.25 * s_prev2 + 0.75 * s_prev1;
            if (cand_sm < second_sm) second_sm = cand_sm;
        }
    }

    // ---------- 唯一性检验：平滑次优不够差（匹配存在歧义）则判无效 ----------
    // 阈值作用于平滑曲线（Pass A/B 同一候选域）；曲线平滑后逐视差噪声已摊薄，
    // 默认 ratio 可比 raw 曲线时代更小（stereo_camera.h 默认 5，原 10 过严）
    bool valid = true;
    if (push_constant_1_5 > 0 &&
        second_sm < best_sm * (1.0 + float(push_constant_1_5) / 100.0)) {
        valid = false;
    }

    // ---------- 亚像素插值：平滑曲线 d-1/d/d+1 三点二次曲线顶点拟合 ----------
    // 拟合采样点取平滑值而非 raw SAD——与最优选取同源（真机 A/B 显示 raw 曲线
    // 三点拟合在逐视差噪声下抖动大）。sm_center 直接复用 Pass A 的 best_sm；
    // sm(best_d±1) 无法从 Pass A 回溯（滚动窗口已滚过），局部重算：内部位置需
    // SAD(c-1..c+1) 完整三点，best_d 贴近域端时退化为单侧半窗（与 Pass A 边界
    // 候选同公式）。中心 SAD 两侧共享，去重后约 3~5 次 SAD/像素，仅对 best 邻域，
    // 与原实现"重算 d±1 两点 raw SAD"同量级。不依赖 Pass B——ratio=0 关唯一性
    // 的用户仍保留亚像素细化（若把邻点捕获挂进 Pass B，ratio=0 会连亚像素一起丢）。
    // 边界退化：best_d 落在闭域端点（min 或 max-1）时缺一侧邻域候选，无 delta
    // （整数视差输出），与原实现的开区间条件语义一致。
    float out_disp = k_disp_invalid;  // 无效像素写哨兵值（约定见文件头）
    if (valid) {
        float delta = 0.0;
        // best_d 在开区间 (min_disparity, max_disparity-1) 内才有 d-1/d+1 候选
        if (best_d > min_disparity && best_d < max_disparity - 1) {
            float sad_c = 0.0;  // 中心 raw SAD，左右两侧平滑公式共享
            for (int dy = -half_block; dy <= half_block; ++dy) {
                for (int dx = -half_block; dx <= half_block; ++dx) {
                    sad_c += abs(s_left[l_base + dy * LEFT_W + dx] -
                                 s_right[r_base - best_d + dy * RIGHT_W + dx]);
                }
            }
            // 左邻候选平滑值 sm(best_d-1)
            float sm_left;
            if (best_d - 1 == min_disparity) {
                // 左端候选是半窗（域边界无更左邻域）
                float sad_m0 = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        sad_m0 += abs(s_left[l_base + dy * LEFT_W + dx] -
                                      s_right[r_base - (best_d - 1) + dy * RIGHT_W + dx]);
                    }
                }
                sm_left = 0.75 * sad_m0 + 0.25 * sad_c;
            } else {
                float sad_l = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        sad_l += abs(s_left[l_base + dy * LEFT_W + dx] -
                                     s_right[r_base - (best_d - 2) + dy * RIGHT_W + dx]);
                    }
                }
                float sad_m0 = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        sad_m0 += abs(s_left[l_base + dy * LEFT_W + dx] -
                                      s_right[r_base - (best_d - 1) + dy * RIGHT_W + dx]);
                    }
                }
                sm_left = 0.25 * sad_l + 0.5 * sad_m0 + 0.25 * sad_c;
            }
            // 右邻候选平滑值 sm(best_d+1)
            float sm_right;
            if (best_d + 1 == max_disparity - 1) {
                // 右端候选是半窗（域边界无更右邻域）
                float sad_p0 = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        sad_p0 += abs(s_left[l_base + dy * LEFT_W + dx] -
                                      s_right[r_base - (best_d + 1) + dy * RIGHT_W + dx]);
                    }
                }
                sm_right = 0.25 * sad_c + 0.75 * sad_p0;
            } else {
                float sad_p0 = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        sad_p0 += abs(s_left[l_base + dy * LEFT_W + dx] -
                                      s_right[r_base - (best_d + 1) + dy * RIGHT_W + dx]);
                    }
                }
                float sad_r = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        sad_r += abs(s_left[l_base + dy * LEFT_W + dx] -
                                     s_right[r_base - (best_d + 2) + dy * RIGHT_W + dx]);
                    }
                }
                sm_right = 0.25 * sad_c + 0.5 * sad_p0 + 0.25 * sad_r;
            }
            // 顶点公式：分母接近 0（三点近似共线）时不偏移
            float denom = sm_left - 2.0 * best_sm + sm_right;
            if (abs(denom) >= 1e-6) {
                delta = 0.5 * (sm_left - sm_right) / denom;
            }
            delta = clamp(delta, -0.5, 0.5);
        }
        out_disp = float(best_d) + delta;
    }

    imageStore(disparity_image, coord, vec4(out_disp, 0.0, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stereo Depth Combine（左右一致性检验，GLSL 430）
// 职责：遮挡/误匹配产生的假视差用反向匹配剔除。正向视差 df(x)（左参考）与
//       反向视差 dr(x')（右参考）应满足 dr(x - df) ≈ -df；逐像素把 df 映射到
//       右图坐标 x' = x - df 取 dr，|dr + df| 超容差、任一侧无效（哨兵）或
//       映射出界（遮挡区）则输出无效哨兵，否则透传 df（保留亚像素精度）
// binding: [0]=fwd_disp, [1]=rwd_disp, [2]=out_disp（均 r32f，见文件头布局说明）
// uniform: push_constant_1_0..1_1（width, height，全部 int）
// 性能：每像素 2 次 imageLoad + 常数比较，相对主匹配段可忽略。主匹配段本身
//       要跑正/反两遍（第二遍交换左右目、视差域取负），故匹配总工作量是单遍的
//       2 倍；真正压时间的是那两遍里的代价计算，不是本段。SAD 路径每遍 2N 次
//       整块遍历（N 为视差数），Census + Hamming 路径（k_stereo_depth_census_glsl）
//       把它换成每视差 2 次异或 + 2 次位计数，与 block_size 无关
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_stereo_combine_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(r32f, binding = 0) uniform readonly  image2D fwd_disp;  // 正向视差（左参考）
layout(r32f, binding = 1) uniform readonly  image2D rwd_disp;  // 反向视差（右参考）
layout(r32f, binding = 2) uniform writeonly image2D out_disp;  // 检验后的最终视差

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // width：图像宽
uniform int push_constant_1_1;  // height：图像高

// 无效哨兵：与主着色器 k_disp_invalid 同值（约定见文件头输出约定），
// 展示层与 CPU 侧散斑过滤均按该值识别无效
const float k_disp_invalid = -1000.0;
// 哨兵判定阈值：合法视差 |d| <= 96（DISP_MAX_RANGE）远小于 999，不会误伤；
// 【GPU 路径假设】min_disparity > -999（见文件头 GPU 路径假设），否则合法视差会被误判无效
const float k_invalid_threshold = -999.0;
// 左右一致性容差（像素）：亚像素插值使 df/dr 各带 ±0.5 抖动，整数 round 映射
// 在遮挡边界处另有 ±1 取整误差，深度不连续处两侧映射再叠加梯度偏差，三项合计
// 上界约 2.0；真机 A/B 显示 1.5 在边缘/深度突变处误杀有效视差（LR 一致性部分
// 误杀），放宽到 2.0——过大会放走假视差，2.0 为质量/召回的经验折中。策略常量
// 固化在着色器内，不新增公有参数
const float k_lr_tol = 2.0;

void main() {
    int width  = push_constant_1_0;
    int height = push_constant_1_1;

    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    // 局部结果变量名不得与 image uniform out_disp 同名：GLSL 允许内层声明遮蔽
    // 全局 uniform，同名会把 imageStore 第一参变成 float（真机 NVIDIA C1115 编译
    // 失败根因），故命名为 final_disp
    float final_disp = k_disp_invalid;  // 默认无效（下方任一检验不过即保持哨兵值）
    float df = imageLoad(fwd_disp, coord).r;
    if (df > k_invalid_threshold) {
        // 一致性检验在整数域进行：亚像素 df 用 round 映射到右图坐标
        //（int(df) 截断对负半值系统性偏向零，round 无方向性偏差）
        int xp = coord.x - int(round(df));
        if (xp >= 0 && xp < width) {
            // 映射出右图边界 = 左图像素在右图中无对应（遮挡），判无效
            float dr = imageLoad(rwd_disp, ivec2(xp, coord.y)).r;
            // 反向侧无效（哨兵/反向遮挡）或 |dr + df| 超容差 = 假视差 → 无效；
            // dr ≈ -df 即一致性成立（反向视差与正向互为相反数）
            if (dr > k_invalid_threshold && abs(dr + df) <= k_lr_tol) {
                final_disp = df;
            }
        }
    }
    imageStore(out_disp, coord, vec4(final_disp, 0.0, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stereo Depth EMA（时域指数平滑，GLSL 430）
// 职责：抑制面内逐像素视差噪点（"毛刺"）——立体匹配逐帧独立求解，同一静态
//       表面相邻帧视差会小幅抖动，时域 EMA（当前帧 α 加权 + 历史 (1-α) 加权）
//       把高频抖动摊平，静态场景输出更稳定。
// 分支语义（为什么这样判）：
//   - cur 无效（<= -999）→ 输出 cur：无效以本帧为准，不用旧值填洞——否则无效
//     区会冻结上一帧有效值，产生"幽灵深度"；同时历史也不会被无效值污染。
//   - hist 无效 → 输出 cur：首帧 / 纹理重建后无历史，直接采纳当前帧起步。
//   - |cur - hist| > k_ema_max_jump → 输出 cur：大跳变 = 运动 / 遮挡边界 / 深度
//     突变，混合会把新旧两层视差搅出拖影（ghosting），故直接采纳当前帧。
//   - 其余 → EMA 混合，平滑正常抖动（抖动幅度 << k_ema_max_jump）。
// binding: [0]=cur_disp, [1]=hist_disp, [2]=out_disp（均 r32f，见文件头布局说明）
// uniform: push_constant_1_0..1_1（width, height，全部 int）
// 【GLSL 铁律】局部变量名不得与 image uniform 同名或遮蔽（C1115 教训：内层
//   同名声明会把 imageStore 第一参变成 float），故用 cur/hist/out_v。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_stereo_ema_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(r32f, binding = 0) uniform readonly  image2D cur_disp;   // 本帧视差（combine 输出或正向输出）
layout(r32f, binding = 1) uniform readonly  image2D hist_disp;  // 历史视差（上一帧 EMA 输出，ping-pong）
layout(r32f, binding = 2) uniform writeonly image2D out_disp;   // EMA 输出（下一帧的历史）

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // width：图像宽
uniform int push_constant_1_1;  // height：图像高

// 无效哨兵判定阈值（与 combine 着色器同约定）：合法视差 |d| <= 96 远小于 999
const float k_invalid_threshold = -999.0;
// 当前帧权重 α：α=0.6 即新值占 60%，既有效抑制逐帧抖动又不过度滞后
//（响应时间约 1/(1-α) ≈ 2.5 帧）。策略常量固化在着色器内，不新增公有参数
const float k_ema_alpha = 0.6;
// 防拖影最大跳变（像素）：新旧视差差超过它视为运动/遮挡边界/深度突变，
// 不参与混合直接取当前帧，避免拖影
const float k_ema_max_jump = 4.0;

void main() {
    int width  = push_constant_1_0;
    int height = push_constant_1_1;

    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    // 局部变量名不得与 image uniform（cur_disp/hist_disp/out_disp）相同或遮蔽，
    // 故用 cur/hist/out_v（真机 NVIDIA C1115 教训）
    float cur  = imageLoad(cur_disp, coord).r;
    float hist = imageLoad(hist_disp, coord).r;

    float out_v;
    if (cur <= k_invalid_threshold) {
        out_v = cur;      // 本帧无效：以本帧为准（不用旧值填洞，历史保持不动）
    } else if (hist <= k_invalid_threshold) {
        out_v = cur;      // 无历史（首帧/重建后）：直接采纳当前帧起步
    } else if (abs(cur - hist) > k_ema_max_jump) {
        out_v = cur;      // 大跳变（运动/遮挡边界）：直接采纳，防拖影
    } else {
        out_v = k_ema_alpha * cur + (1.0 - k_ema_alpha) * hist;  // 正常 EMA 混合
    }
    imageStore(out_disp, coord, vec4(out_v, 0.0, 0.0, 1.0));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stereo Depth Census（Census 变换预计算，GLSL 430）
// 职责：把单目灰度图逐像素转成 7x7 邻域的比较位串（Census 描述子），供主匹配
//       阶段用 Hamming 距离替代 SAD 度量。Census 对光照变化与增益差异不敏感
//       （只保留邻域相对亮暗序关系），SAD 直接比灰度值，曝光一变代价面整体漂移。
// 比较语义：严格大于（b = 邻域像素 > 中心像素）。相等一律取 0——邻域与中心
//   同灰度时该位为 0，即"不比中心亮"；这样平坦区描述子全 0，Hamming 距离
//   恒为 0，歧义由匹配阶段的最小代价余量（min_cost_margin）判出，而非由本
//   变换制造虚假差异。
// 边界语义：邻域采样坐标 clamp 到 [0, width-1] x [0, height-1]（边缘复制）。
//   绝不能用 0 填充：图像边框外填 0 会让边框像素的邻域凭空出现一条强梯度，
//   左边 7 列描述子系统性失真，直接导致左边界 7 列视差系统性偏小。
// 位序（CPU 参考实现必须逐位一致）：
//   邻域偏移 dx, dy 均取 [-3, 3]，原始窗内序号 raw = (dy + 3) * 7 + (dx + 3)，
//   中心 (0, 0) 的 raw = 24 不参与比较；有效位序号 bit = raw < 24 ? raw : raw - 1，
//   取值 0..47。bit 0..31 装入 uvec2.x 低位到高位，bit 32..47 装入 uvec2.y。
//   等价表述：raw < 24 即 dy < 0 或（dy == 0 且 dx < 0），原样保留；
//   raw == 24 即中心，跳过；raw > 24 即 dy > 0 或（dy == 0 且 dx > 0），减 1。
// binding: [0]=src_image（r8，readonly，单目灰度）
//          [1]=census_image（rg32ui，writeonly，48 位描述子装 uvec2）
// uniform: push_constant_1_0..1_1（width, height，全部 int）
// 窗口 7x7 为编译期常量：48 位恰好压进 uvec2，窗口一变位宽就变，故不做运行期
//   可调（CPU 侧 census_window 参数须钳为 7 后才会走到本着色器）。
// 【GLSL 铁律】局部变量名不得与 image uniform 同名或遮蔽（C1115 教训），故用
//   src_image / census_image 之外的名字（center_v / nb_v / lo_bits / hi_bits）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_stereo_census_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(r8,     binding = 0) uniform readonly  image2D  src_image;     // 单目灰度源图
layout(rg32ui, binding = 1) uniform writeonly uimage2D census_image;  // 48 位描述子（lo, hi）

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // width：图像宽
uniform int push_constant_1_1;  // height：图像高

// Census 窗口边长与半径：7x7 去中心 48 位，恰好装进 uvec2，编译期固定
const int k_census_window = 7;
const int k_census_radius = 3;
// 灰度量化尺度：r8 unorm 的 float 值还原成 0..255 整数再比较，避免浮点比较
// 在不同驱动上的舍入差异（r8 的 256 个取值在 float 中互不相同，故按整数比较
// 与按浮点比较结果一致，这里显式取整只为让语义可被逐位复核）
const float k_unorm_scale = 255.0;

void main() {
    int width  = push_constant_1_0;
    int height = push_constant_1_1;

    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    // 局部变量名不得与 image uniform（src_image/census_image）同名或遮蔽，
    // 故用 center_v / nb_v / lo_bits / hi_bits（真机 NVIDIA C1115 教训）
    int center_v = int(imageLoad(src_image, coord).r * k_unorm_scale + 0.5);

    uint lo_bits = 0u;
    uint hi_bits = 0u;
    for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
        for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
            int raw_index = (dy + k_census_radius) * k_census_window + (dx + k_census_radius);
            // 中心像素不参与比较（自己与自己相等，取 0 也恒为 0，直接跳过）
            if (raw_index == k_census_radius * k_census_window + k_census_radius) continue;

            // 边界 clamp 复制边缘：源坐标钳到 [0, width-1] x [0, height-1]
            int ix = clamp(coord.x + dx, 0, width - 1);
            int iy = clamp(coord.y + dy, 0, height - 1);
            int nb_v = int(imageLoad(src_image, ivec2(ix, iy)).r * k_unorm_scale + 0.5);

            // 严格大于：相等取 0
            if (nb_v > center_v) {
                int bit = (raw_index < 24) ? raw_index : (raw_index - 1);
                if (bit < 32) {
                    lo_bits |= (1u << uint(bit));
                } else {
                    hi_bits |= (1u << uint(bit - 32));
                }
            }
        }
    }
    imageStore(census_image, coord, uvec4(lo_bits, hi_bits, 0u, 0u));
}
)";

// ═══════════════════════════════════════════════════════════════════════════
// Stereo Depth Census Match（Census 描述子 + Hamming 距离 + SAD 精化，GLSL 430）
// 职责：主匹配阶段的光照鲁棒版本。与 k_stereo_depth_glsl 的唯一区别是代价
//       度量——SAD 直接比灰度绝对差，曝光/增益一变整条代价曲线一起漂移；
//       Census 只保留邻域相对亮暗序关系，Hamming 距离对单调灰度变换不变。
// 与 SAD 版的分工（C2 回退口径）：
//   k_stereo_depth_glsl 逐字节保留、行为不变，即 census_enabled=false 的回退
//   路径。本段不替换它，而是与它并存，由 CPU 侧按开关选择上传哪一份源码。
//   这样回退是"换一个字符串"，不依赖任何运行期分支，也不存在两条路径共享
//   共享内存互相挤占的问题（两段若合一会把 LDS 需求叠加到 46368 B）。
// 三段式结构（与 SAD 版同构，只有度量不同）：
//   1) Pass A：沿视差轴对 Hamming 曲线做 [0.25, 0.5, 0.25] 三点平滑，滚动
//      三元组实现（每步只新算 1 次 Hamming），求平滑域最优
//   2) Pass B：排除最优邻域后重扫求平滑域次优，供唯一性检验
//   3) 亚像素：改回 SAD 域做三点二次曲线顶点拟合——Census 是分段常量的
//      位串距离，其曲线在整数视差上呈阶梯状，直接拿它做顶点拟合会把 delta
//      钉在 0；SAD 在 ±1 邻域内是连续曲线，适合拟合。Census 负责把 best_d
//      找对，SAD 只负责 best_d 附近半个像素的细化。
// 代价单位：Census 聚合代价取值 0..48*k_census_agg*k_census_agg（5x5 窗即 0..1200，
//   3x3 窗曾为 0..432），唯一性
//   检验的阈值因此是"位"而不是百分比——这就是 push_constant_1_5 语义变更的原因。
// 共享内存（合计 23680 B，真机 RTX 5060 实测 49152 可分配、65536 不可）：
//   s_left_raw      1024 B = 1024 像素 x 1 字节，4 像素打包进 1 个 uint
//   s_right_raw     4096 B = 4096 像素 x 1 字节，同上
//   s_right_census 18560 B = 20 x 116 个 uvec2 描述子（5x5 聚合窗）
//   GLSL 430 没有 8 位整数类型，原值必须按字节打包；LEFT_W=32、RIGHT_W=128
//   都是 4 的倍数，故按"每 4 个像素一个 uint"整字打包不会跨行。
// 为什么右目 Census 要单独装瓦片：右目描述子被左侧 96 列内所有 workgroup
//   复用（同一右像素被 96 个不同视差的匹配读到），必须走独立 dispatch 预算
//   一次再装 LDS。左目描述子只被本线程自己用，逐线程在寄存器里现算即可；
//   因为要支持块聚合，一个线程要算 k_census_agg^2 = 25 个描述子（5x5 窗；
//   3x3 窗时为 9 个），总量仍是每像素一次，不多算。
// binding: [0]=left_image  (r8,     readonly，左目灰度，Census 源)
//          [1]=right_image (r8,     readonly，右目灰度，SAD 精化源)
//          [2]=right_census_image (rg32ui, readonly，右目 48 位描述子，由
//              k_stereo_census_glsl 以右目为源图预计算一次)
//          [3]=disparity_image (r32f, writeonly，输出视差图)
// uniform: push_constant_1_0..1_5（width, height, block_size,
//          min_disparity, max_disparity, uniqueness_ratio，全部 int）
//   其中 uniqueness_ratio 语义已改为"绝对余量 x 10"，即最小代价余量
//   min_cost_margin = uniqueness_ratio / 10，单位为 Hamming 位。
// 【GLSL 铁律】局部变量名不得与 image uniform 同名或遮蔽（C1115 教训）。
// ═══════════════════════════════════════════════════════════════════════════
inline const char* k_stereo_depth_census_glsl = R"(
#version 430
layout(local_size_x = 16, local_size_y = 16) in;

layout(r8,     binding = 0) uniform readonly  image2D  left_image;          // 左目灰度（Census 源）
layout(r8,     binding = 1) uniform readonly  image2D  right_image;         // 右目灰度（SAD 精化源）
layout(rg32ui, binding = 2) uniform readonly  uimage2D right_census_image;  // 右目描述子（预计算）
layout(r32f,   binding = 3) uniform writeonly image2D  disparity_image;     // 输出视差图

// 【约束】uniform必须命名为push_constant_1_N，全部为int类型（旧框架约束）
uniform int push_constant_1_0;  // width：图像宽
uniform int push_constant_1_1;  // height：图像高
uniform int push_constant_1_2;  // block_size：SAD 精化窗边长（1~16）
uniform int push_constant_1_3;  // min_disparity：最小视差
uniform int push_constant_1_4;  // max_disparity：最大视差（遍历上界）
uniform int push_constant_1_5;  // uniqueness_ratio：绝对余量 x 10（单位 Hamming 位，<=0 关闭检验）

// ---------- 编译期 tile / 共享内存参数（与 k_stereo_depth_glsl 同值） ----------
const int TILE         = 16;   // 与 local_size 一致，每 workgroup 处理一个 tile
const int HALF_MAX     = 8;    // block_size 上限 16 对应的最大半块
const int DISP_MAX_RANGE = 96; // 视差搜索范围上限
const float k_disp_invalid = -1000.0; // 无效像素哨兵（约定见文件头）

const int LEFT_W  = TILE + 2 * HALF_MAX;                   // 32
const int LEFT_H  = TILE + 2 * HALF_MAX;                   // 32
const int RIGHT_W = TILE + 2 * HALF_MAX + DISP_MAX_RANGE;  // 128（x 方向含视差扩展）
const int RIGHT_H = TILE + 2 * HALF_MAX;                   // 32
const int LEFT_SIZE  = LEFT_W * LEFT_H;                    // 1024
const int RIGHT_SIZE = RIGHT_W * RIGHT_H;                  // 4096
const int LOCAL_THREADS = 256;                             // 16 x 16

// ---------- Census 参数（必须与 k_stereo_census_glsl 逐字一致） ----------
const int k_census_window = 7;
const int k_census_radius = 3;
// 中心像素的原始窗内序号：(3, 3) -> 3 * 7 + 3 = 24，不参与比较
const int k_census_center_raw = k_census_radius * k_census_window + k_census_radius;
// 灰度量化尺度：r8 unorm 还原成 0..255 整数再比较，与 Census 预计算同口径
const float k_unorm_scale = 255.0;

// ---------- Census 代价的聚合窗（与 block_size 解耦，固定 5x5） ----------
// 单像素 Hamming 是二值位串距离，值域只有 0..48 且分布离散，噪声纹理下相邻
// 视差的代价经常打平甚至反超，实测约 30% 像素会选错视差（见检查点实测表）。
// 因此必须像 SAD 那样在空间窗内聚合：把窗内每个像素的 Hamming 距离相加。
// 聚合窗固定 5x5 而不跟随 block_size 的理由：7x7 描述子本身已经是 48 次邻域
// 比较的聚合，再叠 5x5 后单点代价由 25 个描述子构成、噪声已被压住；而代价随
// 聚合窗面积线性增长，若跟随 block_size 取到 16 则每视差要做 289 次异或加
// 位计数，比 SAD 版 block=16 的 256 次减法加绝对值还贵，性能跃迁直接消失。
// 固定 5x5 后每视差恒为 25 次异或加 50 次位计数，与 block_size 无关。
// 为什么从 3x3 提到 5x5（T5 修复轮方向 B，用户 2026-12-10 裁定）：
//   3x3 窗在真实低纹理场景下代价面空间连贯性不足，LR 一致性检验后残留呈
//   碎片化孤立点，面积普遍 <=100，被 filterSpeckles(area<=100) 整片清空——
//   这是"深度都剔除没了"的结构性根因。5x5 把每点代价由 9 个描述子扩到 25 个，
//   等效于把代价面做了 2 倍半径的空间积分，残留连通面积随之变大。
//   代价：每视差异或加从 9 增至 25（2.78 倍），寄存器从 18 个 uint 增至 50 个。
const int k_census_half = 2;                       // 聚合窗半径 -> 5x5
const int k_census_agg  = 2 * k_census_half + 1;   // 5（窗边长；描述子总数 = 5x5 = 25）

// ---------- 右目 Census 瓦片 ----------
// 覆盖范围 = 输出 tile 的 16x16 像素，各向聚合窗半径 k_census_half 扩展，再在列向展开
// 全部视差 d ∈ [min, max-1]（宽度用 DISP_MAX_RANGE 而非 disp_range，与
// max_disparity 的绝对值无关，故正反两遍同一尺寸）。
// 锚点：源坐标 (tile_x - k_census_half - max_disparity + j, tile_y - k_census_half + i)。
// 取用下标：col_base = lx + max_disparity（块内偏移 bx - k_census_half 已含 -k_census_half，
//   与锚点里的 -k_census_half 相消，两者不可重复计），实际列下标 = col_base + bx - d。
// 覆盖复核（k_census_half = 2、k_census_agg = 5 即窗内 25 个描述子、DISP_MAX_RANGE = 96）：
//   列下标 = lx + bx + max_disparity - d，其中 bx ∈ [0, 4]、d ∈ [min, max)：
//     最小 0 + 0 - (max-1) + max = 1；
//     最大 15 + 4 - min + max = 19 + disp_range <= 19 + 96 = 115 < 116，未越界
//   行下标 = ly + by，其中 by ∈ [0, 4]（瓦片锚点的 -k_census_half 与装载原点的
//   -k_census_half 相消，故取用式不再带 k_census_half）：
//     最大 15 + 4 = 19 < 20，未越界
//   左目描述子光圈复核：中心像素取 ly+by-k_census_half 处，其 7x7 光圈最远到
//   ±(k_census_half + k_census_radius) = ±(2 + 3) = ±5，HALF_MAX = 8 >= 5，
//   故必然命中已装载的 s_left_raw 光圈区
//   注意这里不需要再留描述子半径 3——右目描述子已在 binding 2 的 rg32ui 图里按
//   像素预计算好，瓦片只是搬运。
const int k_rc_w = TILE + 2 * k_census_half + DISP_MAX_RANGE;  // 16 + 4 + 96 = 116
const int k_rc_h = TILE + 2 * k_census_half;                   // 16 + 4 = 20
const int k_rc_size = k_rc_w * k_rc_h;                         // 116 * 20 = 2320

// ---------- 共享内存（1024 + 4096 + 2320*8 = 23680 B） ----------
shared uint  s_left_raw[LEFT_SIZE / 4];      // 左目原值，4 像素打包 1 字
shared uint  s_right_raw[RIGHT_SIZE / 4];    // 右目原值，4 像素打包 1 字
shared uvec2 s_right_census[k_rc_size];      // 右目描述子瓦片

// 从打包字里取第 slot 个字节（slot 0..3 对应数组下标的低两位）
int unpack_u8(uint word, int slot) {
    return int((word >> uint(slot * 8)) & 0xFFu);
}

// 48 位描述子的 Hamming 距离：两路 32 位异或后各自数 1 的个数
int hamming48(uvec2 a, uvec2 b) {
    uvec2 diff_v = a ^ b;
    return bitCount(diff_v.x) + bitCount(diff_v.y);
}

// 视差 d 处的聚合代价：左目 5x5 描述子与右目对应描述子逐一异或求和。
// 左目 25 个描述子由调用方一次算好后放进寄存器（每线程只算一次，不随视差重算），
// 右目从共享瓦片取。row_base / col_base 是瓦片内本线程 5x5 窗左上角的行列基准。
float census_cost(in uvec2 lc_block[25], int row_base, int col_base, int d) {
    float sum_v = 0.0;
    for (int by = 0; by < k_census_agg; ++by) {
        int rc_row = row_base + by;
        for (int bx = 0; bx < k_census_agg; ++bx) {
            int idx = by * k_census_agg + bx;
            sum_v += float(hamming48(lc_block[idx],
                                     s_right_census[rc_row * k_rc_w + col_base + bx - d]));
        }
    }
    return sum_v;
}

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

    // ---------- 协作装载左目 tile 邻域（r8 原值，4 像素打包 1 字） ----------
    // s_left_raw 的第 idx 个字节对应源图 (tile_x - HALF_MAX + j, tile_y - HALF_MAX + i)，
    // idx = i * LEFT_W + j。LEFT_W 是 4 的倍数，故一个打包字恒在同一行内。
    for (int w = int(gl_LocalInvocationIndex); w < LEFT_SIZE / 4; w += LOCAL_THREADS) {
        uint packed_v = 0u;
        for (int s = 0; s < 4; ++s) {
            int idx = w * 4 + s;
            int i = idx / LEFT_W;
            int j = idx - i * LEFT_W;
            int ix = clamp(tile_x - HALF_MAX + j, 0, width - 1);
            int iy = clamp(tile_y - HALF_MAX + i, 0, height - 1);
            int raw_v = int(imageLoad(left_image, ivec2(ix, iy)).r * k_unorm_scale + 0.5);
            packed_v |= (uint(raw_v) << uint(s * 8));
        }
        s_left_raw[w] = packed_v;
    }

    // ---------- 协作装载右目 tile 邻域（x 方向扩展视差范围，边界 clamp） ----------
    // 锚点公式 tile_x - HALF_MAX - max_disparity 是正反两遍共用的同一式：反向
    // pass 由 CPU 侧把视差域取负（min/max 同时变号），max_disparity 变负后本式
    // 自动落到右目坐标的正确一侧。任何"按绝对值或按 disp_range 重写锚点"的
    // 改动都会让反向 pass 静默错位（代价面整体平移，输出看起来仍像视差图）。
    for (int w = int(gl_LocalInvocationIndex); w < RIGHT_SIZE / 4; w += LOCAL_THREADS) {
        uint packed_v = 0u;
        for (int s = 0; s < 4; ++s) {
            int idx = w * 4 + s;
            int i = idx / RIGHT_W;
            int j = idx - i * RIGHT_W;
            int ix = clamp(tile_x - HALF_MAX - max_disparity + j, 0, width - 1);
            int iy = clamp(tile_y - HALF_MAX + i, 0, height - 1);
            int raw_v = int(imageLoad(right_image, ivec2(ix, iy)).r * k_unorm_scale + 0.5);
            packed_v |= (uint(raw_v) << uint(s * 8));
        }
        s_right_raw[w] = packed_v;
    }

    // ---------- 协作装载右目描述子瓦片 ----------
    // s_right_census[i * k_rc_w + j] 对应源图
    // (tile_x - k_census_half - max_disparity + j, tile_y - k_census_half + i)。
    // 锚点同样只用 max_disparity 的代数值，正反两遍同一式。
    // 装载规模复核（k_census_half = 2）：k_rc_size = 2320 = 9.06 轮 x 256 线程，
    // 即每线程最多装 10 个描述子；i 遍历 [0, 19]、j 遍历 [0, 115]。
    for (int idx = int(gl_LocalInvocationIndex); idx < k_rc_size; idx += LOCAL_THREADS) {
        int i = idx / k_rc_w;
        int j = idx - i * k_rc_w;
        int ix = clamp(tile_x - k_census_half - max_disparity + j, 0, width - 1);
        int iy = clamp(tile_y - k_census_half + i, 0, height - 1);
        s_right_census[idx] = imageLoad(right_census_image, ivec2(ix, iy)).xy;
    }

    barrier();  // 共享内存装载同步

    // 越界输出线程只参与装载，不产出视差
    ivec2 coord = ivec2(gl_GlobalInvocationID.xy);
    if (coord.x >= width || coord.y >= height) return;

    // 本线程在共享数组中的基准下标（与 SAD 版同式）
    int lx = int(gl_LocalInvocationID.x);
    int ly = int(gl_LocalInvocationID.y);
    int l_base = (ly + HALF_MAX) * LEFT_W + (lx + HALF_MAX);
    int r_base = (ly + HALF_MAX) * RIGHT_W + (lx + HALF_MAX + max_disparity);

    // ---------- 左目 5x5 描述子块：逐线程在寄存器里现算 ----------
    // 邻域取自 s_left_raw 的光圈区。第 (by, bx) 个描述子以
    // 像素 (ly + HALF_MAX + by - k_census_half, lx + HALF_MAX + bx - k_census_half)
    // 为中心，其 7x7 光圈最远到 ±(k_census_half + k_census_radius) = ±5，
    // 光圈 HALF_MAX = 8 >= 5，故必然命中已装载数据。
    // 位序与比较语义与 k_stereo_census_glsl 逐位一致：raw 序号去中心后前移，
    // bit 0..31 进 lo，bit 32..47 进 hi，严格大于才置位。
    // 【寄存器压力】lc_block 是 25 个 uvec2 = 50 个 uint 寄存器/线程。GLSL 允许
    // 编译期索引的常量数组驻留寄存器，但 50 个已经逼近多数实现的舒适区；若驱动
    // 把它降级到 local memory（spill），每视差 25 次取用会变成 25 次私有内存读，
    // 耗时会明显劣化。实测对比见 T5 修复轮检查点（3x3 版 21536B/约 20ms 匹配 vs
    // 5x5 版 23680B 的匹配耗时）。若劣化明显，取舍方向是改成两层循环不预存全部
    // 25 个描述子（每次 census_cost 内现算，异或加不变但描述子算 96 遍），或按行
    // 复用（每行 5 个描述子滚动）。
    uvec2 lc_block[25];
    for (int by = 0; by < k_census_agg; ++by) {
        for (int bx = 0; bx < k_census_agg; ++bx) {
            int blk_idx = by * k_census_agg + bx;
            int center_idx = l_base + (by - k_census_half) * LEFT_W + (bx - k_census_half);
            int center_v = unpack_u8(s_left_raw[center_idx >> 2], center_idx & 3);
            uint lc_lo = 0u;
            uint lc_hi = 0u;
            for (int dy = -k_census_radius; dy <= k_census_radius; ++dy) {
                for (int dx = -k_census_radius; dx <= k_census_radius; ++dx) {
                    int raw_index = (dy + k_census_radius) * k_census_window
                                  + (dx + k_census_radius);
                    if (raw_index == k_census_center_raw) continue;  // 中心不参与比较
                    int nb_idx = center_idx + dy * LEFT_W + dx;
                    int nb_v = unpack_u8(s_left_raw[nb_idx >> 2], nb_idx & 3);
                    if (nb_v > center_v) {  // 严格大于：相等取 0
                        int bit = (raw_index < k_census_center_raw) ? raw_index : (raw_index - 1);
                        if (bit < 32) {
                            lc_lo |= (1u << uint(bit));
                        } else {
                            lc_hi |= (1u << uint(bit - 32));
                        }
                    }
                }
            }
            lc_block[blk_idx] = uvec2(lc_lo, lc_hi);
        }
    }

    // 本线程 5x5 聚合窗在右目瓦片里的基准：行固定 ly，列随 d 左移。
    // 瓦片左边界对应源坐标 tile_x - k_census_half - max_disparity，而每个
    // 描述子的块内偏移 (bx - k_census_half) 已自带 -k_census_half，两者相消，
    // 故列基准是 lx + max_disparity（不是 lx + k_census_half + max_disparity，
    // 多减的那一项会让整块代价面平移 1 列）。
    // 列下标 = lx + bx + max_disparity - d ∈ [1, 19 + disp_range] ⊂ [0, 115]。
    // 行下标 = ly + by ∈ [0, 19] ⊂ [0, 19]（瓦片高 20）。
    int rc_row_base = ly;
    int rc_col_base = lx + max_disparity;

    // ---------- Pass A：视差轴滚动平滑 + 平滑域最优选取（Census 聚合代价） ----------
    // 结构与 SAD 版完全同构，只是每次 SAD(d) 换成一次 5x5 聚合 Hamming——比较
    // 次数从 block^2 次减法加绝对值降到 25 次异或加 50 次位计数，且与 block_size
    // 无关，这是本轮性能跃迁的来源。
    float best_sm = 1e30;
    int   best_d  = min_disparity;
    if (disp_range == 1) {
        // 域宽 1：无邻域可平滑，直接取该视差的聚合代价作唯一候选
        best_d = min_disparity;
        best_sm = census_cost(lc_block, rc_row_base, rc_col_base, min_disparity);
    } else {
        // 种子：先算 d = min 与 d = min+1 两个滚动值，供左端半窗与首个内部候选
        float s_prev2 = census_cost(lc_block, rc_row_base, rc_col_base, min_disparity);
        float s_prev1 = census_cost(lc_block, rc_row_base, rc_col_base, min_disparity + 1);
        // 左端半窗候选（域无更左邻域）
        best_sm = 0.75 * s_prev2 + 0.25 * s_prev1;
        best_d  = min_disparity;
        // 内部候选：d 从 min+2 起，每步新算代价，产出中心 d-1 的平滑值
        for (int d = min_disparity + 2; d < max_disparity; ++d) {
            float s_cur = census_cost(lc_block, rc_row_base, rc_col_base, d);
            float cand_sm = 0.25 * s_prev2 + 0.5 * s_prev1 + 0.25 * s_cur;
            if (cand_sm < best_sm) {
                best_sm = cand_sm;
                best_d  = d - 1;
            }
            s_prev2 = s_prev1;  // 滚动：窗口右移一格
            s_prev1 = s_cur;
        }
        // 右端半窗候选（循环结束时 s_prev2 = cost(max-2)、s_prev1 = cost(max-1)）
        float end_sm = 0.25 * s_prev2 + 0.75 * s_prev1;
        if (end_sm < best_sm) {
            best_sm = end_sm;
            best_d  = max_disparity - 1;
        }
    }

    // ---------- Pass B：平滑域次优代价（唯一性检验，仅阈值 > 0 时执行） ----------
    // 次优定义与 Pass A 候选域同构：排除 best 邻域（|d - best_d| <= 1）后取最小
    // 平滑值。必须整遍重扫而不能在 Pass A 里顺带维护——best 链式相邻替换时会把
    // 旧 best 永久丢弃，次优被高估、歧义漏判。
    // 阈值 <= 0 时整遍跳过：唯一性检验关闭、次优无消费者；亚像素不依赖本遍。
    // 退化：域宽 1/2 时无非邻域候选，second_sm 保持初值，检验视为通过。
    float second_sm = 1e30;
    if (push_constant_1_5 > 0 && disp_range >= 2) {
        float s_prev2 = census_cost(lc_block, rc_row_base, rc_col_base, min_disparity);
        float s_prev1 = census_cost(lc_block, rc_row_base, rc_col_base, min_disparity + 1);
        if (abs(min_disparity - best_d) > 1) {  // 左端半窗候选
            float cand_sm = 0.75 * s_prev2 + 0.25 * s_prev1;
            if (cand_sm < second_sm) second_sm = cand_sm;
        }
        for (int d = min_disparity + 2; d < max_disparity; ++d) {
            float s_cur = census_cost(lc_block, rc_row_base, rc_col_base, d);
            if (abs((d - 1) - best_d) > 1) {  // 中心 d-1 的内部候选
                float cand_sm = 0.25 * s_prev2 + 0.5 * s_prev1 + 0.25 * s_cur;
                if (cand_sm < second_sm) second_sm = cand_sm;
            }
            s_prev2 = s_prev1;
            s_prev1 = s_cur;
        }
        if (abs((max_disparity - 1) - best_d) > 1) {  // 右端半窗候选
            float cand_sm = 0.25 * s_prev2 + 0.75 * s_prev1;
            if (cand_sm < second_sm) second_sm = cand_sm;
        }
    }

    // ---------- 唯一性检验：绝对余量口径 ----------
    // SAD 版的判据是相对百分比（second < best * (1 + ratio/100)），因为它比的是
    // 灰度绝对差，量纲随图像增益漂移，只有比值可比。Hamming 距离是位计数，
    // 量纲固定（0..48），"次优比最优差多少位"本身就是可移植的绝对量，故改用
    // second_sm < best_sm + margin 判歧义。margin = uniqueness_ratio / 10，
    // 即 push_constant_1_5 以 0.1 位为最小刻度（20 表示 2 位）。
    bool valid = true;
    if (push_constant_1_5 > 0 &&
        second_sm < best_sm + float(push_constant_1_5) / 10.0) {
        valid = false;
    }

    // ---------- 亚像素插值：SAD 域三点二次曲线顶点拟合 ----------
    // 不用 Hamming 曲线做拟合：位串距离在整数视差上是阶梯函数，三点拟合会把
    // delta 钉在 0 或跳到端点，等于放弃亚像素。SAD 在 ±1 邻域内是连续曲线，
    // 与 SAD 版同一套公式。中心点不能复用 Pass A 的 best_sm（那是 Hamming 域，
    // 与两侧 SAD 域数值不同量纲，直接相减得到的是无意义的差），故中心也按
    // 同一 SAD 平滑公式局部重算：sm(best_d) = 0.25*SAD(best_d-1) +
    // 0.5*SAD(best_d) + 0.25*SAD(best_d+1)。
    // 原值虽以 u8 存放，但顶点公式分子分母同为 SAD 量纲，整体 255 倍缩放约掉，
    // delta 与浮点原值计算逐位等价（浮点舍入差在 1e-6 量级）。
    // 边界退化：best_d 落在闭域端点（min 或 max-1）时缺一侧邻域候选，无 delta
    // （整数视差输出），与原实现的开区间条件语义一致。
    float out_disp = k_disp_invalid;  // 无效像素写哨兵值（约定见文件头）
    if (valid) {
        float delta = 0.0;
        // best_d 在开区间 (min_disparity, max_disparity-1) 内才有 d-1/d+1 候选
        if (best_d > min_disparity && best_d < max_disparity - 1) {
            float sad_c = 0.0;  // 中心 raw SAD，左右两侧平滑公式共享
            for (int dy = -half_block; dy <= half_block; ++dy) {
                for (int dx = -half_block; dx <= half_block; ++dx) {
                    int li = l_base + dy * LEFT_W + dx;
                    int ri = r_base - best_d + dy * RIGHT_W + dx;
                    sad_c += abs(float(unpack_u8(s_left_raw[li >> 2], li & 3)) -
                                 float(unpack_u8(s_right_raw[ri >> 2], ri & 3)));
                }
            }
            // 左邻 raw SAD 与右邻 raw SAD：两个邻点无论走哪支都要用，先算一次
            float sad_m0 = 0.0;
            for (int dy = -half_block; dy <= half_block; ++dy) {
                for (int dx = -half_block; dx <= half_block; ++dx) {
                    int li = l_base + dy * LEFT_W + dx;
                    int ri = r_base - (best_d - 1) + dy * RIGHT_W + dx;
                    sad_m0 += abs(float(unpack_u8(s_left_raw[li >> 2], li & 3)) -
                                  float(unpack_u8(s_right_raw[ri >> 2], ri & 3)));
                }
            }
            float sad_p0 = 0.0;
            for (int dy = -half_block; dy <= half_block; ++dy) {
                for (int dx = -half_block; dx <= half_block; ++dx) {
                    int li = l_base + dy * LEFT_W + dx;
                    int ri = r_base - (best_d + 1) + dy * RIGHT_W + dx;
                    sad_p0 += abs(float(unpack_u8(s_left_raw[li >> 2], li & 3)) -
                                  float(unpack_u8(s_right_raw[ri >> 2], ri & 3)));
                }
            }
            // 左邻候选平滑值 sm(best_d-1)
            float sm_left;
            if (best_d - 1 == min_disparity) {
                // 左端候选是半窗（域边界无更左邻域）
                sm_left = 0.75 * sad_m0 + 0.25 * sad_c;
            } else {
                float sad_l = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        int li = l_base + dy * LEFT_W + dx;
                        int ri = r_base - (best_d - 2) + dy * RIGHT_W + dx;
                        sad_l += abs(float(unpack_u8(s_left_raw[li >> 2], li & 3)) -
                                     float(unpack_u8(s_right_raw[ri >> 2], ri & 3)));
                    }
                }
                sm_left = 0.25 * sad_l + 0.5 * sad_m0 + 0.25 * sad_c;
            }
            // 右邻候选平滑值 sm(best_d+1)
            float sm_right;
            if (best_d + 1 == max_disparity - 1) {
                // 右端候选是半窗（域边界无更右邻域）
                sm_right = 0.25 * sad_c + 0.75 * sad_p0;
            } else {
                float sad_r = 0.0;
                for (int dy = -half_block; dy <= half_block; ++dy) {
                    for (int dx = -half_block; dx <= half_block; ++dx) {
                        int li = l_base + dy * LEFT_W + dx;
                        int ri = r_base - (best_d + 2) + dy * RIGHT_W + dx;
                        sad_r += abs(float(unpack_u8(s_left_raw[li >> 2], li & 3)) -
                                     float(unpack_u8(s_right_raw[ri >> 2], ri & 3)));
                    }
                }
                sm_right = 0.25 * sad_c + 0.5 * sad_p0 + 0.25 * sad_r;
            }
            // 中心平滑值（SAD 域，与两侧同量纲）
            float sm_center = 0.25 * sad_m0 + 0.5 * sad_c + 0.25 * sad_p0;
            // 顶点公式：分母接近 0（三点近似共线）时不偏移
            float denom = sm_left - 2.0 * sm_center + sm_right;
            if (abs(denom) >= 1e-6) {
                delta = 0.5 * (sm_left - sm_right) / denom;
            }
            delta = clamp(delta, -0.5, 0.5);
        }
        out_disp = float(best_d) + delta;
    }

    imageStore(disparity_image, coord, vec4(out_disp, 0.0, 0.0, 1.0));
}
)";

} // namespace CV::gpu::shaders
