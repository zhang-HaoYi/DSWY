// stereo_depth_shader.h - 双目 SAD 块匹配视差计算着色器（GLSL）
//
// 职责：
// - 双目立体匹配：对已校正的左右目灰度图做 SAD（绝对差之和）块匹配，
//   为每个输出像素在 [min_disparity, max_disparity) 视差范围内穷举候选视差 d，
//   对右目按 (x - d, y) 采样，取块内 SAD 最小的 d 作为该像素视差输出
// - 唯一性检验：两遍法精确实现——第一遍穷举取最优，第二遍对排除最优邻域
//   （|d - best_d| <= 1）的候选重算 SAD 取最小作为次优代价；次优代价 <
//   最优代价 * (1 + uniqueness_ratio/100) 时判为歧义匹配，输出无效值
// - 亚像素插值：最优视差落在搜索区间内部时，用 d-1/d/d+1 三点 SAD 做二次曲线
//   顶点拟合，把视差细化到亚像素（delta clamp 到 [-0.5, 0.5]）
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
// uniform 约束（沿用 AI 模块旧框架约束：uniform 必须命名为 push_constant_1_N，
// 全部为 int 类型，经 set_push_constants 以 uint32 位模式上传、着色器内按 int 解读）：
//   push_constant_1_0 = width          图像宽（像素，>0）
//   push_constant_1_1 = height         图像高（像素，>0）
//   push_constant_1_2 = block_size     匹配块边长（1~16，偶数时按 half = block_size/2
//                                      处理；块内遍历 [-half, half) 半开区间）
//   push_constant_1_3 = min_disparity  最小视差（可为负，按位模式经 uint 传入）
//   push_constant_1_4 = max_disparity  最大视差（遍历上界，> min_disparity）
//   push_constant_1_5 = uniqueness_ratio 唯一性检验阈值（%，>0 启用检验，<=0 关闭）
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

    // ---------- SAD 块匹配第一遍：穷举视差取最小代价 ----------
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
            best_d    = d;
        }
    }

    // ---------- 第二遍：重算全部非相邻候选 SAD，得到精确次优代价 ----------
    // 次优定义 = 排除 best 邻域（|d - best_d| <= 1）后的最小 SAD，两遍法在确定
    // best_d 后直接按定义计算（与 OpenCV SGBM 精确语义一致）。单 pass 边匹配边
    // 维护次优在 best 链式相邻替换（如 d→d+1→d+2 代价递减连续夺位）时会因
    // "与新 best 相邻"把旧 best 永久丢弃，导致次优被高估、歧义漏判，故改两遍法。
    // 代价：整体多花一遍 SAD（约 2×，GPU 余量充足可接受）。无非相邻候选时
    // second_cost 保持初始 1e30，检验视为通过。
    // 【R2.2 顺修】uniqueness_ratio <= 0 时唯一性检验被关闭、次优代价无消费者，
    // 整遍跳过（此前仅检验处短路，ratio=0 时白算一遍 SAD）
    float second_cost = 1e30;
    if (push_constant_1_5 > 0) {
        for (int d = min_disparity; d < max_disparity; ++d) {
            if (abs(d - best_d) <= 1) continue;  // best 邻域候选不参与次优
            float sad = 0.0;
            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    sad += abs(s_left[l_base + dy * LEFT_W + dx] -
                               s_right[r_base - d + dy * RIGHT_W + dx]);
                }
            }
            if (sad < second_cost) {
                second_cost = sad;
            }
        }
    }

    // ---------- 唯一性检验：次优代价不够差（匹配存在歧义）则判无效 ----------
    bool valid = true;
    if (push_constant_1_5 > 0 &&
        second_cost < best_cost * (1.0 + float(push_constant_1_5) / 100.0)) {
        valid = false;
    }

    // ---------- 亚像素插值：d-1/d/d+1 三点 SAD 二次曲线顶点拟合 ----------
    float out_disp = k_disp_invalid;  // 无效像素写哨兵值（约定见文件头）
    if (valid) {
        float delta = 0.0;
        // best_d 在开区间 (min_disparity, max_disparity-1) 内才有完整的 d-1/d+1 邻域
        if (best_d > min_disparity && best_d < max_disparity - 1) {
            // 重算 d-1 / d+1 的 SAD：内联同款共享内存三重循环（约 +2 次 SAD/像素）
            float cost_dm1 = 0.0;
            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    cost_dm1 += abs(s_left[l_base + dy * LEFT_W + dx] -
                                    s_right[r_base - (best_d - 1) + dy * RIGHT_W + dx]);
                }
            }
            float cost_dp1 = 0.0;
            for (int dy = -half_block; dy < half_block; ++dy) {
                for (int dx = -half_block; dx < half_block; ++dx) {
                    cost_dp1 += abs(s_left[l_base + dy * LEFT_W + dx] -
                                    s_right[r_base - (best_d + 1) + dy * RIGHT_W + dx]);
                }
            }
            // 二次曲线顶点公式：分母接近 0（三点近似共线）时不偏移
            float denom = cost_dm1 - 2.0 * best_cost + cost_dp1;
            if (abs(denom) >= 1e-6) {
                delta = 0.5 * (cost_dm1 - cost_dp1) / denom;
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
// 在遮挡边界处另有 ±1 取整误差，合计约 1.5；过小会过度剔除边缘有效视差、
// 过大放走假视差，1.5 为质量/召回的经验折中。策略常量固化在着色器内，
// 不新增公有参数
const float k_lr_tol = 1.5;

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

} // namespace CV::gpu::shaders
