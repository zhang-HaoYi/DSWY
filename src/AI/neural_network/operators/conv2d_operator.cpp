// conv2d_operator.cpp - 卷积算子实现
// 实现 Conv2dOperator 的有状态前向/反向与注册
//
// 实现要点：
// - 卷积实现为 im2col + core::gemm：
//     前向：输出 [Cout,Hout,Wout]，先 im2col 展开 [Cin*k*k, Hout*Wout]
//           再 y = W * col + bias（W 形状 [Cout, Cin*k*k]）
//     反向：dw = grad * col^T，db = 沿空间求和 grad，
//           grad_col = W^T * grad，col2im 还原 dx
// - 输入为单样本 [C,H,W]（NCHW），梯度纯累积（不除 batch）
// - init_params 用 He 初始化（std = sqrt(2 / (Cin*k*k))），bias 归零

#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/intraop_parallel.h"
// T4c：算子内并行宽度由「负载/规模感知决策器」给出（decide_intraop/run_intraop_decided/
// note_intraop_decision），取代旧的静态列阈值
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/core/fp16.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/shaders/conv2d_shader.h"
#include "AI/neural_network/gpu/shaders/conv2d_gemm_shader.h"
// P2：fp16/fp32 变体三轴选择（name 独立纪律收口，CPU 可测）
#include "AI/neural_network/gpu/shaders/fp16_select.h"
// 静默回退可见化（spec S7 / 计划 Task 7 Step 1）：回退台账
#include "AI/neural_network/compute/gpu_path_telemetry.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <any>
#include <random>
#include <cstring>
#include <cstdlib>
#include <string>

namespace AI::neural_network::operators {

namespace {

// T5：反向 dW/db 并行开关（MYLIB_V3_CONV_BWD_PARALLEL，每调用读 env，同进程可切）：
//   "0" = 旧内核（dW/db 均逐元素串行）；"2" = 仅 db 并行（dW 旧内核）；其余（含未设，
//   缺省）= db 恒走 256 线程组归约，dW 仅小 WN（OC*IC*K*K<=1024）走组归约（大 WN 与
//   fp16 仍走旧内核）。空间分段+二段归约版 dW 已弃用（同窗配对 A/B 与旧内核持平）。
inline bool conv_bwd_parallel_enabled() {
    const char* e = std::getenv("MYLIB_V3_CONV_BWD_PARALLEL");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}
inline bool conv_bwd_dw_parallel_enabled() {
    const char* e = std::getenv("MYLIB_V3_CONV_BWD_PARALLEL");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0') &&
           !(e != nullptr && e[0] == '2' && e[1] == '\0');
}
// T5 归因开关：MYLIB_V3_CONV_GEMM8=1 时 fp32 前向 GEMM 回到改动前的 8×8 分块内核
//（缺省 0 = 32×32 分块）。仅用于同窗 A/B 判定分块收益；取值由检查点记录后固定。
inline bool conv_gemm8_enabled() {
    const char* e = std::getenv("MYLIB_V3_CONV_GEMM8");
    return e != nullptr && e[0] == '1' && e[1] == '\0';
}
// T2：conv2d GPU 反向（fp32 + DX12）新分块内核开关（MYLIB_V3_CONV_BWD_GEMM，缺省开；
// "0" 回退旧逐元素/组归约内核，供同窗 A/B 与回退）。仅影响反向 dX 与 dW；db 仍走
// 既有并行内核。
inline bool conv_bwd_gemm_enabled() {
    const char* e = std::getenv("MYLIB_V3_CONV_BWD_GEMM");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}
// T9：1x1 卷积反向直达路径开关（每调用读 env，同进程可切；缺省开、仅精确 "0" 关；
// 缺省极性由 batch8 同窗 A/B 决定，见 train.md 开关表）：
//   MYLIB_V3_CONV_BWD_1X1_DX：k=1,S=1,P=0 且 IC>=32 的 dX 免 col_dy 物化，直接以 dy 为
//       右矩阵做 32x32 分块 GEMM（单 dispatch，省一次 col dispatch 与 col 缓冲）；0=回退
//       既有 col_dy + GEMM 路径。累加序与 col+GEMM 逐项一致（均沿 OC 升序）。
//   MYLIB_V3_CONV_BWD_1X1_DW：k=1 的 dW 绕过 OC*IC*K*K>=1024 规模门槛走 GEMM（split-K +
//       reduce）；0=回退既有 WN<=1024 组归约 / 逐元素核。非 1x1 卷积仍守原门槛。
//   MYLIB_V3_CONV_BWD_DWDB_FUSE：dW GEMM 链顺带产出 db（GEMM 核按 split 累加 dy 行和，
//       splits==1 直写 db；splits>1 由 reduce 核同时收口 dW 与 db），省去 Step 3 的独立
//       db dispatch；0=db 仍走独立 256 线程组归约核。仅 use_dw_gemm 路径生效。
inline bool conv_bwd_1x1_dx_enabled() {
    const char* e = std::getenv("MYLIB_V3_CONV_BWD_1X1_DX");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}
inline bool conv_bwd_1x1_dw_enabled() {
    const char* e = std::getenv("MYLIB_V3_CONV_BWD_1X1_DW");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}
inline bool conv_bwd_dwdb_fuse_enabled() {
    const char* e = std::getenv("MYLIB_V3_CONV_BWD_DWDB_FUSE");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}
// T14（路线 B native half）开关（每调用读 env；只认 "0" = 关，未设/其他 = 缺省开；
// 缺省极性由同窗 A/B 证明，见 train.md 开关表）：
//   MYLIB_V3_FP16_CONV_GEMM32：fp16 前向 GEMM 改用 32×32 分块（native `_fp16_native`
//       变体；路线 A 的 fp16 变体保持 8×8 不改）。0 = 回退 T13 的 8×8 fp16 路径。
//   MYLIB_V3_FP16_CONV_BWD_GEMM：fp16 反向走 GEMM 快路（col + dX + 1×1 直达 + dW/db
//       融合的 native 变体；仅路线 B/非 LEGACY/native 可用时生效）。0 = 回退 T13 的
//       旧逐元素/组归约 fp16 反向。
inline bool conv_fp16_gemm32_enabled() {
    const char* e = std::getenv("MYLIB_V3_FP16_CONV_GEMM32");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}
inline bool conv_fp16_bwd_gemm_enabled() {
    const char* e = std::getenv("MYLIB_V3_FP16_CONV_BWD_GEMM");
    return !(e != nullptr && e[0] == '0' && e[1] == '\0');
}

// 从配置读取整数结构参数（支持 int / double），缺失返回默认值
size_t get_uint_param(const OperatorConfig& config, const std::string& key, size_t default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) {
        return default_val;
    }
    try {
        if (auto p = std::any_cast<int>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<float>(&it->second)) {
            return static_cast<size_t>(*p);
        }
    } catch (...) {}
    return default_val;
}

// ── P2-D（2026-10-21）：CPU 反向缓存 half 存储辅助 ──
// 门控：compute::compute_context::instance().fp16_storage() —— 由
// DAGTrainer::run 的 compute::precision_scope 置位，其源即既有
// TrainConfig::autocast（C1b：零新增配置键）。OFF 轨（autocast=0 缺省）
// 恒 false ⇒ 下方各调用点整段走改前 fp32 分支，位级保旧（C1）。
// 转换单源：core/fp16.h（RNE）；数组级可走 F16C 快速路径（与标量对拍钉死，
// 见 test_fp16_f16c）。存储 half、计算 fp32——路线 A 同构（C4）。
inline bool p2d_half_storage() {
    return compute::compute_context::instance().fp16_storage();
}

// float → packed half 字（(n+1)/2 个 uint32；偶→低半字、奇→高半字）
void p2d_pack(const float* src, size_t n, core::aligned_vector<uint32_t>& words) {
    words.resize((n + 1) / 2);
    if (n == 0) { words.clear(); return; }
    core::pack_half2x16_fast(src, n, words.data());
}

// packed half 字 → float（元素数由调用方给出；奇数长度末字高半字半空不读越界）
void p2d_unpack(const core::aligned_vector<uint32_t>& words, size_t n, float* dst) {
    if (n == 0) return;
    core::unpack_half2x16_fast(words.data(), n, dst);
}

// ==============================================================================
// T4b：conv2d 算子内多线程内核（按输出空间列切分）
// ==============================================================================
//
// 切分方式（T4 起：列单元 = 16 列 tile + 尾部单列，**不再是行单元/oh 段**）：
// 每个样本的 out_spatial = Hout*Wout 个输出空间列切成 `ntiles + tail` 个**列单元**
// （详见下方「列单元布局」），N 个样本各展开一份 ⇒ blocks 按 `units = N*(ntiles+tail)`
// 均分。每个块在**自己的列区间**内完成 im2col → GEMM → +bias 三段，块与块之间没有任何
// 共享写（列区间互不重叠），因此不存在跨块归约，也不需要汇总步骤。
//
// 为什么必须按 16 列 tile 切（T4 的根因与修法）：
//   gemm 的列（N 维）路径分两类 —— 整 16 列走 AVX 微核 FMA 链、尾部 <16 列走标量余数。
//   旧的「行单元」切法块首列 j0 = oh0*Wout（Wout=40/20/10/5 ⇒ 永远不是 16 的倍数），
//   同一列在算子内并行与整段 gemm 里落到**不同路径** ⇒ 1~3 ULP 差异 ⇒ 位级门过不去。
//   按 tile 切后块的列分类与整段 gemm 完全一致（论证见下），逐位相等。
//
// 为什么按“空间列（GEMM 的 N 维）”切，而不是按“输出通道（M 维）”切：
// 推理卷积的 M = out_channels 常常只有 16~64，M 维即使切也只能切出 2~8 块（gemm_mt
// 的行块还受微核 M=8 的对齐下限约束），吃不满 16~32 核；而空间维动辄上万列，块数充足。
//
// 累加顺序（结果一致性依据）：
//   每个输出元素 (co, j) = Σ_k W[co][k] * col[k][j]，再 + bias[co]；
//   k 的累加顺序由与单线程**同一份** gemm_with_impl 内核决定（块只改「哪些 j 在哪个
//   线程算」，不改 k 的顺序、不改 N 余数的标量序）⇒ 与单线程路径**逐位一致**，
//   强于方案要求的 ≤1e-5（实测见 tests/ai/neural_network/test_intra_op_parallel.cpp）。
//
// 与 gemm_mt 的双重并行（方案 §6 T4b 明确要求「选一种一致策略」）：
//   **二选一，绝不叠加**。
//   · 块数 >= 2（空间维够切）：块内把线程局部 intra-op 提示显式置 **0**
//     （`run_intraop_blocks(..., block_hint = 0, ...)`），块内的 `core::gemm()`
//     因此走单线程内核，不会再触发 gemm_mt 的 M 行块切分 ⇒ 本算子只占一层并行；
//   · 块数 == 1（空间维太小，如 1×1 卷积 / 极小特征图）：**整段走原单线程路径**，
//     把提示留给 `gemm()` → `gemm_mt` 的 M 行块切分 ⇒ 也只占一层并行。
//   两条路覆盖的规模互补，合起来在任意形状上都不会出现「外层 m 块 × 内层 n 块」的
//   超额订阅（那会把池线程数乘性放大，既慢又抖）。
//
// 池任务上下文（`runtime::in_pool_task()`，例如 V2 帧内 inter-op 把节点投进池里跑）：
//   块执行器检测到池任务即**退化为单线程内联执行**并计数（intraop_op_stats::
//   fallback_in_pool），绝不“提交 + 同步等待”（那会 worker 占线等自己派发的任务 ⇒
//   死锁）。退化后数值结果不变（同一切分、只是串行算完）。

// T4c：旧的静态阈值 `kConvColMinColsPerBlock = 256`（每块至少 256 个空间列）已删除——
// 它只看形状、不看负载与实测开销，是 @160 单帧延迟净退步的根因之一。切块数现由
// `core::decide_intraop` 按「实测单位工作量耗时 + 实测派发/收割开销 + 当前负载」给出
// （见 core/intraop_scheduler.h 与 docs/开发手册/ai/neural_network/core/intraop_scheduler.md）。

// 列单元布局（T4「十六列对齐」）：把一个样本的 out_spatial 个输出空间列分成
//   · 前 ntiles 个单元，每单元 = 1 个完整的 16 列 tile，列区间 [u*16, (u+1)*16)；
//   · 尾部 tail = out_spatial % 16 个单元，每单元 = 1 列，列区间 [nvec + (u-ntiles), …)。
// N 个样本各按同一布局展开 ⇒ 全局单元号 = 样本号 × units_per_sample + 样本内单元号。
//
// 为什么单元必须按 16 列 tile 切（而不是按整行/oh 段切）：
//   gemm 的列（N 维）路径按「整 16 列的 AVX 微核（FMA 链）」与「尾部 <16 列的标量
//   余数」分成两类；块首列若不落在 16 的倍数上，同一列在块内与整段 gemm 里会落到
//   不同路径 ⇒ 1~3 ULP 差异 ⇒ 位级门（memcmp==0）过不去。按 tile 切后：
//     · 全在 tile 区 ⇒ 块起止都是 16 的倍数，整段走向量路径；
//     · 跨 tile 区与尾部 ⇒ 前 16k 列向量 + 末 r 列标量，与整段 gemm 的列分类相同；
//     · 全在尾部 ⇒ 块内 N<16 ⇒ 全标量，与整段 gemm 的尾部列逐列同序。
//   ⇒ 与 v3 块内核（`v3/run/executor.cpp` 的 tail/ntiles/units，实测 memcmp==0）同口径。
struct ConvColBlockCtx {
    const float* in = nullptr;      ///< 输入 [N, C, H, W]（连续）
    float* out = nullptr;           ///< 输出 [N, M, out_spatial]
    float* col = nullptr;           ///< im2col 列缓冲 [N, K, out_spatial]
    const float* wmat = nullptr;    ///< 权重 [M, K]
    const float* bias = nullptr;    ///< 偏置 [M]
    int C = 0, H = 0, W = 0;        ///< 输入通道/高/宽
    int k = 0, s = 0, p = 0;        ///< 卷积核/步长/填充
    int Hout = 0, Wout = 0;         ///< 输出高/宽
    int out_spatial = 0;            ///< Hout * Wout
    int M = 0, K = 0;               ///< 输出通道数 / 每列元素数（Cin*k*k）
    size_t col_size = 0;            ///< 单样本列缓冲元素数（K * out_spatial）
    int units = 0;                  ///< 列单元总数（= N * units_per_sample，块体按它均分）
    int blocks = 1;                 ///< 本次切分的块数
    std::atomic<bool>* failed = nullptr;  ///< gemm 失败旗标（块内不抛异常）
    // ⚠ 不再有 ntiles / nvec / units_per_sample 字段：块体在 `conv_col_block` 开头用
    //   `conv_col_layout(out_spatial, …)` 现算（T4 修复轮收敛，行为逐位不变）。
};

// out_spatial → 列单元布局（tail 尾部单列数 / nvec 16 倍前缀 / ntiles 16 列 tile 数）。
// 与 v3 块内核 `v3/run/executor.cpp` 的 tail/nvec/ntiles 同式、同义（那边已实测 memcmp==0）。
inline void conv_col_layout(int out_spatial, int& tail, int& nvec, int& ntiles) {
    tail = out_spatial % 16;
    nvec = out_spatial - tail;
    ntiles = nvec / 16;
}

// 样本内单元号 u → 该单元的起始列（u == units_per_sample 是合法右端点 ⇒ out_spatial）
// 参数 ntiles/nvec 由调用方用 conv_col_layout 算出：块体**内部现算**、不从 ctx 透传。
inline int conv_col_unit_start(int u, int ntiles, int nvec) {
    return (u < ntiles) ? u * 16 : nvec + (u - ntiles);
}

// 单样本、列区间 [j0, j0+ncols) 的 im2col + GEMM + bias
// （块界由调用方保证落在 16 的倍数或尾部余数区内部；见 conv_col_unit_start/conv_col_block）
void conv_col_slice(const ConvColBlockCtx& c, int n, int j0, int ncols) {
    if (ncols <= 0) return;
    float* col = c.col + static_cast<size_t>(n) * c.col_size + static_cast<size_t>(j0);
    const float* sample_in = c.in + static_cast<size_t>(n) *
                                       static_cast<size_t>(c.C) *
                                       static_cast<size_t>(c.H) * static_cast<size_t>(c.W);

    // ── im2col（只写本块的列区间；行步长恒为 out_spatial）──
    // 按「行段」遍历列区间：段 = 同一 oh 内的一段连续 ow，除法只在段边界发生。
    // 每个 (ci,kh,kw) 行写入的**值**与整段 im2col 逐元素相同（同一 im_h/im_w 判据、
    // 同一 zero-fill 语义），只是跳过区间外的列 ⇒ 纯拷贝/置零，无浮点运算顺序问题。
    for (int ci = 0; ci < c.C; ++ci) {
        for (int kh = 0; kh < c.k; ++kh) {
            for (int kw = 0; kw < c.k; ++kw) {
                const int col_row = (ci * c.k + kh) * c.k + kw;
                float* dst = col + static_cast<size_t>(col_row) * static_cast<size_t>(c.out_spatial);
                const int ih_base = kh - c.p;
                const int iw_base = kw - c.p;
                int t = 0;
                while (t < ncols) {
                    const int j = j0 + t;
                    const int oh = j / c.Wout;
                    const int ow = j % c.Wout;
                    const int len = std::min(ncols - t, c.Wout - ow);
                    const int im_h = oh * c.s + ih_base;
                    if (im_h < 0 || im_h >= c.H) {
                        std::memset(dst + t, 0, sizeof(float) * static_cast<size_t>(len));
                    } else {
                        const float* src = sample_in +
                            (static_cast<size_t>(ci) * static_cast<size_t>(c.H) +
                             static_cast<size_t>(im_h)) * static_cast<size_t>(c.W);
                        const int iw0 = iw_base + ow * c.s;
                        for (int u = 0; u < len; ++u) {
                            const int im_w = iw0 + u * c.s;
                            dst[t + u] = (im_w >= 0 && im_w < c.W) ? src[im_w] : 0.0f;
                        }
                    }
                    t += len;
                }
            }
        }
    }

    // ── GEMM（块内单线程：block_hint=0 已把提示清零，不会二次切 M）──
    float* sample_out = c.out + static_cast<size_t>(n) * static_cast<size_t>(c.M) *
                                    static_cast<size_t>(c.out_spatial);
    float* out_slice = sample_out + static_cast<size_t>(j0);
    auto gr = core::gemm(c.M, ncols, c.K,
                         c.wmat, c.K,
                         col, c.out_spatial,
                         out_slice, c.out_spatial);
    if (!gr.success) {
        if (c.failed) c.failed->store(true, std::memory_order_relaxed);
        return;
    }

    // ── +bias（同一列区间；每行独立 ⇒ 无跨块归约）──
    for (int co = 0; co < c.M; ++co) {
        const float bval = c.bias[co];
        float* row = out_slice + static_cast<size_t>(co) * static_cast<size_t>(c.out_spatial);
        for (int t = 0; t < ncols; ++t) row[t] += bval;
    }
}

// 块体：块号区间 [begin, end) → 列单元区间（按块号均分 units，末块吃到余数）
//
// 单元 → (样本 n, 列区间) 映射（T4 新口径，N > 1 时按「样本内列单元」展开）：
//   units          = N * units_per_sample
//   n              = u / units_per_sample          （全局单元号 → 样本号）
//   us             = u % units_per_sample          （样本内单元号）
//   j0(us)         = (us <  ntiles) ? us * 16 : nvec + (us - ntiles)
//   其中 nvec = ntiles * 16 = out_spatial - tail。右端点 us == units_per_sample 也合法
//   （= out_spatial），故一个块即使跨样本，也能拿到每段的精确列区间。
// 块内一个样本的单元区间 [us0, us1) ⇒ 列区间 [j0(us0), j0(us1))：
//   · 全在 tile 区 ⇒ 起止都是 16 的倍数（整段向量路径）；
//   · 跨 tile 区与尾部 ⇒ 前 (ntiles-us0)*16 列向量 + 末 (us1-ntiles) 列标量；
//   · 全在尾部 ⇒ 长度 < 16 ⇒ 全标量，与整段 gemm 的尾部列逐列同序。
// ⇒ 块内每一列的「列分类」（向量/标量）与整段 gemm 完全一致 ⇒ 逐位相等。
// N == 1 时退化为单样本同一口径（units_per_sample == units）。
//
// 布局在**块体内部现算**（T4 修复轮收敛）：`ntiles / nvec / units_per_sample` 全部
// 可由 ctx 已持有的 `out_spatial` 推出（两次除法一次取模），故不再作为 ctx 字段透传
// ⇒ continuation 链路（Conv2dAsyncForward / Conv2dAsyncBlockCtx / make_block_ctx /
// async_block_entry）上的 3 字段 × 4 处改动点全部归零。纯函数、结果逐位不变。
void conv_col_block(void* raw, int begin, int end) {
    auto& c = *static_cast<ConvColBlockCtx*>(raw);
    int tail = 0, nvec = 0, ntiles = 0;
    conv_col_layout(c.out_spatial, tail, nvec, ntiles);
    const int ups = ntiles + tail;
    if (ups <= 0) return;
    for (int b = begin; b < end; ++b) {
        const int u0 = static_cast<int>(static_cast<long long>(c.units) * b / c.blocks);
        const int u1 = static_cast<int>(static_cast<long long>(c.units) * (b + 1) / c.blocks);
        int u = u0;
        while (u < u1) {
            const int n = u / ups;
            const int us0 = u - n * ups;
            int us1 = u1 - n * ups;            // 本样本内的结束单元（不含）
            if (us1 > ups) us1 = ups;
            if (us1 <= us0) break;
            const int j0 = conv_col_unit_start(us0, ntiles, nvec);
            const int j1 = conv_col_unit_start(us1, ntiles, nvec);
            conv_col_slice(c, n, j0, j1 - j0);
            u = n * ups + us1;
        }
    }
}

} // namespace

Conv2dOperator::Conv2dOperator() = default;

Conv2dOperator::Conv2dOperator(size_t in_channels, size_t out_channels,
                               size_t kernel_size, size_t stride, size_t padding) {
    allocate_params(in_channels, out_channels, kernel_size, stride, padding);
}

void Conv2dOperator::allocate_params(size_t in_channels, size_t out_channels,
                                     size_t kernel_size, size_t stride, size_t padding) {
    in_channels_ = in_channels;
    out_channels_ = out_channels;
    kernel_size_ = kernel_size;
    stride_ = stride;
    padding_ = padding;
    // 权重 [out, in*k*k]，偏置 [out]
    weight_ = Parameter(Tensor({out_channels, in_channels * kernel_size * kernel_size}));
    bias_ = Parameter(Tensor({out_channels}));
    // 组装参数指针列表
    parameters_.clear();
    parameters_.push_back(&weight_);
    parameters_.push_back(&bias_);
}

mylib::result<void> Conv2dOperator::setup(const OperatorConfig& config) {
    size_t in = get_uint_param(config, "in_channels", 0);
    size_t out = get_uint_param(config, "out_channels", 0);
    size_t kernel = get_uint_param(config, "kernel_size", 0);
    size_t stride = get_uint_param(config, "stride", 1);
    size_t padding = get_uint_param(config, "padding", 0);
    if (in == 0 || out == 0 || kernel == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::setup: 缺少有效的 in_channels/out_channels/kernel_size");
    }
    if (stride == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::setup: stride 不能为 0");
    }
    allocate_params(in, out, kernel, stride, padding);

    // 可选 bias 初始化值（如 YOLOv8 分类头 bias_init = -4.595）
    if (config.has_bias_init) {
        has_bias_init_ = true;
        bias_init_value_ = config.bias_init_value;
    }

    return mylib::result<void>::success();
}

mylib::result<Tensor> Conv2dOperator::forward(const Tensor& input) {
    // 结构未配置时直接失败
    if (in_channels_ == 0 || out_channels_ == 0 || kernel_size_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 算子未配置结构参数");
    }

    // P1-3：运行期布局断言
    auto layout_check = check_layout(input);
    if (!layout_check.ok()) {
        return mylib::result<Tensor>::failure(layout_check.error(), layout_check.message());
    }

    // 输入须为 4D [N,C,H,W]（兼容 3D [C,H,W] 视作 N=1）
    if (input.ndim() != 3 && input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 输入须为 4D [N,C,H,W] 或 3D [C,H,W]");
    }
    const bool is3d = (input.ndim() == 3);
    const size_t N = is3d ? 1 : input.dim(0);
    const size_t C = is3d ? input.dim(0) : input.dim(1);
    const int H = static_cast<int>(is3d ? input.dim(1) : input.dim(2));
    const int W = static_cast<int>(is3d ? input.dim(2) : input.dim(3));
    if (C != in_channels_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 输入通道数不匹配");
    }

    int k = static_cast<int>(kernel_size_);
    int s = static_cast<int>(stride_);
    int p = static_cast<int>(padding_);
    int Hout = (H + 2 * p - k) / s + 1;
    int Wout = (W + 2 * p - k) / s + 1;

    if (Hout <= 0 || Wout <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 输出尺寸非法");
    }

    // 缓存输入与 im2col 列缓冲
    cached_input_ = input;
    cached_batch_n_ = N;
    out_h_ = Hout;
    out_w_ = Wout;
    // P2-D：本缓存的存储精度由填充时的精度状态决定（ON 轨 col 半存；OFF 恒 fp32）。
    // cache_half_ 只在**填充点**统一重置，backward 读取点按标记走（scope 可能已析构）。
    cache_half_ = p2d_half_storage();
    if (!cache_half_) cached_col_words_.clear();
    // ON 轨内存收益落在 cached_col_（最大缓冲，下方 col 打包为 half 字后**释放 fp32**）。
    // cached_input_ 的 fp32 因需作 im2col 重建源（build_cached_col_）与 GPU 重传源
    // 保留，本刀不 half 化其数据（Tensor 无「保形状释数据」机制，words 会是纯开销）。
    size_t cnk = in_channels_ * kernel_size_ * kernel_size_;
    size_t col_size = cnk * static_cast<size_t>(Hout) * static_cast<size_t>(Wout);

    int M = static_cast<int>(out_channels_);
    int out_spatial = Hout * Wout;
    int K = static_cast<int>(cnk);

    // 输出缓冲 [N, Cout, Hout*Wout]
    core::aligned_vector<float> out_buf(N * out_channels_ * static_cast<size_t>(out_spatial), 0.0f);

    // 缓存每个样本的 im2col 数据 [N * Cin*k*k * Hout*Wout]
    cached_col_.resize(N * col_size);

    const float* Wmat = weight_.value().data();
    const float* bias = bias_.value().data();

    // ── T4c：算子内并行宽度由「负载/规模感知决策器」给出（按输出空间列切分；论证见
    //    本文件「conv2d 算子内多线程内核」段）──
    // 判据：只有提示 > 1 才询问决策器（hint <= 1 = V1 / 训练链 / num_subtasks 缺省 0
    // ⇒ 零开销、零行为变化，C1）；决策器给出 blocks（1 = 不值得并行）后：
    //   · blocks >= 2：按输出空间列切块跑并行内核（块内 block_hint = 0，不与 gemm_mt
    //     叠加）；
    //   · blocks == 1：整段走下面的拒绝分支，intraop_subtask_scope(0) 关掉线程局部提示 ⇒ 连 gemm_mt 一并关（二选一：T4c 后 gemm_mt 无入口）。
    // 旧的静态阈值（每块 ≥256 空间列）已删除，阈值语义内化为决策器的
    // 「每块最少工作量 + 实测派发/收割开销」判据（见 core/intraop_scheduler.h）。
    const int intraop_hint = static_cast<int>(core::intraop_subtasks());
    // T4：切分单元从「行单元 N*Hout」改为「列单元 N*(ntiles+tail)」（1 个单元 = 1 个
    // 16 列 tile，或尾部 1 列）。决策器的 total_units 必须同步成新的单元语义，否则
    // `blocks = min(grain_blocks, width_budget, hint, total_units)` 会用错的单元数封顶
    // （例如 out_spatial=1600 时尾列数 0、旧口径 40 个行单元 vs 新口径 100 个列单元）。
    int tail = 0, nvec = 0, ntiles = 0;
    conv_col_layout(out_spatial, tail, nvec, ntiles);
    const int units_per_sample = ntiles + tail;
    const long long units = static_cast<long long>(N) *
                            static_cast<long long>(units_per_sample);
    core::intraop_decision sched;
    if (intraop_hint > 1) {
        core::intraop_work_desc wd;
        wd.kind = core::intraop_op_kind::conv2d;
        // 归一化工作量 = MAC 数：N * M * Hout * Wout * K（K = Cin*k*k）——**与单元口径无关**，
        // 单元切法变了它也逐字不变（决策器的成本归一化必须跨版本可比）。
        wd.work_units = static_cast<long long>(N) * static_cast<long long>(M) *
                        static_cast<long long>(Hout) * static_cast<long long>(Wout) *
                        static_cast<long long>(K);
        wd.total_units = units;
        wd.hint = intraop_hint;
        sched = core::decide_intraop(wd);
    }

    if (sched.blocks >= 2) {
        ConvColBlockCtx ctx;
        ctx.in = input.data();
        ctx.out = out_buf.data();
        ctx.col = cached_col_.data();
        ctx.wmat = Wmat;
        ctx.bias = bias;
        ctx.C = static_cast<int>(C);
        ctx.H = H;
        ctx.W = W;
        ctx.k = k;
        ctx.s = s;
        ctx.p = p;
        ctx.Hout = Hout;
        ctx.Wout = Wout;
        ctx.out_spatial = out_spatial;
        ctx.M = M;
        ctx.K = K;
        ctx.col_size = col_size;
        ctx.units = static_cast<int>(units);
        ctx.blocks = sched.blocks;
        std::atomic<bool> gemm_failed{false};
        ctx.failed = &gemm_failed;

        core::run_intraop_decided(sched, /*block_hint=*/0, &conv_col_block, &ctx);
        if (gemm_failed.load(std::memory_order_relaxed)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "Conv2dOperator::forward: gemm 失败（算子内多线程内核）");
        }
    } else {
        core::note_intraop_decision(sched);   // 拒绝路径记账（hint <= 1 时 sched 保持缺省、不计）
        // ── T4c 两条拒绝分支语义（hint <= 1 时两者都是空操作 / 无副作用，C1 不变）──
        // ① 单线程成本采样：这是决策器**唯一**的真实单线程成本来源（并行路径测出的
        //    单位成本被并发争用污染，不能用来估单线程），用于算实测加速比；
        // ② 决策判「不值得并行」⇒ 本节点整段真单线程，连 gemm_mt 也一并关掉——
        //    实测 hint>1 时 gemm_mt 在小图上净亏 ~7%（@160 全拒绝档 1.070），见手册。
        core::intraop_serial_timer serial_time(sched);
        core::intraop_subtask_scope no_inner(0);
        // ── 原单线程路径（V1 / 训练链 / 决策器判定不值得并行；逐位不变）──
        // T8-4：im2col 直接写入 cached_col_ 的本样本槽位，省去 col_buf 分配与逐样本
        // 整块 memcpy（im2col 覆盖全部元素，值不变 ⇒ 与改前位级一致）。
        for (size_t n = 0; n < N; ++n) {
            // 定位当前样本输入 [C, H, W]
            const float* sample_in = input.data() + n * C * H * W;
            float* col_dst = cached_col_.data() + n * col_size;

            // im2col（直接落缓存）
            im2col(sample_in, static_cast<int>(C), H, W,
                   k, k, p, p, s, s,
                   col_dst, Hout, Wout);

            // GEMM: out = W * col + bias
            float* sample_out = out_buf.data() + n * out_channels_ * out_spatial;
            auto gr = core::gemm(M, out_spatial, K,
                                 Wmat, K,
                                 col_dst, out_spatial,
                                 sample_out, out_spatial);
            if (!gr.success) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "Conv2dOperator::forward: gemm 失败: " + gr.error_msg);
            }

            // 加偏置
            for (int co = 0; co < M; ++co) {
                float bval = bias[co];
                for (int j = 0; j < out_spatial; ++j) {
                    sample_out[co * out_spatial + j] += bval;
                }
            }
        }
    }

    // 输出 [N, Cout, Hout, Wout]
    Tensor out({N, out_channels_, static_cast<size_t>(Hout), static_cast<size_t>(Wout)});
    std::copy(out_buf.begin(), out_buf.end(), out.data());

    // ── P2-D：ON 轨把 col 缓存转 half 存并释放 fp32（OFF 轨 cache_half_=false 零触达）──
    // im2col 逐样本算完后统一打包；ON 轨打包完即**真释放** cached_col_ 的 fp32
    //（置空赋值释放容量——clear() 只置 size=0 不还容量，驻留不会下降）。
    // 收益窗口 =「前向完成 → backward 开始」：驻留省 col 一半（4E_col→2E_col）；
    // 但 backward 期间仍会 unpack 出瞬态 fp32 col 缓冲（4E_col），backward 窗口
    // 峰值可能高于 OFF 轨（详见开发手册 conv2d_operator.md §5.4/§5.5，如实声明）。
    // backward 入口从 words unpack 回 fp32 计算（C4）。
    // OFF 轨不进此分支，cached_col_ 保留原 fp32，backward 直读，位级保旧（C1）。
    if (cache_half_) {
        p2d_pack(cached_col_.data(), N * col_size, cached_col_words_);
        cached_col_ = {};   // ON 轨：真释放 fp32（归还容量，驻留 4E_col→0）；guard 改认 words
    }

    // 如果输入是 3D [C,H,W]，输出也 squeeze 回 3D [Cout,Hout,Wout]
    if (is3d) {
        return mylib::result<Tensor>::success(out.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> Conv2dOperator::backward(const Tensor& grad_output) {
    // 越界防护（W2）：CPU backward 依赖 cached_input_/cached_col_，任一无则无法反向。
    // P2-D：ON 轨 cached_col_ 的 fp32 已释放（只存 half 字），故 col 的“有缓存”
    // 判据放宽为「fp32 非空 或 half 字非空」；OFF 轨 half 字恒空，判据等价改前。
    if (cached_input_.size() == 0 ||
        (cached_col_.size() == 0 && cached_col_words_.empty())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable,
            "Conv2dOperator::backward: 缺少前向缓存（cached_input_/cached_col_），无法反向");
    }
    // 接受 4D [N,Cout,Hout,Wout] 或 3D [Cout,Hout,Wout]（向后兼容）
    const bool is3d = (grad_output.ndim() == 3);
    const size_t batch_n = is3d ? 1 : grad_output.dim(0);

    // 校验梯度形状
    if (is3d) {
        if (grad_output.dim(0) != out_channels_ ||
            grad_output.dim(1) != static_cast<size_t>(out_h_) ||
            grad_output.dim(2) != static_cast<size_t>(out_w_)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "Conv2dOperator::backward: 3D 梯度形状不匹配");
        }
    } else {
        if (grad_output.ndim() != 4 ||
            grad_output.dim(0) != batch_n ||
            grad_output.dim(1) != out_channels_ ||
            grad_output.dim(2) != static_cast<size_t>(out_h_) ||
            grad_output.dim(3) != static_cast<size_t>(out_w_)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "Conv2dOperator::backward: 4D 梯度形状不匹配");
        }
    }

    // 从 cached_input_ 提取空间尺寸
    int H, W;
    if (is3d || cached_input_.ndim() == 3) {
        H = static_cast<int>(cached_input_.dim(cached_input_.ndim() == 3 ? 1 : 2));
        W = static_cast<int>(cached_input_.dim(cached_input_.ndim() == 3 ? 2 : 3));
    } else {
        H = static_cast<int>(cached_input_.dim(2));
        W = static_cast<int>(cached_input_.dim(3));
    }

    int M = static_cast<int>(out_channels_);
    int col_spatial = out_h_ * out_w_;
    int K = static_cast<int>(in_channels_ * kernel_size_ * kernel_size_);
    size_t col_size = static_cast<size_t>(K) * static_cast<size_t>(col_spatial);

    const float* Wmat = weight_.value().data();

    // 预计算 W^T [K, M]
    core::aligned_vector<float> Wt(static_cast<size_t>(K) * static_cast<size_t>(M));
    for (int co = 0; co < M; ++co) {
        for (int r = 0; r < K; ++r) {
            Wt[static_cast<size_t>(r) * M + co] = Wmat[static_cast<size_t>(co) * K + r];
        }
    }

    // 累积 dw 和 db（跨 batch）
    core::aligned_vector<float> total_dw(static_cast<size_t>(M) * static_cast<size_t>(K), 0.0f);
    core::aligned_vector<float> total_db(out_channels_, 0.0f);

    // 输出梯度缓冲
    Tensor dx;
    if (is3d) {
        dx = Tensor({in_channels_, static_cast<size_t>(H), static_cast<size_t>(W)});
    } else {
        dx = Tensor({batch_n, in_channels_, static_cast<size_t>(H), static_cast<size_t>(W)});
    }

    int k = static_cast<int>(kernel_size_);
    int s = static_cast<int>(stride_);
    int p = static_cast<int>(padding_);

    // 预分配临时缓冲，跨 batch 循环复用（H5：避免逐样本 alloc/dealloc）
    core::aligned_vector<float> colT(static_cast<size_t>(col_spatial) * static_cast<size_t>(K));
    core::aligned_vector<float> dw(static_cast<size_t>(M) * static_cast<size_t>(K));
    core::aligned_vector<float> grad_col(static_cast<size_t>(K) * static_cast<size_t>(col_spatial));

    // ── P2-D（2026-10-21）：half 存储 unpack → fp32 计算（路线 A 同构，C4）──
    // cache_half_==true 仅当本缓存在 ON 轨（autocast=1 → precision_scope →
    // fp16_storage）填充；此后即使 scope 已析构仍须按标记 unpack（缓存是 half
    // 就按 half 读）。OFF 轨恒 false ⇒ 下方整段不进，指针仍直取原 fp32 缓冲
    //（cached_col_ 此时非空），与改前逐位一致（C1）。
    // dy 不进 half：grad_output 是 backward 瞬态入参、非算子自有缓存，无持久
    // 缓冲可 half 化；round-trip 仿真既不省内存又注入舍入误差 ⇒ 恒 fp32 参与。
    // ── P2-E（2026-10-21）：half 操作数 GEMM 原生路线（设计裁决③）──
    // ON 轨且 gemm_f16 native 档位可用时，dW 的 GEMM 直接消费 col half 字：
    //   · 省去 col_fp32 全量 unpack 瞬态（P2-D 遗留风险「4E_col 瞬态」）；
    //   · colT 在 half 域转置（2E_col，替代 fp32 colT 的 4E_col）；
    //   · dY（grad_n）保持 fp32 零量化——native 内核 A 侧本就 fp32（B 侧才 half），
    //     C2 与 P2-D「dy 不进 half」裁决均不破；dW 与 P2-D unpack+fp32 路径
    //     **位级一致**（内核镜像累加序 + half→fp32 转换精确，test_gemm_f16 对拍）。
    // 回退（无 AVX-512 / env MYLIB_GEMM_F16=0）与 OFF 轨：f16_route 恒 false，
    // 整段不进，走 P2-D unpack+fp32 / 原 fp32 路径（C1）。
    const bool unpack_cache = cache_half_;
    const bool f16_route = unpack_cache && core::gemm_f16_native_available();
    core::aligned_vector<float> col_fp32;      // cached_col_ 的 unpack 结果（仅 P2-D 回退路径）
    if (unpack_cache && !f16_route) {
        // col：packed words → fp32（元素数 = batch_n * col_size）
        const size_t col_elems = batch_n * col_size;
        col_fp32.resize(col_elems);
        p2d_unpack(cached_col_words_, col_elems, col_fp32.data());
    }
    // f16_route：colT 的 half 域转置缓冲 [col_spatial, K]（跨样本复用）
    core::aligned_vector<uint16_t> colT_words;
    if (f16_route) {
        colT_words.resize(static_cast<size_t>(col_spatial) * static_cast<size_t>(K));
    }
    const float* grad_base = grad_output.data();  // dy 恒读 fp32 原值（见上）

    // 逐样本计算
    for (size_t n = 0; n < batch_n; ++n) {
        // 定位当前样本的梯度（col 定位下沉到 dW 分支：f16_route 直读 half 字、
        // 回退路径读 unpack 后的 fp32 缓冲）
        const float* grad_n = is3d
            ? grad_base
            : grad_base + n * out_channels_ * static_cast<size_t>(col_spatial);

        // ---- 计算 db：沿空间求和 ----
        for (int co = 0; co < M; ++co) {
            float sum = 0.0f;
            for (int sp = 0; sp < col_spatial; ++sp) {
                sum += grad_n[static_cast<size_t>(co) * col_spatial + sp];
            }
            total_db[co] += sum;
        }

        // ---- 计算 dw = grad * col^T，形状 [M, K] ----
        // col^T：[col_spatial, K]
        std::fill(dw.begin(), dw.end(), 0.0f);
        core::gemm_result gr_dw;
        if (f16_route) {
            // P2-E：colT 在 half 域转置——packed 字按元素索引读（偶→低半字、
            // 奇→高半字，样本基址 n*col_size 可奇），值与 p2d_unpack 后位级同源
            const size_t base = n * col_size;
            for (int r = 0; r < K; ++r) {
                for (int sp = 0; sp < col_spatial; ++sp) {
                    const size_t idx = base + static_cast<size_t>(r) * col_spatial + sp;
                    const uint32_t word = cached_col_words_[idx / 2];
                    colT_words[static_cast<size_t>(sp) * K + r] =
                        static_cast<uint16_t>((word >> ((idx % 2) * 16u)) & 0xFFFFu);
                }
            }
            // gemm: dw[M,K] = grad[M,col_spatial] * colT_h[col_spatial,K]
            // 行块并行（P2-E）：gemm_mt_f16 块体与单线程位级同源；池任务内经
            // in_pool_task 守卫自动回退单线程（detect_head 链体内即此路径）
            gr_dw = core::gemm_mt_f16(M, K, col_spatial,
                                      grad_n, col_spatial,
                                      colT_words.data(), K,
                                      dw.data(), K);
        } else {
            // P2-D 既有路径：colT fp32 转置 + gemm_mt（位级不变，C1）
            const float* col_n = unpack_cache
                ? col_fp32.data() + n * col_size
                : cached_col_.data() + n * col_size;
            for (int r = 0; r < K; ++r) {
                for (int sp = 0; sp < col_spatial; ++sp) {
                    colT[static_cast<size_t>(sp) * K + r] =
                        col_n[static_cast<size_t>(r) * col_spatial + sp];
                }
            }
            // 行块并行（P2-A）：M 行按块切池，位级等价单线程；池任务内经
            // in_pool_task 守卫自动回退单线程（detect_head 链体内即此路径）
            gr_dw = core::gemm_mt(M, K, col_spatial,
                                  grad_n, col_spatial,
                                  colT.data(), K,
                                  dw.data(), K);
        }
        if (!gr_dw.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "Conv2dOperator::backward: gemm(dw) 失败: " + gr_dw.error_msg);
        }

        // 累加 dw
        for (size_t i = 0; i < total_dw.size(); ++i) {
            total_dw[i] += dw[i];
        }

        // ---- 计算 grad_col = W^T * grad，形状 [K, col_spatial] ----
        // 行块并行（P2-A）：同 dW，位级等价单线程
        std::fill(grad_col.begin(), grad_col.end(), 0.0f);
        auto gr_dx = core::gemm_mt(K, col_spatial, M,
                                   Wt.data(), M,
                                   grad_n, col_spatial,
                                   grad_col.data(), col_spatial);
        if (!gr_dx.success) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "Conv2dOperator::backward: gemm(dx) 失败: " + gr_dx.error_msg);
        }

        // ---- col2im 还原 dx ----
        float* dx_n = is3d
            ? dx.data()
            : dx.data() + n * in_channels_ * static_cast<size_t>(H) * static_cast<size_t>(W);
        col2im(grad_col.data(), static_cast<int>(in_channels_), H, W,
               k, k, p, p, s, s,
               dx_n);
    }

    // 累积到参数梯度（纯累积，不除 batch）
    weight_.add_grad_inplace(total_dw);
    bias_.add_grad_inplace(total_db);

    return mylib::result<Tensor>::success(std::move(dx));
}

const std::vector<Parameter*>& Conv2dOperator::parameters() {
    return parameters_;
}

std::string Conv2dOperator::type() const { return "conv2d"; }

mylib::result<void> Conv2dOperator::init_params(std::mt19937& rng) {
    if (in_channels_ == 0 || kernel_size_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::init_params: 算子未配置");
    }
    // He 初始化（对 ReLU）：std = sqrt(2 / fan_in)，fan_in = in*k*k
    float fan_in = static_cast<float>(in_channels_ * kernel_size_ * kernel_size_);
    float std_val = std::sqrt(2.0f / fan_in);
    std::normal_distribution<float> dist(0.0f, std_val);
    auto& wval = weight_.value().values();
    for (auto& v : wval) {
        v = dist(rng);
    }
    // bias 初始化：优先使用配置值（如 YOLOv8 分类头的 -4.595），否则归零
    auto& bval = bias_.value().values();
    const float bias_val = has_bias_init_ ? bias_init_value_ : 0.0f;
    std::fill(bval.begin(), bval.end(), bias_val);
    return mylib::result<void>::success();
}

mylib::result<std::string> Conv2dOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> Conv2dOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ==============================================================================
// im2col 变换：将输入特征图 (C,H,W) 展开为列矩阵 (C*kH*kW, outH*outW)
// ==============================================================================
void Conv2dOperator::im2col(
    const float* data_im, int channels, int height, int width,
    int ksize_h, int ksize_w, int pad_h, int pad_w,
    int stride_h, int stride_w,
    float* data_col, int col_h, int col_w)
{
    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < ksize_h; ++kh) {
            for (int kw = 0; kw < ksize_w; ++kw) {
                int col_row = (c * ksize_h + kh) * ksize_w + kw;
                // 列缓冲行步长为 col_h*col_w（而非 col_w），缓冲区为 [K, col_h*col_w]
                int row_stride = col_h * col_w;
                for (int oh = 0; oh < col_h; ++oh) {
                    for (int ow = 0; ow < col_w; ++ow) {
                        int im_h = oh * stride_h + kh - pad_h;
                        int im_w = ow * stride_w + kw - pad_w;
                        float val = 0.0f;
                        if (im_h >= 0 && im_h < height && im_w >= 0 && im_w < width) {
                            val = data_im[(c * height + im_h) * width + im_w];
                        }
                        data_col[col_row * row_stride + oh * col_w + ow] = val;
                    }
                }
            }
        }
    }
}

// ==============================================================================
// col2im 逆变换：将梯度列矩阵还原为特征图梯度
// ==============================================================================
void Conv2dOperator::col2im(
    const float* data_col, int channels, int height, int width,
    int ksize_h, int ksize_w, int pad_h, int pad_w,
    int stride_h, int stride_w,
    float* data_im)
{
    // 先清零
    int im_size = channels * height * width;
    for (int i = 0; i < im_size; ++i) {
        data_im[i] = 0.0f;
    }

    int col_h = (height + 2 * pad_h - ksize_h) / stride_h + 1;
    int col_w = (width + 2 * pad_w - ksize_w) / stride_w + 1;

    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < ksize_h; ++kh) {
            for (int kw = 0; kw < ksize_w; ++kw) {
                int col_row = (c * ksize_h + kh) * ksize_w + kw;
                int row_stride = col_h * col_w;
                for (int oh = 0; oh < col_h; ++oh) {
                    for (int ow = 0; ow < col_w; ++ow) {
                        int im_h = oh * stride_h + kh - pad_h;
                        int im_w = ow * stride_w + kw - pad_w;
                        if (im_h >= 0 && im_h < height && im_w >= 0 && im_w < width) {
                            data_im[(c * height + im_h) * width + im_w] +=
                                data_col[col_row * row_stride + oh * col_w + ow];
                        }
                    }
                }
            }
        }
    }
}

// ── GPU 快路径 ──

bool Conv2dOperator::gpu_kernel_supported() const {
    return true;
}

// GPU 权重驻留：权重/偏置常驻 GPU，仅当版本号（优化器更新置脏）、尺寸、布局或
// 存储精度（P2 dtype）变化时重传。首次使用或缓存失效时分配并上传一次；后续前向
// 零传输复用。
// P2：dtype=fp16 时 GPU 缓存为 packed half（上传边界转换），主权重仍 fp32、
// Parameter::version 机制不动 —— optimizer.step → version++ → 下一前向 Prologue
// 按 version 失效重传（禁多步复用旧缓存，方案 §3.3 #10）。
mylib::result<void> Conv2dOperator::ensure_params_on_gpu(
    LayoutKind layout, gpu::GpuDType dtype) {
    auto& ctx = compute::compute_context::instance();
    const uint64_t cur_version = weight_.version() ^ (bias_.version() * 0x9E3779B97F4A7C15ULL);

    // 缓存有效：版本号、尺寸、布局、存储精度均未变 → 零重传
    // （dtype 进有效性：OFF/ON 两轨切换后旧缓存不可复用，否则 fp32/fp16 错读）
    if (gpu_params_valid_ && gpu_params_version_ == cur_version &&
        gpu_weight_cache_.element_count() == weight_.value().size() &&
        gpu_bias_cache_.element_count() == bias_.value().size() &&
        gpu_weight_cache_.layout() == layout &&
        gpu_weight_cache_.dtype() == dtype &&
        gpu_weight_cache_.has_gpu_buffer() && gpu_bias_cache_.has_gpu_buffer()) {
        return mylib::result<void>::success();
    }

    // 权重上传（fp16 时 allocate 带 dtype，upload 内部 host fp32 → packed 转换）
    if (!ctx.allocate_gpu_tensor(gpu_weight_cache_, weight_.value().size(), layout, dtype)) {
        gpu_params_valid_ = false;
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_weight_cache_.set_host(weight_.value().values(), layout);
    {
        diagnostics::upload_site_scope site("conv_params");
        if (!ctx.upload_to_gpu(gpu_weight_cache_)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    // 偏置上传
    if (!ctx.allocate_gpu_tensor(gpu_bias_cache_, bias_.value().size(), layout, dtype)) {
        gpu_params_valid_ = false;
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }
    gpu_bias_cache_.set_host(bias_.value().values(), layout);
    {
        diagnostics::upload_site_scope site("conv_params");
        if (!ctx.upload_to_gpu(gpu_bias_cache_)) {
            gpu_params_valid_ = false;
            return mylib::result<void>::failure(
                mylib::error_code::internal_error, ctx.last_error());
        }
    }

    // T-P0 观测：本次真正重传（version/尺寸失效分支走到这里才算）；
    // 字节 = weight+bias 之和（已含在 compute_context 的 bytes_up 内）
    {
        const uint64_t reup_bytes =
            gpu_weight_cache_.size_bytes() + gpu_bias_cache_.size_bytes();
        diagnostics::note_weight_reupload(reup_bytes);
        // 批内权重上传 = Compute 段违规 IO（仅计数，不改控制流）。
        // T-P1A 后 ensure 应主要在 Prologue（批外）被 warm_prologue_params 调用 ⇒ 此处不再命中。
        auto* disp = ctx.dispatcher();
        if (disp && disp->is_batching()) {
            diagnostics::note_batch_io("weight_upload", reup_bytes);
        }
    }

    gpu_params_version_ = cur_version;
    gpu_params_valid_ = true;
    return mylib::result<void>::success();
}

// T-P1A Prologue：批前预热（begin_batch 之前由 DAGTrainer 调用）
// 委托 ensure_params_on_gpu：version/尺寸/布局/dtype 未变时 0 字节；optimizer.step
// 后 version++ 才真传。失败不改控制流——Compute 段 forward/backward 内的 ensure 仍会再试。
// P2：预热时点尚无输入张量 ⇒ dtype 取 active_dtype()（OFF 恒 fp32 与改前一致）；
// 若后续前向输入 dtype 与此不同（混合链），ensure 按 dtype 失效重传，自愈。
void Conv2dOperator::warm_prologue_params(LayoutKind layout) {
    (void)ensure_params_on_gpu(
        layout, compute::compute_context::instance().active_dtype());
}

// T-P1B Epilogue：批尾读回 GPU pending 的 dW/db 并累加到 Parameter。
// 必须在 end_batch_submit 之后调用（is_batching==false ⇒ 下载不记 batch_io/flush）。
void Conv2dOperator::flush_param_grads_to_parameters() {
    if (!has_pending_param_grads_) return;
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) return;
    // 先都下载成功再累加，避免「dw 成功 + db 失败」造成半套梯度
    if (!ctx.download_from_gpu(gpu_pending_dw_) || !ctx.download_from_gpu(gpu_pending_db_)) {
        print(MES::_war, "<Conv2d> flush_param_grads: 下载 dW/db 失败，本步该层 GPU 梯度丢弃");
        clear_pending_param_grads();
        return;
    }
    finish_pending_param_grads(true);
}

// N3：收集 pending 指针供全网一次 multi 下载（地址为成员，生命周期由本算子保证）
void Conv2dOperator::collect_pending_param_grads(std::vector<gpu::GpuTensor*>& out) {
    if (!has_pending_param_grads_) return;
    out.push_back(&gpu_pending_dw_);
    out.push_back(&gpu_pending_db_);
}

// N3：multi 下载完成后累加；ok=false 时丢弃（与 flush 失败路径一致）
void Conv2dOperator::finish_pending_param_grads(bool ok) {
    if (!has_pending_param_grads_) return;
    if (!ok ||
        gpu_pending_dw_.host_data().empty() ||
        gpu_pending_db_.host_data().empty()) {
        if (!ok) clear_pending_param_grads();
        return;
    }
    core::aligned_vector<float> dw_vec(gpu_pending_dw_.host_data().begin(),
                                       gpu_pending_dw_.host_data().end());
    core::aligned_vector<float> db_vec(gpu_pending_db_.host_data().begin(),
                                       gpu_pending_db_.host_data().end());
    weight_.add_grad_inplace(dw_vec);
    bias_.add_grad_inplace(db_vec);
    clear_pending_param_grads();
}

// T-P1B：丢弃未 readback 的 pending（GPU 失败回退 CPU 前 / flush 下载失败时）
void Conv2dOperator::clear_pending_param_grads() {
    has_pending_param_grads_ = false;
    gpu_pending_dw_ = gpu::GpuTensor();
    gpu_pending_db_ = gpu::GpuTensor();
}

// GPU 核：Conv2d forward direct（每线程一个输出像素）
mylib::result<gpu::GpuTensor> Conv2dOperator::forward_gpu_impl(
    const gpu::GpuTensor& input) {
    print(MES::_log, "<Conv2d> [DIAG] entering forward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    // 形状：优先取 input 携带的 shape（[B,C,H,W]，GPU→GPU 链经 share_buffer 传播）
    // 否则回退到 element_count + cached_batch_n_（无 shape 时退化假设 batch=1 / 方块）
    size_t C = in_channels_;
    size_t B = 0;
    int H = 0, W = 0;
    if (input.has_shape() && input.shape().size() == 4) {
        B = input.shape()[0];
        H = static_cast<int>(input.shape()[2]);
        W = static_cast<int>(input.shape()[3]);
    } else {
        size_t EC = input.element_count();
        B = cached_batch_n_ > 0 ? cached_batch_n_ : 1;
        size_t HW = EC / (B * C);
        // 从 HW 推算 H 和 W（假设 H=W 或用已缓存的值）
        H = static_cast<int>(std::sqrt(static_cast<double>(HW)));
        W = static_cast<int>(HW) / H;
    }
    if (B == 0 || H <= 0 || W <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "Conv2d GPU: 无法推算输入空间尺寸");
    }

    int k = static_cast<int>(kernel_size_);
    int s = static_cast<int>(stride_);
    int p = static_cast<int>(padding_);
    int OH = (H + 2 * p - k) / s + 1;
    int OW = (W + 2 * p - k) / s + 1;
    int OC = static_cast<int>(out_channels_);
    int IC = static_cast<int>(C);

    if (OH <= 0 || OW <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "Conv2d GPU: 输出尺寸非法");
    }

    // ── GEMM 路径选择：当 IC*K*K * OH*OW > 阈值时使用 im2col + tiled GEMM ──
    size_t compute_volume = static_cast<size_t>(IC) * k * k * OH * OW;
    static constexpr size_t k_gemm_threshold = 1024;
    if (compute_volume > k_gemm_threshold) {
        return forward_gpu_gemm_impl(input, IC, OC, k, s, p, H, W, OH, OW, B);
    }

    // 分配输出 GPU 缓冲 [B, OC, OH, OW]（P2：输出存储随输入 dtype，混合链自洽）
    gpu::GpuTensor out;
    size_t out_elements = B * OC * OH * OW;
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout(), input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    // 权重/偏置驻留 GPU：版本号未变则零重传（见 ensure_params_on_gpu）
    // P2：缓存 dtype 随输入（与着色器变体选择同轴，防 fp32/fp16 错读）
    auto params_r = ensure_params_on_gpu(input.layout(), input.dtype());
    if (!params_r.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            params_r.error(), params_r.message());
    }
    auto& gpu_weight = gpu_weight_cache_;
    auto& gpu_bias = gpu_bias_cache_;

    auto* disp = ctx.dispatcher();

    rhi::compute_shader_config cfg;
    {
        // 【P6-B R2】forward 直接核接 native 源（half 乘 + float 累加）；
        // pick 门控：native 源非空 ∧ 非 LEGACY ∧ 后端 native 可用，否则回路线 A
        const auto pick = gpu::shaders::pick_shader(
            gpu::shaders::k_conv2d_forward_glsl,
            gpu::shaders::k_conv2d_forward_fp16_glsl,
            gpu::shaders::k_conv2d_forward_hlsl,
            gpu::shaders::k_conv2d_forward_fp16_hlsl,
            "conv2d_forward",
            ctx.backend() == rhi::backend_type::directx12, input.dtype(),
            gpu::shaders::k_conv2d_forward_fp16_native_glsl,
            gpu::shaders::k_conv2d_forward_fp16_native_hlsl);
        cfg.shader_source = pick.source;
        cfg.name = pick.name;
    }
    cfg.entry_point = "main";
    cfg.local_size_x = 16;
    cfg.local_size_y = 16;
    cfg.push_constants = {
        static_cast<uint32_t>(OC),    // [0]
        static_cast<uint32_t>(IC),    // [1]
        static_cast<uint32_t>(k),     // [2]
        static_cast<uint32_t>(OH),    // [3]
        static_cast<uint32_t>(OW),    // [4]
        static_cast<uint32_t>(H),     // [5]
        static_cast<uint32_t>(W),     // [6]
        static_cast<uint32_t>(s),     // [7]
        static_cast<uint32_t>(p),     // [8]
        0, 0, 0,                      // [9],[10],[11] padding
        static_cast<uint32_t>(B)      // [12]
    };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    if (!disp->set_shader(cfg)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "设置 Conv2d 着色器失败");
    }
    if (!disp->create_and_bind_descriptor_set(bindings)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "创建 Conv2d 描述符集失败");
    }
    print(MES::_log, "<Conv2d> [DIAG] binding buffer 0: gpu_weight");
    disp->bind_buffer(0, &gpu_weight.buffer(), rhi::descriptor_type::storage_buffer);
    print(MES::_log, "<Conv2d> [DIAG] binding buffer 1: input");
    disp->bind_buffer(1, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                      rhi::descriptor_type::storage_buffer);
    print(MES::_log, "<Conv2d> [DIAG] binding buffer 2: gpu_bias");
    disp->bind_buffer(2, &gpu_bias.buffer(), rhi::descriptor_type::storage_buffer);
    print(MES::_log, "<Conv2d> [DIAG] binding buffer 3: out");
    disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);

    // dispatch: (OW, OH, B*OC) → 使用 dispatch_global
    print(MES::_log, "<Conv2d> [DIAG] about to dispatch conv2d: OW={}, OH={}, B*OC={}",
          OW, OH, B * OC);
    auto dr = disp->dispatch_global(
        static_cast<uint32_t>(OW),
        static_cast<uint32_t>(OH),
        static_cast<uint32_t>(B * OC));
    if (!dr.success) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "Conv2d GPU 调度失败: " + dr.error_message);
    }

    // 缓存形状供 backward 使用
    out_h_ = OH;
    out_w_ = OW;
    cached_batch_n_ = B;
    // 输出携带形状，供 GPU→GPU 链后算子（如 BN/后续 Conv/Pool）解析
    out.set_shape({B, static_cast<size_t>(OC), static_cast<size_t>(OH), static_cast<size_t>(OW)});

    // ── 最少传输：GPU forward 零下载 ──
    // T2：GPU forward 不再预填 CPU 反向缓存（cached_input_/cached_col_）。
    // 旧 from_cpu 路径会在入口卷积上传后立刻做一次 CPU im2col（cached_col_），
    // 实测 640x640 入口卷积这一步约 85 ms/epoch，而 GPU backward 成功时这份缓存
    // 完全不被使用。改为一律清空 CPU 反向缓存；只有真正回退 CPU backward 时才由
    // sync_cpu_backward_cache_from_gpu() 下载一次并重建 col（惰性路径）。
    cached_input_ = Tensor();
    cached_col_.clear();
    cached_col_words_.clear();
    cache_half_ = false;

    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// ── GPU GEMM 路径：im2col + tiled GEMM（大输入时使用） ──
mylib::result<gpu::GpuTensor> Conv2dOperator::forward_gpu_gemm_impl(
    const gpu::GpuTensor& input, int IC, int OC, int K, int S, int P,
    int H, int W, int OH, int OW, size_t B) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }

    const size_t R = static_cast<size_t>(IC) * K * K;      // col 矩阵行数
    const size_t S_total = B * OH * OW;                     // col 矩阵列数（所有 batch 展平）
    const int OH_OW = OH * OW;

    // 分配输出 GPU 缓冲 [B, OC, OH, OW]（P2：输出存储随输入 dtype）
    gpu::GpuTensor out;
    size_t out_elements = B * OC * OH * OW;
    if (!ctx.allocate_gpu_tensor(out, out_elements, input.layout(), input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    // 权重/偏置驻留 GPU：版本号未变则零重传（见 ensure_params_on_gpu）
    auto params_r = ensure_params_on_gpu(input.layout(), input.dtype());
    if (!params_r.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            params_r.error(), params_r.message());
    }
    auto& gpu_weight = gpu_weight_cache_;
    auto& gpu_bias = gpu_bias_cache_;

    // ── 大图保护：col 缓冲按 tile 分配 + 按设备限制切分空间维（batch 维保留整块） ──
    // 预算从设备限制推导（GL_MAX_SHADER_STORAGE_BLOCK_SIZE），未上报时兜底 16M
    static constexpr size_t k_fallback_tile_elements = 16 * 1024 * 1024;
    const size_t budget = std::min(k_fallback_tile_elements, ctx.max_tile_elements());
    // 单个 tile 的最大空间列数（col 块占用 = R × tile_max × 4B，不得超过 SSBO 上限）
    size_t tile_max = (R > 0) ? budget / R : S_total;
    if (tile_max == 0) tile_max = 1;   // R 过大时至少处理一列
    if (tile_max > S_total) tile_max = S_total;

    // dispatch 组数保护：组数不得超过设备 GL_MAX_COMPUTE_WORK_GROUP_COUNT（未知按 65535）
    const auto& limits = ctx.device_limits();
    const size_t max_groups_x = limits.max_compute_work_group_count[0]
        ? limits.max_compute_work_group_count[0] : 65535;
    const size_t max_groups_y = limits.max_compute_work_group_count[1]
        ? limits.max_compute_work_group_count[1] : 65535;
    if (R > 0 && (R + 7) / 8 > max_groups_y) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "im2col 展开行数 R 超出设备调度组上限，无法在 GPU 执行");
    }
    if (OC > 0 && (static_cast<size_t>(OC) + 7) / 8 > max_groups_x) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error,
            "输出通道数 OC 超出设备调度组上限，无法在 GPU 执行");
    }
    // tile_count 同时作为 im2col 的 x 组源 / GEMM 的 y 组源，同样夹紧
    const size_t max_tile_by_groups = std::min(max_groups_x, max_groups_y) * 8;
    if (tile_max > max_tile_by_groups) tile_max = max_tile_by_groups;

    // col 缓冲只分配单个 tile 大小（各 tile 循环复用），不再全量分配 R*S_total
    // P2：col 与输入同 dtype（收益之王——fp16 时 col 缓冲显存减半）；
    // im2col 写端与 GEMM 读端由同一 dtype 选择（两阶段必须同批切换，R3）
    gpu::GpuTensor gpu_col;
    if (!ctx.allocate_gpu_tensor(gpu_col, R * tile_max, input.layout(), input.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, ctx.last_error());
    }

    auto* disp = ctx.dispatcher();

    size_t remaining = S_total;
    size_t tile_offset = 0;

    while (remaining > 0) {
        size_t tile_count = std::min(remaining, tile_max);

        // ── Stage A: im2col（input → col 矩阵本块切片） ──
        {
            rhi::compute_shader_config cfg;
            {
                // 【P6-B R2】im2col 接 native 源（纯 half 搬运）；与 Stage B GEMM
                // 同批走同一 dtype 选择（col packed half 契约两阶段一致，R3）
                const auto pick = gpu::shaders::pick_shader(
                    gpu::shaders::k_conv2d_im2col_glsl,
                    gpu::shaders::k_conv2d_im2col_fp16_glsl,
                    gpu::shaders::k_conv2d_im2col_hlsl,
                    gpu::shaders::k_conv2d_im2col_fp16_hlsl,
                    "conv2d_im2col",
                    ctx.backend() == rhi::backend_type::directx12, input.dtype(),
                    gpu::shaders::k_conv2d_im2col_fp16_native_glsl,
                    gpu::shaders::k_conv2d_im2col_fp16_native_hlsl);
                cfg.shader_source = pick.source;
                cfg.name = pick.name;
            }
            cfg.entry_point = "main";
            cfg.local_size_x = 8;
            cfg.local_size_y = 8;
            cfg.push_constants = {
                static_cast<uint32_t>(IC),            // [0]  IC
                static_cast<uint32_t>(K),             // [1]  K (kernel size)
                static_cast<uint32_t>(H),             // [2]  IH
                static_cast<uint32_t>(W),             // [3]  IW
                static_cast<uint32_t>(OH),            // [4]  OH
                static_cast<uint32_t>(OW),            // [5]  OW
                static_cast<uint32_t>(S),             // [6]  stride
                static_cast<uint32_t>(P),             // [7]  padding
                static_cast<uint32_t>(OH_OW),         // [8]  OH*OW
                static_cast<uint32_t>(S_total),       // [9]  S_total = N*OH*OW
                static_cast<uint32_t>(tile_offset),   // [10] tile_offset
                static_cast<uint32_t>(tile_count),    // [11] tile_count
                static_cast<uint32_t>(R)              // [12] col_rows = IC*K*K
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, 0},
                {1, rhi::descriptor_type::storage_buffer, 1, 0}
            };
            if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "im2col 着色器设置失败");
            }
            disp->bind_buffer(0, &const_cast<std::shared_ptr<rhi::buffer>&>(input.buffer()),
                              rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(1, &gpu_col.buffer(), rhi::descriptor_type::storage_buffer);

            // dispatch_global(tile_count, R, 1) — 每个线程写一个 col 元素
            auto dr = disp->dispatch_global(
                static_cast<uint32_t>(tile_count),
                static_cast<uint32_t>(R), 1);
            if (!dr.success) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "im2col 调度失败: " + dr.error_message);
            }
        }

        // ── Stage B: 共享内存分块 GEMM — C[OC, S] = W[OC, R] × col[R, S] ──
        {
            rhi::compute_shader_config cfg;
            const bool gemm8 = (input.dtype() == gpu::GpuDType::fp32) && conv_gemm8_enabled();
            // T14：fp16 + DX12 + 路线 B（非 LEGACY 且 DXC native 可用）+ 开关开
            // ⇒ native half 32×32 分块 GEMM（每线程 4×4 输出、操作数 half、累加 float）。
            const bool f16_n32 = (input.dtype() == gpu::GpuDType::fp16) &&
                                 (ctx.backend() == rhi::backend_type::directx12) &&
                                 gpu::shaders::fp16_native_route(true) &&
                                 conv_fp16_gemm32_enabled();
            if (f16_n32) {
                cfg.shader_source = gpu::shaders::k_conv2d_gemm_tiled32_fp16_native_hlsl;
                cfg.name = "conv2d_gemm_tiled32_fp16_native";
            } else if (gemm8) {
                // T5 A/B 对照：改动前的 8×8 分块（每线程 1 输出）
                const auto pick = gpu::shaders::pick_shader(
                    gpu::shaders::k_conv2d_gemm_tiled8_glsl, nullptr,
                    gpu::shaders::k_conv2d_gemm_tiled8_hlsl, nullptr,
                    "conv2d_gemm_tiled8",
                    ctx.backend() == rhi::backend_type::directx12, false);
                cfg.shader_source = pick.source;
                cfg.name = pick.name;
            } else {
                // 【P6-B R2】GEMM 接 native 源（half 乘 + float 累加，C4）；与
                // Stage A im2col 同批同 dtype（两阶段 native/路线 A 联动切换）
                const auto pick = gpu::shaders::pick_shader(
                    gpu::shaders::k_conv2d_gemm_tiled_glsl,
                    gpu::shaders::k_conv2d_gemm_tiled_fp16_glsl,
                    gpu::shaders::k_conv2d_gemm_tiled_hlsl,
                    gpu::shaders::k_conv2d_gemm_tiled_fp16_hlsl,
                    "conv2d_gemm_tiled",
                    ctx.backend() == rhi::backend_type::directx12, input.dtype(),
                    gpu::shaders::k_conv2d_gemm_tiled_fp16_native_glsl,
                    gpu::shaders::k_conv2d_gemm_tiled_fp16_native_hlsl);
                cfg.shader_source = pick.source;
                cfg.name = pick.name;
            }
            cfg.entry_point = "main";
            cfg.local_size_x = 8;
            cfg.local_size_y = 8;
            cfg.push_constants = {
                static_cast<uint32_t>(OC),            // [0]  M = OC
                static_cast<uint32_t>(S_total),       // [1]  N = S_total
                static_cast<uint32_t>(R),             // [2]  Kdim = IC*K*K
                static_cast<uint32_t>(tile_offset),   // [3]  n_offset
                static_cast<uint32_t>(tile_count),    // [4]  n_count
                1,                                     // [5]  has_bias = 1
                static_cast<uint32_t>(OH_OW)          // [6]  OH*OW（NCHW 写回用）
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, 0},
                {1, rhi::descriptor_type::storage_buffer, 1, 0},
                {2, rhi::descriptor_type::storage_buffer, 1, 0},
                {3, rhi::descriptor_type::storage_buffer, 1, 0}
            };
            if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "GEMM 着色器设置失败");
            }
            disp->bind_buffer(0, &gpu_weight.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(1, &gpu_col.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(2, &gpu_bias.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(3, &out.buffer(), rhi::descriptor_type::storage_buffer);

            // T5：fp32 分块 GEMM 为 32×32 一组（每线程 4×4 输出，算术/同步比 16×）；
            // 组数按 ceil(M/32) / ceil(count/32) 取，再乘 local_size(8) 换算成 global 线程数。
            // fp16 变体与 GEMM8 A/B 对照仍是 8×8 一组（每线程 1 输出）。
            const bool tiled32 =
                ((input.dtype() == gpu::GpuDType::fp32) && !gemm8) || f16_n32;
            const uint32_t gemm_gx = tiled32
                ? static_cast<uint32_t>(((OC + 31) / 32) * 8)
                : static_cast<uint32_t>(OC);
            const uint32_t gemm_gy = tiled32
                ? static_cast<uint32_t>(((static_cast<int>(tile_count) + 31) / 32) * 8)
                : static_cast<uint32_t>(tile_count);
            auto dr = disp->dispatch_global(gemm_gx, gemm_gy, 1);
            if (!dr.success) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error, "GEMM 调度失败: " + dr.error_message);
            }
        }

        tile_offset += tile_count;
        remaining -= tile_count;
    }

    // 缓存形状供 backward 使用
    out_h_ = OH;
    out_w_ = OW;
    cached_batch_n_ = B;
    // 输出携带形状，供 GPU→GPU 链后算子解析
    out.set_shape({B, static_cast<size_t>(OC), static_cast<size_t>(OH), static_cast<size_t>(OW)});

    // ── 最少传输：GPU forward 零下载 ──
    // T2：与 direct 路径一致，GPU forward 不预填 CPU 反向缓存（懒加载到真回退点）。
    cached_input_ = Tensor();
    cached_col_.clear();
    cached_col_words_.clear();
    cache_half_ = false;

    return mylib::result<gpu::GpuTensor>::success(std::move(out));
}

// 基于 cached_input_（非空）重建 im2col 列缓存；空输入不填充，杜绝越界（W2）
void Conv2dOperator::build_cached_col_() {
    cached_col_.clear();
    if (cached_input_.size() == 0) return;   // 越界防护：无输入绝不填充

    // 从 cached_input_ 推算空间尺寸（兼容 4D [B,C,H,W] 与 3D [C,H,W]）
    int H = 0, W = 0;
    if (cached_input_.ndim() == 4) {
        H = static_cast<int>(cached_input_.dim(2));
        W = static_cast<int>(cached_input_.dim(3));
    } else if (cached_input_.ndim() == 3) {
        H = static_cast<int>(cached_input_.dim(1));
        W = static_cast<int>(cached_input_.dim(2));
    } else {
        return;
    }
    const size_t B = cached_batch_n_ > 0 ? cached_batch_n_
                    : (cached_input_.ndim() == 4 ? cached_input_.dim(0) : 1);
    const size_t C = in_channels_;
    const int k = static_cast<int>(kernel_size_);
    int OH = out_h_ > 0 ? out_h_ : 0;
    int OW = out_w_ > 0 ? out_w_ : 0;
    if (OH <= 0 || OW <= 0) return;

    const size_t col_size = C * static_cast<size_t>(k) * static_cast<size_t>(k)
                            * static_cast<size_t>(OH) * static_cast<size_t>(OW);
    const int p = static_cast<int>(padding_);
    const int s = static_cast<int>(stride_);
    cached_col_.resize(B * col_size);
    core::aligned_vector<float> col_buf(col_size, 0.0f);
    for (size_t n = 0; n < B; ++n) {
        const float* sample_in = cached_input_.data()
            + n * C * static_cast<size_t>(H) * static_cast<size_t>(W);
        im2col(sample_in, static_cast<int>(C), H, W,
               k, k, p, p, s, s, col_buf.data(), OH, OW);
        std::memcpy(cached_col_.data() + n * col_size,
                    col_buf.data(), col_size * sizeof(float));
    }
    // ── P2-D：ON 轨重建的 col 同样转 half 存并**真释放** fp32（OFF 轨零触达，C1）──
    // 置空赋值释放容量（clear() 不还容量）；收益窗口=前向到 backward 的驻留期
    //（省 2E_col），backward 内仍有瞬态 unpack fp32 缓冲（见 forward 处注释）。
    if (cache_half_) {
        p2d_pack(cached_col_.data(), B * col_size, cached_col_words_);
        cached_col_ = {};   // ON 轨：真释放 fp32（归还容量）；backward 从 words unpack
    }
}

// 回退 CPU backward 前按需取回 CPU 反向缓存（lazy，仅回退时这一次下载）
bool Conv2dOperator::sync_cpu_backward_cache_from_gpu() {
    // 已有 CPU 反向缓存（from_cpu 免费填充 / 本层 CPU 前向填充）→ 无需取回
    if (cached_input_.size() > 0) return true;
    // 无 GPU 输入源或形状信息 → 无法取回（CPU 回退不安全）
    if (!gpu_input_cache_.has_gpu_buffer() || !gpu_input_cache_.has_shape()
        || gpu_input_cache_.shape().size() != 4) return false;

    auto& ctx = compute::compute_context::instance();
    gpu::GpuTensor copy = gpu_input_cache_.share_buffer();  // 共享 GPU buffer，不拷贝 host
    // 从 GPU 输入缓存取回一次（仅在回退 CPU backward 路径执行）
    if (!ctx.download_from_gpu(copy)) return false;

    const auto& shp = gpu_input_cache_.shape();
    cached_batch_n_ = shp[0];
    // ── P2-D（sync 下载点）：ON 轨 col 由 build_cached_col_ 转 half 存（门控=fp16_storage，C1b）──
    // OFF 轨 cache_half_=false ⇒ build_cached_col_ 不转 half，cached_col_ 存原 fp32，
    // 与改前位级一致（C1）。cached_input_ 的 fp32 保留（im2col 重建源 + GPU 重传源），
    // 本刀不 half 化其数据（见头文件范围裁决）。
    cache_half_ = p2d_half_storage();
    if (!cache_half_) cached_col_words_.clear();
    cached_input_ = Tensor({shp[0], shp[1], shp[2], shp[3]});
    const size_t n_in = std::min(cached_input_.size(), copy.host_data().size());
    std::copy(copy.host_data().begin(),
              copy.host_data().begin() + static_cast<std::ptrdiff_t>(n_in),
              cached_input_.data());
    build_cached_col_();   // 重建 CPU 反向所需的 im2col 列缓存（ON 轨此内转 half 并释 fp32）
    return true;
}

// 设备感知入口
mylib::result<gpu::ComputeOutput> Conv2dOperator::forward_device(
    const gpu::ComputeInput& in) {
    auto gout = gpu::GpuOperator::run_gpu_forward(in);
    if (gout.ok()) {
        return mylib::result<gpu::ComputeOutput>::success(
            gpu::ComputeOutput::gpu_result(gout.value(), in.layout));
    }
    if (!in.has_cpu()) {
        return mylib::result<gpu::ComputeOutput>::failure(
            mylib::error_code::internal_error, "Conv2d GPU 回退缺少 CPU 输入");
    }
    // 静默回退可见化（spec S7，计划 Task 7 Step 1）：GPU 核不可用/失败 ⇒ 本层落到 CPU 前向。
    // 此前该分支零告警（`gout` 的失败消息被直接丢弃），是「GPU 覆盖率低却看不出原因」的盲区来源。
    // 去重策略：按 (算子, 类别) 仅首次以 `_war` 打印一条 + 累计计数（回退发生在每层每 batch，
    // 逐次打印会淹没日志）；详情带上**目标设备**，使「设备=CPU（本就该走 CPU）」与
    // 「设备=RHI 却失败」一眼可分。仅观测，不改控制流/返回语义。
    diagnostics::note_gpu_fallback(
        "conv2d", "forward_device 回退 → CPU 前向",
        std::string("目标设备=") +
            (compute_device() == compute::compute_device::RHI ? "RHI" : "CPU") +
            " GPU 失败原因=" + gout.message());
    auto r = forward(in.cpu);
    if (!r.ok()) {
        return mylib::result<gpu::ComputeOutput>::failure(r.error(), r.message());
    }
    return mylib::result<gpu::ComputeOutput>::success(
        gpu::ComputeOutput::cpu_result(r.value(), in.layout));
}

// GPU 张量反向核：dy 已在 GPU 上（零传输），3 步 dispatch（grad_input / grad_weights / grad_bias），
// dX 全程不出 GPU；权重/偏置梯度仍在核内下载并累积到 Parameter
mylib::result<gpu::GpuTensor> Conv2dOperator::backward_gpu_tensor(
    const gpu::GpuTensor& grad_output) {
    print(MES::_log, "<Conv2d> [DIAG] entering backward_gpu_tensor");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    if (!grad_output.has_gpu_buffer() || grad_output.element_count() == 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::invalid_argument, "backward_gpu_tensor: grad_output 无有效 GPU 缓冲");
    }

    // 张量形状交叉校验（与 CPU 路径 `Conv2dOperator::backward` 的逐维校验同构）：
    // dy 的形状直接决定本次反向的几何（B/OC/OH/OW），错形梯度会静默算出体积与数值都不同的
    // 反向结果（CPU 路径与改造前的旧代码都会拒绝）。成员为 0（前向从未维护）或无 shape 时
    // 跳过校验 —— 宁可放行也不能误报打断合法调用。
    if (grad_output.has_shape()) {
        const auto& ds = grad_output.shape();
        const auto mismatch = [&]() {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::invalid_argument,
                "Conv2d backward GPU 张量反向：梯度形状与算子输出形状不匹配");
        };
        if (ds.size() == 4) {   // [B,OC,OH,OW]
            if ((out_channels_ > 0 && ds[1] != out_channels_) ||
                (out_h_ > 0 && ds[2] != static_cast<size_t>(out_h_)) ||
                (out_w_ > 0 && ds[3] != static_cast<size_t>(out_w_)) ||
                (cached_batch_n_ > 0 && ds[0] != cached_batch_n_)) {
                return mismatch();
            }
        } else if (ds.size() == 3) {   // [OC,OH,OW]（对应 CPU 路径的 3D 兼容分支）
            if ((out_channels_ > 0 && ds[0] != out_channels_) ||
                (out_h_ > 0 && ds[1] != static_cast<size_t>(out_h_)) ||
                (out_w_ > 0 && ds[2] != static_cast<size_t>(out_w_))) {
                return mismatch();
            }
        }
    }

    // P2 存储一致性守卫：前向驻留缓存与 dy 存储精度不一致（混合链 / 错误配对）
    // ⇒ 明确失败交调用方回退 CPU（download/upload 边界自动转换），不静默错读
    if (gpu_input_cache_.has_gpu_buffer() &&
        grad_output.dtype() != gpu_input_cache_.dtype()) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "Conv2d backward GPU: dy 与前向输入缓存存储精度不一致，回退 CPU");
    }

    // 输入来源选择：仅当「无 CPU 输入镜像（纯 GPU 前向路径）或驻留缓存与镜像元素数一致」时
    // 复用驻留缓存（零传输），否则以 cached_input_ 为准重新上传；与 dense_operator.cpp 的既有
    // 先例同构。不能无条件复用驻留缓存：GPU 前向(A 尺寸) → CPU 前向(B 尺寸) 交错后，驻留缓存
    // 是 A 的输入而 OH/OW 来自 B 的 dy → grad_input_elements 会拿 A 的 H/W 配 B 的 OH/OW，
    // 混合两种几何静默产出错值梯度（无处可察）。判定结果后面选 gpu_x 时复用，避免两处漂移。
    const bool reuse_resident =
        gpu_input_cache_.has_gpu_buffer() &&
        (cached_input_.size() == 0 ||
         gpu_input_cache_.element_count() == cached_input_.size());

    // 形状参数：dy 给出 OC/OH/OW（其形状已在上方与算子输出形状交叉校验）；
    // 输入空间尺寸 H/W 只能来自前向缓存，且必须与 gpu_x 的来源同源（见上）。
    size_t B = cached_batch_n_ > 0 ? cached_batch_n_ : 1;
    int OC = static_cast<int>(out_channels_);
    int IC = static_cast<int>(in_channels_);
    int k = static_cast<int>(kernel_size_);
    int OH = out_h_;
    int OW = out_w_;
    int H = 0, W = 0;
    if (grad_output.has_shape() && grad_output.shape().size() == 4) {
        B = grad_output.shape()[0];
        OC = static_cast<int>(grad_output.shape()[1]);
        OH = static_cast<int>(grad_output.shape()[2]);
        OW = static_cast<int>(grad_output.shape()[3]);
    }
    // 取回输入空间尺寸（与 gpu_x 同源：复用驻留缓存时取驻留 shape，重传时取 CPU 镜像）
    if (reuse_resident && gpu_input_cache_.has_shape()
        && gpu_input_cache_.shape().size() == 4) {
        B = gpu_input_cache_.shape()[0];   // 与 dy 的 B 同源，二者不一致时以前向输入为准
        H = static_cast<int>(gpu_input_cache_.shape()[2]);
        W = static_cast<int>(gpu_input_cache_.shape()[3]);
    } else if (cached_input_.ndim() == 4) {
        B = cached_input_.dim(0);
        H = static_cast<int>(cached_input_.dim(2));
        W = static_cast<int>(cached_input_.dim(3));
    } else if (cached_input_.ndim() == 3) {
        H = static_cast<int>(cached_input_.dim(1));
        W = static_cast<int>(cached_input_.dim(2));
    }
    int S = static_cast<int>(stride_);
    int P = static_cast<int>(padding_);
    int KK = IC * k * k;

    if (B == 0 || H <= 0 || W <= 0) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::unavailable,
            "backward GPU：缺少卷积输入 shape，回退 CPU");
    }

    // 复用前向 ensure_params_on_gpu 的版本缓存：版本号未变时零重传权重（H4）
    // P2：缓存 dtype 随 dy（与反向着色器变体同轴；OFF 轨恒 fp32）
    auto params_r = ensure_params_on_gpu(LayoutKind::image, grad_output.dtype());
    if (!params_r.ok()) {
        return mylib::result<gpu::GpuTensor>::failure(
            params_r.error(), params_r.message());
    }
    auto& gpu_w = gpu_weight_cache_;

    // dy 来自入参，已在 GPU —— 共享同一缓冲，零传输
    gpu::GpuTensor gpu_dy = grad_output.share_buffer();
    gpu::GpuTensor gpu_x;
    // 注意：此 lambda 仍被下面的 gpu_x 回退分支使用，不可随 dy 上传一起删除
    // P2：fresh 上传的存储随 dy（与反向着色器变体同轴；OFF 轨 fp32 不变）
    auto upload = [&](gpu::GpuTensor& gt, const Tensor& t) -> bool {
        if (!ctx.allocate_gpu_tensor(gt, t.size(), LayoutKind::image,
                                     grad_output.dtype())) return false;
        gt.set_host(t.values(), LayoutKind::image);
        diagnostics::upload_site_scope site("conv_bwd_cache");
        return ctx.upload_to_gpu(gt);
    };
    if (reuse_resident) {
        gpu_x = gpu_input_cache_;   // 共享前向 GPU 输入 buffer，零上传（H/W 同取驻留 shape）
    } else if (!upload(gpu_x, cached_input_)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward GPU 输入上传失败");
    }

    auto* disp = ctx.dispatcher();
    size_t grad_input_elements = B * IC * H * W;
    // T2：fp32 + DX12 走新的分块 GEMM 反向（col_dy + tiled GEMM；dW 走 split-K 分块）；
    // T14：fp16 + DX12 + 路线 B（非 LEGACY 且 DXC native 可用）+ 开关开 ⇒ 走同一套
    // 快路径的 native half 变体（col/dX/dW 操作数 half，参数梯度 dW/db 恒 fp32）。
    // 其他组合（fp16 路线 A / GL）保持旧内核不变。环境变量可回退（缺省开）。
    const bool bwd_f16_native =
        (grad_output.dtype() == gpu::GpuDType::fp16) &&
        (ctx.backend() == rhi::backend_type::directx12) &&
        gpu::shaders::fp16_native_route(true) && conv_fp16_bwd_gemm_enabled();
    const bool use_gemm_bwd =
        ((grad_output.dtype() == gpu::GpuDType::fp32) || bwd_f16_native) &&
        (ctx.backend() == rhi::backend_type::directx12) && conv_bwd_gemm_enabled();
    // 探针同窗 A/B 结论：dX 的 col 物化成本随 IC 变小而相对变贵，IC<32 时旧逐元素内核更快
    // （如 3→16@640 旧 5.7 ms vs 新 37.8 ms；16→32@320 旧 14.3 vs 新 18.7）；
    // dW 的 32x32 分块对极小输出（OC*KK<1024）有 tile 浪费，旧组归约更快（3→16@640 旧 4.9 vs 新 5.9）。
    const bool use_dx_gemm = use_gemm_bwd && IC >= 32;
    // T9：1x1 无 im2col 直达 dX（只限 k=1,S=1,P=0，输出与输入同 H/W）。col_dy 对 1x1 只是
    // 把 dy 按 (oc,b,hw) 重排，直接读 dy 省一次 col dispatch 与 kdim*s_total 缓冲；累加序与
    // col+GEMM 相同（K=oc 升序，kk 步长 8，块内 k 升序）。IC>=32 与 N 维工作组分块上限
    // 仍守既有门槛（超限回退 col+GEMM）。
    const std::size_t dx_s_total = static_cast<std::size_t>(B) *
                                   static_cast<std::size_t>(H) *
                                   static_cast<std::size_t>(W);
    const std::size_t dx_max_groups_y = ctx.device_limits().max_compute_work_group_count[1]
                                            ? ctx.device_limits().max_compute_work_group_count[1]
                                            : 65535u;
    const bool use_dx_direct_1x1 = use_gemm_bwd && IC >= 32 && k == 1 && S == 1 && P == 0 &&
                                   conv_bwd_1x1_dx_enabled() &&
                                   ((dx_s_total + 31) / 32) <= dx_max_groups_y;
    const bool use_dw_gemm = use_gemm_bwd &&
                             ((static_cast<std::size_t>(OC) * static_cast<std::size_t>(KK) >= 1024u) ||
                              (k == 1 && conv_bwd_1x1_dw_enabled()));

    // Step 1: grad_input（dx = W^T * dy，融合 col2im）
    // P2：dx 存储随 dy（与反向着色器变体同轴）
    gpu::GpuTensor gpu_dx;
    if (!ctx.allocate_gpu_tensor(gpu_dx, grad_input_elements, LayoutKind::image,
                                 grad_output.dtype())) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward grad_input 分配失败");
    }

    if (use_dx_direct_1x1) {
        // ── T9：1x1 直达 dX GEMM（k_conv2d_backward_input_gemm_1x1_hlsl）──
        // dX[M=IC, N=B*H*W] = W^T[IC, OC] x dy[OC, B*H*W]；A 按权重原生 [OC][IC] 转置读，
        // B 按 (b,oc,hw) 直接读 dy，单 dispatch 覆盖全部 N（无 col 缓冲、无 tile 循环）。
        rhi::compute_shader_config cfg;
        cfg.shader_source = bwd_f16_native
                                ? gpu::shaders::k_conv2d_backward_input_gemm_1x1_fp16_native_hlsl
                                : gpu::shaders::k_conv2d_backward_input_gemm_1x1_hlsl;
        cfg.name = bwd_f16_native ? "conv2d_backward_input_gemm_1x1_fp16_native"
                                  : "conv2d_backward_input_gemm_1x1";
        cfg.entry_point = "main";
        cfg.local_size_x = 8;
        cfg.local_size_y = 8;
        cfg.push_constants = {
            static_cast<uint32_t>(IC),                         // [0] M = IC
            static_cast<uint32_t>(OC),                         // [1] Kdim = OC
            static_cast<uint32_t>(H * W),                      // [2] HW
            static_cast<uint32_t>(dx_s_total),                 // [3] Nlimit = B*HW
            0u, 0u, 0u, 0u
        };
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error,
                "backward grad_input 1x1 GEMM 着色器设置失败");
        }
        disp->bind_buffer(0, &gpu_w.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);
        const uint32_t gx_1x1 = static_cast<uint32_t>(((IC + 31) / 32) * 8);
        const uint32_t gy_1x1 = static_cast<uint32_t>(((dx_s_total + 31) / 32) * 8);
        auto dr = disp->dispatch_global(gx_1x1, gy_1x1, 1);
        if (!dr.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error,
                "backward grad_input 1x1 GEMM 调度失败: " + dr.error_message);
        }
    } else if (use_dx_gemm) {
        // ── T2 新路径：col_dy[OC*K*K, B*H*W] × W^T[IC, OC*K*K] → dx[B,IC,H,W] ──
        // 与 forward 的 im2col+GEMM 同构：按 SSBO 预算切 tile，逐 tile 构造 col 后 GEMM。
        const std::size_t k2 = static_cast<std::size_t>(k) * static_cast<std::size_t>(k);
        const std::size_t kdim = static_cast<std::size_t>(OC) * k2;
        const std::size_t s_total = static_cast<std::size_t>(B) * static_cast<std::size_t>(H) *
                                    static_cast<std::size_t>(W);
        const std::size_t budget =
            std::min<std::size_t>(16u * 1024 * 1024, ctx.max_tile_elements());
        std::size_t tile_max = (kdim > 0) ? budget / kdim : s_total;
        if (tile_max == 0) tile_max = 1;
        if (tile_max > s_total) tile_max = s_total;
        const auto& limits = ctx.device_limits();
        const std::size_t max_groups_x = limits.max_compute_work_group_count[0]
            ? limits.max_compute_work_group_count[0] : 65535;
        const std::size_t max_groups_y = limits.max_compute_work_group_count[1]
            ? limits.max_compute_work_group_count[1] : 65535;
        const std::size_t max_tile_by_groups = std::min(max_groups_x, max_groups_y) * 8;
        if (tile_max > max_tile_by_groups) tile_max = max_tile_by_groups;

        gpu::GpuTensor gpu_col;
        if (!ctx.allocate_gpu_tensor(gpu_col, kdim * tile_max, LayoutKind::image,
                                     bwd_f16_native ? gpu::GpuDType::fp16
                                                    : gpu::GpuDType::fp32)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_input col 分配失败: " +
                                                       ctx.last_error());
        }

        std::size_t remaining = s_total;
        std::size_t tile_offset = 0;
        while (remaining > 0) {
            const std::size_t tile_count = std::min(remaining, tile_max);
            {
                rhi::compute_shader_config cfg;
                cfg.shader_source =
                    bwd_f16_native
                        ? gpu::shaders::k_conv2d_backward_input_col_fp16_hlsl
                        : gpu::shaders::k_conv2d_backward_input_col_hlsl;
                cfg.name = bwd_f16_native ? "conv2d_backward_input_col_fp16"
                                          : "conv2d_backward_input_col";
                cfg.entry_point = "main";
                cfg.local_size_x = 8;
                cfg.local_size_y = 8;
                cfg.push_constants = {
                    static_cast<uint32_t>(OC), static_cast<uint32_t>(k),
                    static_cast<uint32_t>(OH), static_cast<uint32_t>(OW),
                    static_cast<uint32_t>(H), static_cast<uint32_t>(W),
                    static_cast<uint32_t>(S), static_cast<uint32_t>(P),
                    static_cast<uint32_t>(H * W),
                    static_cast<uint32_t>(s_total),
                    static_cast<uint32_t>(tile_offset),
                    static_cast<uint32_t>(tile_count),
                    static_cast<uint32_t>(kdim)
                };
                std::vector<rhi::descriptor_binding> bindings = {
                    {0, rhi::descriptor_type::storage_buffer, 1, 0},
                    {1, rhi::descriptor_type::storage_buffer, 1, 0}
                };
                if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "backward grad_input col 着色器设置失败");
                }
                disp->bind_buffer(0, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(1, &gpu_col.buffer(), rhi::descriptor_type::storage_buffer);
                auto dr = disp->dispatch_global(static_cast<uint32_t>(tile_count),
                                                static_cast<uint32_t>(kdim), 1);
                if (!dr.success) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "backward grad_input col 调度失败: " + dr.error_message);
                }
            }
            {
                rhi::compute_shader_config cfg;
                cfg.shader_source =
                    bwd_f16_native
                        ? gpu::shaders::k_conv2d_backward_input_gemm_fp16_native_hlsl
                        : gpu::shaders::k_conv2d_backward_input_gemm_hlsl;
                cfg.name = bwd_f16_native ? "conv2d_backward_input_gemm_fp16_native"
                                          : "conv2d_backward_input_gemm";
                cfg.entry_point = "main";
                cfg.local_size_x = 8;
                cfg.local_size_y = 8;
                cfg.push_constants = {
                    static_cast<uint32_t>(IC),
                    static_cast<uint32_t>(s_total),
                    static_cast<uint32_t>(kdim),
                    static_cast<uint32_t>(tile_offset),
                    static_cast<uint32_t>(tile_count),
                    static_cast<uint32_t>(H * W),
                    static_cast<uint32_t>(k2)
                };
                std::vector<rhi::descriptor_binding> bindings = {
                    {0, rhi::descriptor_type::storage_buffer, 1, 0},
                    {1, rhi::descriptor_type::storage_buffer, 1, 0},
                    {2, rhi::descriptor_type::storage_buffer, 1, 0},
                    {3, rhi::descriptor_type::storage_buffer, 1, 0}
                };
                if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "backward grad_input GEMM 着色器设置失败");
                }
                disp->bind_buffer(0, &gpu_w.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(1, &gpu_col.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(2, &gpu_col.buffer(), rhi::descriptor_type::storage_buffer);
                disp->bind_buffer(3, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);
                const uint32_t gemm_gx =
                    static_cast<uint32_t>(((IC + 31) / 32) * 8);
                const uint32_t gemm_gy =
                    static_cast<uint32_t>(((static_cast<int>(tile_count) + 31) / 32) * 8);
                auto dr = disp->dispatch_global(gemm_gx, gemm_gy, 1);
                if (!dr.success) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "backward grad_input GEMM 调度失败: " + dr.error_message);
                }
            }
            tile_offset += tile_count;
            remaining -= tile_count;
        }
    } else {
        rhi::compute_shader_config cfg1;
        {
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_conv2d_backward_input_glsl,
                gpu::shaders::k_conv2d_backward_input_fp16_glsl,
                gpu::shaders::k_conv2d_backward_input_hlsl,
                gpu::shaders::k_conv2d_backward_input_fp16_hlsl,
                "conv2d_backward_input",
                ctx.backend() == rhi::backend_type::directx12, grad_output.dtype());
            cfg1.shader_source = pick.source;
            cfg1.name = pick.name;
        }
        cfg1.entry_point = "main";
        cfg1.local_size_x = 256;
        cfg1.push_constants = {
            static_cast<uint32_t>(IC), static_cast<uint32_t>(OC), static_cast<uint32_t>(k),
            static_cast<uint32_t>(OH), static_cast<uint32_t>(OW), static_cast<uint32_t>(KK),
            static_cast<uint32_t>(S), static_cast<uint32_t>(P),
            static_cast<uint32_t>(H), static_cast<uint32_t>(W), static_cast<uint32_t>(B)
        };

        std::vector<rhi::descriptor_binding> bindings1 = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg1) || !disp->create_and_bind_descriptor_set(bindings1)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_input 着色器设置失败");
        }
        disp->bind_buffer(0, &gpu_w.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(2, &gpu_dx.buffer(), rhi::descriptor_type::storage_buffer);

        auto dr1 = disp->dispatch_global(static_cast<uint32_t>(grad_input_elements), 1, 1);
        if (!dr1.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_input 调度失败: " + dr1.error_message);
        }
    }

    // Step 2: grad_weights（dw = dy^T * x_im2col，融合 im2col）
    // P2：dw = 参数梯度 scratch 保持 fp32（方案 §3.1 铁律；缺省即 fp32，显式钉死）
    gpu::GpuTensor gpu_dw;
    if (!ctx.allocate_gpu_tensor(gpu_dw, OC * KK, LayoutKind::image,
                                 gpu::GpuDType::fp32)) {
        return mylib::result<gpu::GpuTensor>::failure(
            mylib::error_code::internal_error, "backward grad_weights 分配失败");
    }

    // T5：fp32 时 dW 仅小 WN（≤1024）走「256 线程组归约一个元素」的组归约版；大 WN 与
    // fp16 走旧内核。依据同窗配对 A/B（--breakdown --ab-env）：组归约版对小 WN（如 stem
    // 3→16@640，WN=432）有效，db 并行亦有净收益；大 WN 的 WN*256 线程发射/同步爆炸反而
    // 更慢；空间分段+二段归约版与旧内核持平（不计入收益），故不采用。
    const bool par_fp32 = (grad_output.dtype() == gpu::GpuDType::fp32) &&
                          conv_bwd_parallel_enabled();
    // T9：dW GEMM 链内融合 db（MYLIB_V3_CONV_BWD_DWDB_FUSE）。GEMM 核在 A 块载入时按
    // split 累加 dy 行和；splits==1 由 GEMM 直写 db，splits>1 写 db partial 后由 reduce 核
    // 同时收口 dW 与 db。省去 Step 3 的独立 db dispatch（保留原 fp32 组归约核为回退）。
    const bool db_fuse = use_dw_gemm && conv_bwd_dwdb_fuse_enabled();
    gpu::GpuTensor gpu_db;
    bool db_done = false;   // true = db 已由 dW GEMM 链写出，Step 3 跳过
    if (db_fuse) {
        if (!ctx.allocate_gpu_tensor(gpu_db, OC, LayoutKind::image,
                                     gpu::GpuDType::fp32)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_bias 分配失败");
        }
    }
    if (use_dw_gemm) {
        // ── T2 新路径：32x32 分块 dW + 空间 split-K ──
        // 块数不足时按空间维切 split（每 split 写 partial，reduce 按 split 升序合并）。
        const std::size_t ktot = static_cast<std::size_t>(B) *
                                 static_cast<std::size_t>(OH) *
                                 static_cast<std::size_t>(OW);
        const std::size_t mn_tiles =
            static_cast<std::size_t>((OC + 31) / 32) *
            static_cast<std::size_t>((KK + 31) / 32);
        std::size_t splits = 1;
        if (mn_tiles > 0 && mn_tiles < 512) {
            splits = std::min<std::size_t>(64, (512 + mn_tiles - 1) / mn_tiles);
        }
        if (splits > ktot && ktot > 0) splits = ktot;
        if (splits == 0) splits = 1;
        const std::size_t chunk = (ktot + splits - 1) / splits;
        if (chunk > 0) splits = (ktot + chunk - 1) / chunk;

        gpu::GpuTensor gpu_dw_partial;
        gpu::GpuTensor gpu_db_partial;
        gpu::GpuTensor* dw_target = &gpu_dw;
        if (splits > 1) {
            const std::size_t partial_elems = splits * static_cast<std::size_t>(OC) *
                                              static_cast<std::size_t>(KK);
            if (!ctx.allocate_gpu_tensor(gpu_dw_partial, partial_elems, LayoutKind::image,
                                         gpu::GpuDType::fp32)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "backward grad_weights 分块 partial 分配失败: " + ctx.last_error());
            }
            dw_target = &gpu_dw_partial;
            if (db_fuse) {
                if (!ctx.allocate_gpu_tensor(gpu_db_partial,
                                             splits * static_cast<std::size_t>(OC),
                                             LayoutKind::image, gpu::GpuDType::fp32)) {
                    return mylib::result<gpu::GpuTensor>::failure(
                        mylib::error_code::internal_error,
                        "backward grad_bias 分块 partial 分配失败: " + ctx.last_error());
                }
            }
        }
        {
            rhi::compute_shader_config cfg;
            cfg.shader_source =
                bwd_f16_native
                    ? gpu::shaders::k_conv2d_backward_weight_gemm_fp16_native_hlsl
                    : gpu::shaders::k_conv2d_backward_weight_gemm_hlsl;
            cfg.name = bwd_f16_native ? "conv2d_backward_weight_gemm_fp16_native"
                                      : "conv2d_backward_weight_gemm";
            cfg.entry_point = "main";
            cfg.local_size_x = 8;
            cfg.local_size_y = 8;
            // [13]=db_mode：0=不写 db，1=直写 gpu_db（splits==1），2=写 db partial
            const uint32_t db_mode = db_fuse ? ((splits > 1) ? 2u : 1u) : 0u;
            cfg.push_constants = {
                static_cast<uint32_t>(OC), static_cast<uint32_t>(IC),
                static_cast<uint32_t>(k), static_cast<uint32_t>(OH),
                static_cast<uint32_t>(OW), static_cast<uint32_t>(KK),
                static_cast<uint32_t>(S), static_cast<uint32_t>(P),
                static_cast<uint32_t>(H), static_cast<uint32_t>(W),
                static_cast<uint32_t>(B), static_cast<uint32_t>(splits),
                static_cast<uint32_t>(chunk), db_mode, 0u, 0u
            };
            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, 0},
                {1, rhi::descriptor_type::storage_buffer, 1, 0},
                {2, rhi::descriptor_type::storage_buffer, 1, 0},
                {3, rhi::descriptor_type::storage_buffer, 1, 0}
            };
            if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "backward grad_weights GEMM 着色器设置失败");
            }
            disp->bind_buffer(0, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(1, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(2, &dw_target->buffer(), rhi::descriptor_type::storage_buffer);
            // db_mode==0 时 shader 不访问 u3；仍绑定合法缓冲以满足描述符校验
            gpu::GpuTensor* db_bind = db_fuse
                ? ((splits > 1) ? &gpu_db_partial : &gpu_db) : &gpu_dw;
            disp->bind_buffer(3, &db_bind->buffer(), rhi::descriptor_type::storage_buffer);
            const uint32_t gx = static_cast<uint32_t>(((OC + 31) / 32) * 8);
            const uint32_t gy = static_cast<uint32_t>(((KK + 31) / 32) * 8);
            auto dr = disp->dispatch_global(gx, gy, static_cast<uint32_t>(splits));
            if (!dr.success) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "backward grad_weights GEMM 调度失败: " + dr.error_message);
            }
        }
        if (splits > 1) {
            rhi::compute_shader_config cfg;
            cfg.shader_source = gpu::shaders::k_conv2d_backward_weight_reduce_hlsl;
            cfg.name = "conv2d_backward_weight_reduce";
            cfg.entry_point = "main";
            cfg.local_size_x = 256;
            const uint32_t wn = static_cast<uint32_t>(OC * KK);
            // [3]=db_count：0=不写 db；>0=同时把各 split 的 db partial 按 split 升序求和
            cfg.push_constants = { wn, static_cast<uint32_t>(splits), wn,
                                   db_fuse ? static_cast<uint32_t>(OC) : 0u };
            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, 0},
                {1, rhi::descriptor_type::storage_buffer, 1, 0},
                {2, rhi::descriptor_type::storage_buffer, 1, 0},
                {3, rhi::descriptor_type::storage_buffer, 1, 0}
            };
            if (!disp->set_shader(cfg) || !disp->create_and_bind_descriptor_set(bindings)) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "backward grad_weights reduce 着色器设置失败");
            }
            disp->bind_buffer(0, &gpu_dw_partial.buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(1, &gpu_dw.buffer(), rhi::descriptor_type::storage_buffer);
            gpu::GpuTensor* db_partial_bind = db_fuse ? &gpu_db_partial : &gpu_dw_partial;
            gpu::GpuTensor* db_out_bind = db_fuse ? &gpu_db : &gpu_dw;
            disp->bind_buffer(2, &db_partial_bind->buffer(), rhi::descriptor_type::storage_buffer);
            disp->bind_buffer(3, &db_out_bind->buffer(), rhi::descriptor_type::storage_buffer);
            auto dr = disp->dispatch_global(wn, 1, 1);
            if (!dr.success) {
                return mylib::result<gpu::GpuTensor>::failure(
                    mylib::error_code::internal_error,
                    "backward grad_weights reduce 调度失败: " + dr.error_message);
            }
        }
        db_done = db_fuse;
    } else {
        const bool par_dw_fp32 = (grad_output.dtype() == gpu::GpuDType::fp32) &&
                                 conv_bwd_dw_parallel_enabled();
        const std::size_t wn = static_cast<std::size_t>(OC) * KK;
        const bool par_dw = par_dw_fp32 && wn <= 1024u;
        rhi::compute_shader_config cfg2;
        if (par_dw) {
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_conv2d_backward_weight_par_glsl, nullptr,
                gpu::shaders::k_conv2d_backward_weight_par_hlsl, nullptr,
                "conv2d_backward_weight_par",
                ctx.backend() == rhi::backend_type::directx12, false);
            cfg2.shader_source = pick.source;
            cfg2.name = pick.name;
        } else {
            // 变体按 dy 轴选择（fp16 变体读 packed dy/x、写 plain fp32 dW）
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_conv2d_backward_weight_glsl,
                gpu::shaders::k_conv2d_backward_weight_fp16_glsl,
                gpu::shaders::k_conv2d_backward_weight_hlsl,
                gpu::shaders::k_conv2d_backward_weight_fp16_hlsl,
                "conv2d_backward_weight",
                ctx.backend() == rhi::backend_type::directx12, grad_output.dtype());
            cfg2.shader_source = pick.source;
            cfg2.name = pick.name;
        }
        cfg2.entry_point = "main";
        cfg2.local_size_x = 256;
        cfg2.push_constants = {
            static_cast<uint32_t>(OC), static_cast<uint32_t>(IC), static_cast<uint32_t>(k),
            static_cast<uint32_t>(OH), static_cast<uint32_t>(OW), static_cast<uint32_t>(KK),
            static_cast<uint32_t>(S), static_cast<uint32_t>(P),
            static_cast<uint32_t>(H), static_cast<uint32_t>(W), static_cast<uint32_t>(B)
        };

        std::vector<rhi::descriptor_binding> bindings2 = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg2) || !disp->create_and_bind_descriptor_set(bindings2)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_weights 着色器设置失败");
        }
        disp->bind_buffer(0, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_x.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(2, &gpu_dw.buffer(), rhi::descriptor_type::storage_buffer);

        // 组归约版按「每元素一个 256 线程组」换算全局线程数（dispatch_global 内部再除以 local）。
        auto dr2 = disp->dispatch_global(
            static_cast<uint32_t>(par_dw ? wn * 256u : wn), 1, 1);
        if (!dr2.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_weights 调度失败: " + dr2.error_message);
        }
    }

    // Step 3: grad_bias（db = sum_spatial(dy)）
    // P2：db = 参数梯度 scratch 保持 fp32（同 Step 2）
    // T9：db 已由 dW GEMM 链产出（db_fuse）时整段跳过，省一次 db dispatch。
    if (!db_done) {
        if (!gpu_db.has_gpu_buffer() &&
            !ctx.allocate_gpu_tensor(gpu_db, OC, LayoutKind::image,
                                     gpu::GpuDType::fp32)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_bias 分配失败");
        }

        rhi::compute_shader_config cfg3;
        if (par_fp32) {
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_conv2d_backward_bias_par_glsl, nullptr,
                gpu::shaders::k_conv2d_backward_bias_par_hlsl, nullptr,
                "conv2d_backward_bias_par",
                ctx.backend() == rhi::backend_type::directx12, false);
            cfg3.shader_source = pick.source;
            cfg3.name = pick.name;
        } else {
            const auto pick = gpu::shaders::pick_shader(
                gpu::shaders::k_conv2d_backward_bias_glsl,
                gpu::shaders::k_conv2d_backward_bias_fp16_glsl,
                gpu::shaders::k_conv2d_backward_bias_hlsl,
                gpu::shaders::k_conv2d_backward_bias_fp16_hlsl,
                "conv2d_backward_bias",
                ctx.backend() == rhi::backend_type::directx12, grad_output.dtype());
            cfg3.shader_source = pick.source;
            cfg3.name = pick.name;
        }
        cfg3.entry_point = "main";
        cfg3.local_size_x = 256;
        cfg3.push_constants = {
            static_cast<uint32_t>(OC), static_cast<uint32_t>(OH), static_cast<uint32_t>(OW),
            static_cast<uint32_t>(B)
        };

        std::vector<rhi::descriptor_binding> bindings3 = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        if (!disp->set_shader(cfg3) || !disp->create_and_bind_descriptor_set(bindings3)) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error, "backward grad_bias 着色器设置失败");
        }
        disp->bind_buffer(0, &gpu_dy.buffer(), rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &gpu_db.buffer(), rhi::descriptor_type::storage_buffer);

        auto dr3 = par_fp32
                       ? disp->dispatch_global(static_cast<uint32_t>(OC) * 256u, 1, 1)
                       : disp->dispatch_global(static_cast<uint32_t>(OC), 1, 1);
        if (!dr3.success) {
            return mylib::result<gpu::GpuTensor>::failure(
                mylib::error_code::internal_error,
                "backward grad_bias 调度失败: " + dr3.error_message);
        }
    }  // if (!db_done)

    // T-P1B：参数梯度只写 GPU scratch，批内禁止 download（否则下载即 flush 拆批）。
    // Epilogue 在 end_batch_submit 之后经 flush_param_grads_to_parameters 统一读回累加。
    // 本函数成功返回 ⇒ pending 已就绪；失败路径不设 pending（调用方回退 CPU 时自行累加）。
    gpu_pending_dw_ = std::move(gpu_dw);
    gpu_pending_db_ = std::move(gpu_db);
    has_pending_param_grads_ = true;

    // dX 不下载：带上自己的形状 [B,IC,H,W] 直接返回（调用方按需读回）
    gpu_dx.set_shape({B, static_cast<size_t>(IC), static_cast<size_t>(H), static_cast<size_t>(W)});
    return mylib::result<gpu::GpuTensor>::success(std::move(gpu_dx));
}

// GPU backward（CPU 梯度通道）：上传 dy → 调 GPU 张量反向核 → 下载 dX
mylib::result<Tensor> Conv2dOperator::backward_gpu_impl(const Tensor& grad_output) {
    print(MES::_log, "<Conv2d> [DIAG] entering backward_gpu_impl");
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable, "GPU 上下文不可用");
    }
    gpu::GpuTensor gpu_dy;
    // P2：dy 存储随反向锚（驻留前向缓存 dtype / 否则精度状态；OFF 恒 fp32）
    if (!ctx.allocate_gpu_tensor(gpu_dy, grad_output.size(), LayoutKind::image,
                                 backward_anchor_dtype())) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 上传失败");
    }
    gpu_dy.set_host(grad_output.values(), LayoutKind::image);
    if (grad_output.ndim() > 0) gpu_dy.set_shape(grad_output.shape());
    {
        diagnostics::upload_site_scope site("conv_bwd_dy");
        if (!ctx.upload_to_gpu(gpu_dy)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::internal_error, "backward GPU 上传失败");
        }
    }

    auto dx = backward_gpu_tensor(gpu_dy);
    if (!dx.ok()) {
        return mylib::result<Tensor>::failure(dx.error(), dx.message());
    }

    // dX 的形状取自其自身携带的 shape：conv2d 的 dX 是 [B,IC,H,W]，与 dy 的 [B,OC,OH,OW] 元素数不同
    gpu::GpuTensor dl = dx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) {
        // T-P1B：dX 下载失败 ⇒ 本层将回退 CPU；丢弃已写入的参数梯度 pending，防双重累加
        clear_pending_param_grads();
        return mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "backward GPU 下载 grad_input 失败");
    }
    Tensor result(dl.has_shape() ? dl.shape()
                                 : std::vector<size_t>{dl.host_data().size()});
    std::copy(dl.host_data().begin(), dl.host_data().end(), result.data());
    return mylib::result<Tensor>::success(std::move(result));
}

// ==============================================================================
// T8 / S1-b：conv2d continuation —— 句柄 + 块体适配（**定义顺序：先句柄后成员函数**）
// ==============================================================================
//
// 为什么必须新增入口而不是拆 forward()（方案 §6.6 F1）：
//   `C2fOperator::run_chain`（c2f_operator.cpp:340-341）是
//   `result = op->forward(result.value())`，逐个子算子串行调用并**立即使用返回值**；
//   `SPPFOperator::forward` 同理。把 `forward()` 改成「返回 pending」会让复合算子读到
//   未写完的 Tensor，而 V2 图里 conv2d 的绝大多数调用恰恰来自复合算子。
//   新增入口的附带好处：V1 与复合算子**物理上走不到**这段代码 ⇒ C1（V1 位级不变）从
//   「设计纪律」变成「结构保证」，不需要任何 flag。
//
// 「序」的实质是 move 而非快照（方案 §6.6 末段）：
//   块体跑在池线程上，而 `std::mutex` 必须由加锁线程解锁（池线程解锁是 UB）⇒ 算子守卫
//   **必须在并行段开始前释放**。一旦释放，另一帧会立刻进入同一算子执行 `forward()`，
//   那里会 `cached_input_ = input` / `cached_col_.resize(...)` / 新建 `out_buf`。若只
//   「快照」（复制），数据安全但要多拷 4.9MB + 7.4MB；更关键的是**输出缓冲**根本没法
//   快照（它是本次计算的产物）。故把 `cached_input_` / 输出缓冲 / col 缓冲的所有权
//   **move 进句柄**：另一帧的 `forward()` 看到的是空 `cached_input_`/空 `cached_col_`，
//   它自己会重新填 —— 互不踩。
//   代价（方案已明示）：打破「一算子一份缓存」不变量，@640 conv_3 的 col ≈7.4MB/份 ×
//   3 帧 ≈ +15MB。缓解手段是 `col_pool_` 空缓冲复用链（kColPoolMax=3）。
//
// 输出缓冲为什么用 `shared_ptr<aligned_vector<float>>`：
//   `forward()` 的 `out_buf(N*M*out_spatial, 0.0f)` 被**构造函数零初始化**，而并行块体
//   只写自己的列区间 ⇒ 必须保留同样的零初始化，否则「本该留下 0 的元素」会变成脏值
//   ⇒ **破坏位级一致**。shared_ptr 保证只创建一次、块体共享同一份，且不会在块运行
//   期间被移动/重分配。
//
// 与「收」阶段的关系（零新增锁序面）：
//   `finish_forward_async` **不取**算子守卫、**不取** router：它只碰句柄自己持有的内存。
//   router 写入与 `complete_node_` 由引擎在 `on_complete` 回调里做。于是今日「guard 与
//   router_m 嵌套持有」在 continuation 下退化为「先后」，方向仍是 `op_guard → router_m`，
//   不新增环（方案 §6.6「锁序不变（且更弱）」）。
//
// C1 的零开销面：
//   `begin_forward_async` 里的 `decide_intraop(desc, /*reserve_quota=*‍/false)` 只在
//   `intraop_hint > 1` 时才调用（与 `forward()` 同一条判据）⇒ V1 / 训练链 / 未声明
//   `num_subtasks` 的调用**根本不进决策器**，零额外原子操作。

// 句柄：把「一次 continuation 前向」所需的**全部状态**从算子成员里搬出来。
// 生命周期：`begin_forward_async` 创建 → 引擎交给 continuation 执行器（块任务与
// on_complete 共同以 shared_ptr 保活）→ `finish_forward_async` 消费。
// 块体只读写这里、**绝不碰算子成员** ⇒ 守卫可以提前释放。
class Conv2dAsyncForward {
public:
    // ── 形状 ──
    size_t N = 1, C = 0;
    int H = 0, W = 0;
    int k = 0, s = 0, p = 0;
    int Hout = 0, Wout = 0;
    int M = 0, K = 0;
    int out_spatial = 0;
    size_t col_size = 0;
    // 列单元布局（T4）：**只保留 units**。`ntiles / nvec / units_per_sample` 不再存字段
    // ——块体 `conv_col_block` 在开头用 `conv_col_layout(out_spatial, …)` 现算
    // （T4 修复轮收敛：纯函数、行为逐位不变，省掉 3 字段 × 4 处透传）。
    int units = 0;        ///< 列单元总数 = N * units_per_sample（块体按它均分）
    int blocks = 1;
    bool is3d = false;

    // ── 权重/偏置指针（只读；推理期权重不变，取用于持守卫期间）──
    const float* wmat = nullptr;
    const float* bias = nullptr;

    // ── 「序」move 进来的缓存所有权 ──
    Tensor input;
    size_t batch_n = 1;
    bool cache_half = false;
    int out_h = 0, out_w = 0;
    core::aligned_vector<float> col;
    std::shared_ptr<core::aligned_vector<float>> out_buf;

    // ── 决策与失败旗标 ──
    core::intraop_decision decision;
    std::shared_ptr<std::atomic<bool>> gemm_failed;
};


core::aligned_vector<float> Conv2dOperator::take_col_buffer(size_t need) {
    for (size_t i = 0; i < col_pool_.size(); ++i) {
        if (col_pool_[i].capacity() >= need) {
            core::aligned_vector<float> buf = std::move(col_pool_[i]);
            col_pool_.erase(col_pool_.begin() + static_cast<std::ptrdiff_t>(i));
            buf.resize(need);   // capacity 足够时零分配
            return buf;
        }
    }
    return core::aligned_vector<float>(need);
}

void Conv2dOperator::give_col_buffer(core::aligned_vector<float>&& buf) {
    // 复用链只保活「有容量」的空缓冲；超上限就丢掉（让 allocator 回收）。
    if (buf.capacity() == 0) return;
    if (col_pool_.size() >= kColPoolMax) return;
    col_pool_.push_back(std::move(buf));
}

std::shared_ptr<Conv2dAsyncForward> Conv2dOperator::begin_forward_async(const Tensor& input) {
    // ── 前置校验：任一不满足即返回 nullptr，调用方走原 `forward()` ──
    if (in_channels_ == 0 || out_channels_ == 0 || kernel_size_ == 0) return nullptr;
    if (!check_layout(input).ok()) return nullptr;
    if (input.ndim() != 3 && input.ndim() != 4) return nullptr;

    const bool is3d = (input.ndim() == 3);
    const size_t N = is3d ? 1 : input.dim(0);
    const size_t C = is3d ? input.dim(0) : input.dim(1);
    const int H = static_cast<int>(is3d ? input.dim(1) : input.dim(2));
    const int W = static_cast<int>(is3d ? input.dim(2) : input.dim(3));
    if (C != in_channels_) return nullptr;

    const int k = static_cast<int>(kernel_size_);
    const int s = static_cast<int>(stride_);
    const int p = static_cast<int>(padding_);
    const int Hout = (H + 2 * p - k) / s + 1;
    const int Wout = (W + 2 * p - k) / s + 1;
    if (Hout <= 0 || Wout <= 0) return nullptr;

    const size_t cnk = in_channels_ * kernel_size_ * kernel_size_;
    const size_t col_size = cnk * static_cast<size_t>(Hout) * static_cast<size_t>(Wout);
    const int M = static_cast<int>(out_channels_);
    const int out_spatial = Hout * Wout;
    const int K = static_cast<int>(cnk);

    // ── 决策：只有调用方声明了并行宽度才问决策器（与 forward() 同一判据 ⇒ V1 零触达）──
    // T4：单元口径 = 列单元（16 列 tile + 尾部单列），与 forward() 逐字同源。
    // 决策期算一次 layout（块体不重算 layout 字段，见 conv_col_block 注释）。
    const int intraop_hint = static_cast<int>(core::intraop_subtasks());
    int col_tail = 0;
    int col_nvec = 0;
    int col_ntiles = 0;
    conv_col_layout(out_spatial, col_tail, col_nvec, col_ntiles);
    const int units_per_sample = col_ntiles + col_tail;
    const long long units = static_cast<long long>(N) *
                            static_cast<long long>(units_per_sample);
    core::intraop_decision sched;
    if (intraop_hint > 1) {
        core::intraop_work_desc wd;
        wd.kind = core::intraop_op_kind::conv2d;
        wd.work_units = static_cast<long long>(N) * static_cast<long long>(M) *
                        static_cast<long long>(Hout) * static_cast<long long>(Wout) *
                        static_cast<long long>(K);
        wd.total_units = units;
        wd.hint = intraop_hint;
        // ★ reserve_quota=false：额度由 continuation 的弹性份额统一发放（见头文件）
        sched = core::decide_intraop(wd, /*reserve_quota=*/false);
    }
    // 决策说「不值得 / 切不出 / 无并行上下文」⇒ 让调用方走原 `forward()`。
    // 拒绝路径的单线程计时采样（intraop_serial_timer）在 forward() 里，本入口只补记
    // 「进来过、但判不并行」这一笔决策（对 hint<=1 内部直接 return，零开销）。
    if (sched.blocks < 2) {
        core::note_intraop_decision(sched);
        return nullptr;
    }

    // ── 「序」：把成员缓存的所有权 move 进句柄 ──
    auto h = std::make_shared<Conv2dAsyncForward>();
    h->N = N;
    h->C = C;
    h->H = H;
    h->W = W;
    h->k = k;
    h->s = s;
    h->p = p;
    h->Hout = Hout;
    h->Wout = Wout;
    h->M = M;
    h->K = K;
    h->out_spatial = out_spatial;
    h->col_size = col_size;
    h->units = static_cast<int>(units);
    h->blocks = sched.blocks;
    h->decision = sched;
    h->is3d = is3d;
    h->wmat = weight_.value().data();
    h->bias = bias_.value().data();
    h->gemm_failed = std::make_shared<std::atomic<bool>>(false);

    // 输入：与 forward() 的 `cached_input_ = input` 等价（前向结束后算子持有的就是这份，
    // backward 依赖它）。这里**move 进句柄**、成员清空 ⇒ 另一帧的 forward() 看不到旧值。
    h->input = std::move(cached_input_);
    h->input = input;
    h->batch_n = N;
    // P2-D：half 存储标记在**填充点**统一重置（与 forward() 同点、同语义）
    h->cache_half = p2d_half_storage();
    h->out_h = Hout;
    h->out_w = Wout;

    // col 缓冲：从复用链取（够容量则零分配）
    h->col = take_col_buffer(N * col_size);

    // 输出缓冲：shared_ptr + 零初始化（与 forward() 的 out_buf 构造语义逐字一致）
    h->out_buf = std::make_shared<core::aligned_vector<float>>(
        N * out_channels_ * static_cast<size_t>(out_spatial), 0.0f);

    return h;
}

mylib::result<Tensor> Conv2dOperator::finish_forward_async(
    std::shared_ptr<Conv2dAsyncForward> handle) {
    if (!handle) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::finish_forward_async: 句柄为空");
    }
    if (handle->gemm_failed && handle->gemm_failed->load(std::memory_order_relaxed)) {
        // 与 forward() 并行分支的失败文案同义（块内不抛异常，只置旗标）
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: gemm 失败（算子内多线程内核）");
    }

    // ── 算子缓存的移交：输入与形状信息回填成员（backward 依赖它们）──
    // 此时**不取守卫**（本线程不持有它）。这些成员只在「本算子下一次 forward 进入时」
    // 被读取，而那次进入必须重新取守卫；本算子当前仍处于「已 begin 未 finish」的节点
    // 独占期（引擎保证同一节点不会并发开始两次）⇒ 无竞争。
    cached_input_ = std::move(handle->input);
    cached_batch_n_ = handle->batch_n;
    out_h_ = handle->out_h;
    out_w_ = handle->out_w;
    cache_half_ = handle->cache_half;
    if (!cache_half_) cached_col_words_.clear();

    // ── col 缓冲回填（与 forward() 的两条轨道逐字对齐）──
    // · OFF 轨：col 留在 cached_col_ 供 backward 使用；多余的旧缓冲交复用链。
    // · ON 轨 ：打包成 half 字后**真释放** fp32（与 forward() 的 `cached_col_ = {}` 同义）。
    if (handle->cache_half) {
        p2d_pack(handle->col.data(), handle->N * handle->col_size, cached_col_words_);
        cached_col_ = {};                    // 真释放（归还容量）
        give_col_buffer(std::move(handle->col));
    } else {
        give_col_buffer(std::move(cached_col_));
        cached_col_ = std::move(handle->col);
    }

    // ── 输出 Tensor（与 forward() 同形/同序）──
    Tensor out({handle->N, out_channels_,
                static_cast<size_t>(handle->Hout), static_cast<size_t>(handle->Wout)});
    std::copy(handle->out_buf->begin(), handle->out_buf->end(), out.data());

    if (handle->is3d) {
        return mylib::result<Tensor>::success(out.squeeze(0));
    }
    return mylib::result<Tensor>::success(std::move(out));
}

// ── 访问自由函数（引擎侧唯一入口）──
int conv2d_async_blocks(const std::shared_ptr<Conv2dAsyncForward>& h) {
    return h ? h->blocks : 1;
}

// 块体上下文：头文件里只有前向声明（`class Conv2dAsyncBlockCtx`），实现在此。
// 块任务只在**读**这些字段，故块内无竞争。
class Conv2dAsyncBlockCtx {
public:
    const float* in = nullptr;
    float* out = nullptr;
    float* col = nullptr;
    const float* wmat = nullptr;
    const float* bias = nullptr;
    int C = 0, H = 0, W = 0;
    int k = 0, s = 0, p = 0;
    int Hout = 0, Wout = 0;
    int out_spatial = 0;
    int M = 0, K = 0;
    size_t col_size = 0;
    // 列单元布局只留 units：`ntiles / nvec / units_per_sample` 由 `conv_col_block`
    // 用 `conv_col_layout(out_spatial, …)` 现算（T4 修复轮收敛，行为逐位不变）。
    int units = 0;
    int blocks = 1;
    std::atomic<bool>* failed = nullptr;
};

std::shared_ptr<Conv2dAsyncBlockCtx> conv2d_make_block_ctx(
    const std::shared_ptr<Conv2dAsyncForward>& h) {
    if (!h) return nullptr;
    auto c = std::make_shared<Conv2dAsyncBlockCtx>();
    c->in = h->input.data();
    c->out = h->out_buf ? h->out_buf->data() : nullptr;
    c->col = h->col.data();
    c->wmat = h->wmat;
    c->bias = h->bias;
    c->C = static_cast<int>(h->C);
    c->H = h->H;
    c->W = h->W;
    c->k = h->k;
    c->s = h->s;
    c->p = h->p;
    c->Hout = h->Hout;
    c->Wout = h->Wout;
    c->out_spatial = h->out_spatial;
    c->M = h->M;
    c->K = h->K;
    c->col_size = h->col_size;
    c->units = h->units;
    c->blocks = h->blocks;
    c->failed = h->gemm_failed.get();
    return c;
}

void* conv2d_block_ctx_raw(const std::shared_ptr<Conv2dAsyncBlockCtx>& ctx) {
    return ctx.get();
}

// P0-3：把**最终授予的块数**回写进块体上下文。
// 为什么要这个钩子（而不是让块体自己读执行器）：`conv_col_block` 的切分是
// `u0 = units*b/blocks`、`u1 = units*(b+1)/blocks`，分母是 `ctx->blocks`。执行器只跑
// `granted` 个块号 [0, granted)。若 `ctx->blocks` 仍是决策器的 `want > granted`：
//   块号 [granted, want) 对应的**列单元区间**永远不会被任何块覆盖 ⇒ 输出末段保持
//   init 的 0.0f ⇒ **静默数值截断**（t10 因 granted==want==31 侥幸 memcmp=0，覆盖不到）。
// 回写在**任何块被提交/执行之前**、由调用线程完成（此刻块体尚未启动 ⇒ 无竞争）。
void conv2d_block_ctx_set_blocks(void* raw, int granted_blocks) {
    auto* a = static_cast<Conv2dAsyncBlockCtx*>(raw);
    if (!a) return;
    a->blocks = (granted_blocks >= 2) ? granted_blocks : 1;
}

void conv2d_async_block_entry(void* ctx, int begin, int end) {
    auto* a = static_cast<Conv2dAsyncBlockCtx*>(ctx);
    if (!a) return;
    // 复用现成的纯块体 `conv_col_block`（本文件匿名命名空间里已可见）：
    // 「按块号区间算列单元区间 → im2col + gemm + bias」的完整实现。
    // **不重写算术**是位级一致的唯一可靠做法（同一段代码、同一循环嵌套）。
    ConvColBlockCtx c;
    c.in = a->in;
    c.out = a->out;
    c.col = a->col;
    c.wmat = a->wmat;
    c.bias = a->bias;
    c.C = a->C;
    c.H = a->H;
    c.W = a->W;
    c.k = a->k;
    c.s = a->s;
    c.p = a->p;
    c.Hout = a->Hout;
    c.Wout = a->Wout;
    c.out_spatial = a->out_spatial;
    c.M = a->M;
    c.K = a->K;
    c.col_size = a->col_size;
    c.units = a->units;
    c.blocks = a->blocks;
    c.failed = a->failed;
    conv_col_block(&c, begin, end);
}

const std::atomic<bool>& conv2d_async_failed(const std::shared_ptr<Conv2dAsyncForward>& h) {
    static const std::atomic<bool> never{false};
    if (!h || !h->gemm_failed) return never;
    return *h->gemm_failed;
}

} // namespace AI::neural_network::operators
