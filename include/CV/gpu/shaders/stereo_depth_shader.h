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
//   s_left  : tile ± HALF_MAX 光圈，32×32 float
//   s_right : tile ± HALF_MAX 光圈 + x 方向扩展 DISP_MAX_RANGE，128×32 float
//   合计 5120 float ≈ 20KB（低于 GLSL 430 保证的 32KB 最低共享内存）
//   闭区间光圈边界复核（最坏 half_block = HALF_MAX = 8，即 block_size=16）：
//   s_left 行索引 ly+8+dy 最大 15+8+8 = 31 < LEFT_H=32 ✓，列 lx+8±8 ∈ [0,31] ✓，
//   均未越出 32；s_right 列向 dx 仍在 ±8 内（闭区间仅比原半开区间右边界多 1 列），
//   lx+8+(max-d)+dx ∈ [1,127] < RIGHT_W=128 ✓，行向与 s_left 同 ✓

#pragma once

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
    // 次数 N（整体仍约 2N，GPU 余量充足可接受）。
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
// 性能：每像素 2 次 imageLoad + 常数比较，相对主着色器两遍 SAD 可忽略；
//       R2.2 后 GPU 总计算量约为主着色器单跑的 2 倍（正/反各两遍 SAD），
//       GPU 余量充足可接受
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

} // namespace CV::gpu::shaders
