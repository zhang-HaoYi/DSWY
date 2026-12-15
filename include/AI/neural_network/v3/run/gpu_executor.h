// gpu_executor.h - V3 单帧 GPU 执行器（T10.3）
//
// 方案 T10 §4 / §6 T10.3（docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md）：
// - **唯一输入是 const ExecPlan&**，唯一后端事实来自 `compile::GpuDevicePlan`：
//   逐节点路由（dx12/cpu）、按输入数分流（单输入 forward_device、多输入
//   forward_multi_device，concat/detect_head 只有 multi 入口）。
// - **GPU 槽 = plan.memory 槽号**：帧结构 = 每槽一份 CPU Tensor + 可选 GpuTensor，
//   槽号/别名全部沿用 `plan.memory.slots`（不引入第二套编号）。
// - **权重编译期一次上传**：`upload_weights()` 在 `bind_weights` 之后调用一次，
//   逐节点 `set_compute_device(RHI)` + `warm_prologue_params()`（等价 v1
//   `warm_prologue_params`）；`run_frame` 帧内**不再上传权重**，跨帧共享。
// - **帧数据只走返回值/显式槽**：GPU 节点结果取 `ComputeOutput::gpu`（返回值）写入
//   该槽的 GpuTensor；**禁止读 `GpuOperator::gpu_output_cache_`**（gpu_operator.h:226
//   的每实例可变缓存，指向「最近一次成功前向」，不是帧数据源）。
// - **GPU 异常/失败一律降级**：捕获异常 → 该节点回退 CPU（同一 `Tensor&` 调
//   `op->forward` / `forward_multi`）+ 计数，**不崩、不把整帧判失败**（R5：
//   dense 曾在 DX12 抛异常导致进程 0xC0000409）。
// - **惰性 CPU 镜像（T6 M1，缺省）**：中间张量本来就驻留在 `gpu_slots` 里（GPU 槽
//   持有 `ComputeOutput::gpu.shared_ptr`），逐节点下载只是为了 ① 输出 ② 回退消费者的
//   输入镜像 ③ 逐节点对拍 ⇒ 缺省改为**按需**（`ensure_cpu_mirror`，按 **value 名**记
//   已物化，防槽别名覆盖）。槽号在 `plan.memory.slots` 里可复用 ⇒ 只做**按需**物化，
//   绝不做「帧末批量下载」。`GpuExecOptions::eager_downloads = true` 或环境变量
//   `MYLIB_V3_GPU_EAGER=1` 恢复旧语义（每节点立刻下载），供同二进制 A/B。
// **输出逐字节不变**是这一项的硬承诺（只减少 D2H 次数，不改 kernel/顺序/数据）。
// - **命令批（T6 M2；缺省关）**：`GpuExecOptions::batch_kernels = true` 或环境变量
//   `MYLIB_V3_GPU_BATCH=1` ⇒ **每帧一次批**：帧初 `begin_batch()`，帧末（**下载 outputs
//   之前**）`end_batch_submit()`；帧内 100+ 次 dispatch 只录制，批尾一次提交 + 一次
//   fence 等待（改前是每次 dispatch 都 `submit_and_wait`）。**不改 kernel/顺序/数据**
//   ⇒ `outputs` 与逐节点提交路径**逐字节相同**（`[BATCH-D1]` 用例 memcmp==0 验收）。
//   批是否真的合上，用 `GpuFrameStats::batch` 取证：帧内**被 CPU 读回强制 flush** 的
//   次数（`diagnostics::gpu_flush_count()` 增量）应为 **0**；>0 ⇒ 该节点把批拆了
//   （正确性由 `compute_context::download_from_gpu` 内的 `flush_batch_if_active` 保证，
//   代价只是收益缩水）。已知拆批点：算子「批内上传前关批」分支（`c2f_operator.cpp:989/995`、
//   `pooling_operator.cpp:1301/1305`、`:1812/1816`）**全部在反向路径**，前向帧不触发。
// - **回退 vs 全 CPU 位级**：回退节点走的就是现 CPU 路径 ⇒ 与「全 CPU」逐字节一致
//   （gpu_backend.md §5）。`compare_per_node` 打开时同一帧再跑一遍纯 CPU 参考，
//   逐节点打印 `max_abs/max_ulp/ulp@5e-2/max_rel`（容差门口径见 gpu_backend.md §4）。
// - **fp16 两轨显式钉住**：`GpuExecOptions::fp16_track` = "A"（`rhi::fp16_legacy_fp32
//   = true`，fp32 算 + fp16 存）/"B"（`rhi::g_dx12_native_fp16_avail_override = 1`）；
//   13 键按同一覆盖矩阵计数（`conv2d`/`dense` 另计 native；`conv_bn_silu` 自 T6 起有 fp16
//   存储核，按 `fp16_nodes` 计数、不再记 `fp16_unsupported_nodes`）。
//
// 与 `run::Session`（T4 并行执行器）的关系：本类是**顺序单帧**的诊断形态（GPU 单帧
// 主路径），不改 Session 的任何语义/统计字段；两者共用同一 `ExecPlan`。

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/gpu_device_plan.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run {

// ── 执行选项（不参与任何 hash；只影响诊断与精度轨） ─────────────────────────
struct GpuExecOptions {
    // 逐节点 CPU 参考（同一 plan 再跑一遍纯 CPU）：给出 max_abs/ULP 报告行。
    // 关掉时只做 GPU 帧 + 回退位级（性能形态），不产出逐节点报告。
    bool compare_per_node = true;
    // fp16 存储轨开关；false = 纯 fp32（缺省，T10.3 的 fp32 主档）。
    bool fp16 = false;
    // fp16 轨钉法："A" = fp16_legacy_fp32（fp32 算 + fp16 存）；
    //              "B" = g_dx12_native_fp16_avail_override=1（DXC native）。
    // 不钉则 DXC 可用时 A 会自动选 native、两轨同值（G6）。
    std::string fp16_track = "A";

    // ── 惰性 CPU 镜像（T6 M1；见 gpu_backend.md §11.6 / old/t6_gpu_design） ──
    // false（缺省）= **惰性**：GPU 节点成功后只把结果留在 GPU 槽（本来已驻留），
    //   **不再逐节点下载 CPU 镜像**；仅在这三种「消费者真的要看 CPU 值」的时刻按需
    //   物化：① 该 value ∈ `plan.outputs`（帧末要交出）；② 该节点 GPU 失败/异常、
    //   要回退 CPU 前，为其**每个输入**物化镜像（回退是「同一 Tensor& 调 op->forward」
    //   语义）；③ `compare_per_node`（诊断对拍）。
    // true = 恢复改前语义：每个 GPU 节点成功后立刻下载（downloads ≡ gpu_nodes）。
    // **有效值** = `eager_downloads || compare_per_node`；另可用环境变量
    // `MYLIB_V3_GPU_EAGER=1/0` 在会话构造时覆盖本字段（A/B 同二进制零重建）。
    // 数值承诺：两条路径的 `outputs` **逐字节相同**（本项只减少 D2H 次数，
    // 不改任何 kernel/顺序/数据；`tests/.../test_gpu_parity_fallback.cpp` 的
    // `[LAZY-*]` 用例逐字节验收）。
    bool eager_downloads = false;

    // ── 命令批（T6 M2；见 gpu_backend.md / old/t6_gpu_design §4 M2）──────────────
    // false（缺省）= 改前语义：每次 dispatch 立即执行 + `submit_and_wait`（逐节点同步）。
    // true = **每帧一次批**：帧初 `begin_batch()`，帧末（**下载 outputs 之前**）
    //   `end_batch_submit()` ⇒ 帧内全部 dispatch 只录制、批尾一次提交 + 一次 fence 等待。
    //   帧内**不得**出现会隐式 flush 的 CPU 读回（惰性镜像已保证中间张量不下载；本项
    //   在批模式下把 `plan.outputs` 的下载也推迟到关批之后）。
    // 有效值：先取本字段，再被环境变量 `MYLIB_V3_GPU_BATCH=1/0` 覆盖（只认 0/1；
    //   同二进制 A/B 零重建，与 `MYLIB_V3_GPU_EAGER` 同型）。**与 eager/对拍正交**：
    //   `eager_downloads` / `compare_per_node` 的逐节点下载会在批内强制 flush
    //   （`batch.flushes > 0`，结果仍正确，只是没有批的收益）。
    // 数值承诺：批只改「提交时机」，不改 kernel/顺序/数据 ⇒ `outputs` **逐字节不变**。
    bool batch_kernels = false;

    // ── 子批（T6 M3）：把「整帧一批」按节点数切成每 K 个节点一次提交 ─────────────
    // **只在 `batch_kernels` 生效时才有意义**（批关 ⇒ 本字段无效，帧循环一字不动）。
    //   0（缺省）/ 1 = 整帧批 = M2 原语义（帧内 1 次 begin_batch、帧末 1 次提交）。
    //   K >= 2     = 每 K 个节点 `end_batch_submit()` 后立刻 `begin_batch()`。
    // 动机（M2 负结果）：整帧一批时，批内释放的中间缓冲一个都不能复用 —— 非批路径每次
    // dispatch 的 `submit_and_wait` 末尾会 `retire_all`，批路径只在批尾
    // `retire_until(seq-1)`（`compute_context_vram.cpp:116-120`）⇒ office@640 的
    // 150–170 个中间缓冲整帧驻留，显存 506→951 MB、帧时约 2×。子批让每段结束时就地
    // 退役「上一段及以前」的缓冲 ⇒ 显存回到有界，同时保留段内「一次提交 + 一次 fence」。
    // 切点语义：**只整节点切**（该节点全部 dispatch 已录制、该节点的 CPU 读回已发生），
    // 批只改提交时机 ⇒ 任意节点边界的提交都不改变结果；末节点之后不切（帧末 ④ 关批）。
    // 有效值：env `MYLIB_V3_GPU_BATCH_CHUNK=K` 覆盖本字段（只认十进制整数，K<=1 视作整帧批；
    //   拼写错误不静默换档）。`batch_kernels=false` 时 `effective_batch_chunk()` 报 0。
    // 计数口径：`GpuBatchFrameStats::calls/submits` 都按**实际调用**计 ⇒ 子批下
    //   calls == submits == 段数（= ceil(节点数/K)）；`flushes` 语义**不变**（只计批内被
    //   CPU 读回强制 `flush_batch_if_active` 的次数；子批判点走 `end_batch_submit`，
    //   不计 flush，故 K 档的 flushes 与整帧批同口径、应同为 0）。
    int batch_chunk = 0;
};

// 逐节点报告行（T10.4 报告表的 v3 执行器侧供源）
struct GpuNodeReport {
    int node = -1;
    std::string name;
    std::string op_key;
    std::string backend;         // 实际执行后端："dx12" | "cpu"
    int arity = 0;
    bool gpu = false;            // 本节点结果由 GPU 产出
    bool fell_back = false;      // 回退到 CPU（原因见 fallback_reason）
    std::string fallback_reason; // "no_gpu_entry" / "gpu_exception: …" / "plan_backend=cpu" …
    bool compared = false;       // 有 CPU 参考可对比
    bool bit_equal = false;      // 与全 CPU 参考逐字节相等（回退档必须为 true）
    bool shape_mismatch = false;
    std::size_t elems = 0;
    std::size_t diff_elems = 0;
    double max_abs = 0.0;
    double max_rel = 0.0;
    std::uint32_t max_ulp = 0;      // 朴素 ULP（全元素；只打印不设门）
    std::uint32_t ulp_good = 0;     // 良态 ULP（|ref| ≥ 5e-2；fp32 档 ≤256）
};

// ── 命令批的帧级取证（T6 M2）────────────────────────────────────────────────
// 「批有没有真的合上」的唯一可证口径：批内被 CPU 读回强制同步的次数必须为 0。
// 三个字段都是**本帧**的增量（每次 run_frame 从 0 起算），不是进程累计。
struct GpuBatchFrameStats {
    // 本帧 `begin_batch()` **成功开批**的次数：整帧批恒 1；子批 K>=2 = 段数
    // （= ceil(节点数/K)）；关批/被拒/计划未进 GPU 为 0。
    int calls = 0;
    // 本帧 `end_batch_submit()` 次数：整帧批 = 显式关批 1 次（+ 早退兜底 1 次）；
    // 子批 = 每段一次 + 帧末一次 = 段数（提交失败帧可能少一次；兜底由析构补）。
    int submits = 0;
    // 帧内 `diagnostics::gpu_flush_count()` 的增量 = 批内被 `download_from_gpu`
    // （`flush_batch_if_active`）强制同步的次数。**目标 0**；>0 表示该帧有节点把批拆了。
    // **子批不计入本字段**：每 K 节点的 `end_batch_submit` 是计划内提交，不是「被读回
    // 强制拆批」。故 K 档与整帧批的 flushes 是同口径（fp32 office 应同为 0），
    // 两者不可用 flushes 区分 —— 区分看 `calls/submits`（1/1 vs 段数）。
    std::uint64_t flushes = 0;
};

// 帧统计（可证计数；回退/异常/分流全覆盖）
struct GpuFrameStats {
    int node_count = 0;
    int gpu_nodes = 0;                  // 结果由 GPU 产出的节点数
    int cpu_nodes = 0;                  // 实际走 CPU 路径的节点数
    int gpu_plan_fallback = 0;          // 整计划未进 GPU（=1）
    int no_gpu_entry_nodes = 0;         // 无 GPU 入口/编译期未选 dx12 ⇒ CPU
    int gpu_exception_fallback_nodes = 0;  // GPU 调用抛异常 ⇒ 该节点回退 CPU
    int gpu_fail_fallback_nodes = 0;       // GPU 调用返回 failure ⇒ 该节点回退 CPU
    int gpu_internal_cpu_nodes = 0;        // 算子内部返回 CPU 结果（自身回退，如本次无 GPU 入口）
    int single_device_calls = 0;        // 走 forward_device 的次数
    int multi_device_calls = 0;         // 走 forward_multi_device 的次数
    int weight_resident_nodes = 0;      // 权重驻留节点数（编译期一次上传）
    int fp16_nodes = 0;                 // 帧内按 fp16 存储执行的节点数
    int fp16_unsupported_nodes = 0;     // 显式拒绝 fp16 的节点数（当前无此类键 ⇒ 恒 0）
    int fp16_native_nodes = 0;          // 有 native fp16 源的节点数（conv2d/dense）
    std::uint64_t uploads = 0;          // 帧内激活上传（算子 from_cpu 自传不计）
    // 帧内**执行器层**激活下载次数。**定义不变**（真实发生的下载次数，成功才计）：
    // eager 轨道 ≡ gpu_nodes（旧台账 37/帧）；惰性轨道 = `plan.outputs` 数 +
    // 真正触发回退时物化的输入镜像数（office@640：37 → 1）。T5 台账与 bench
    // 硬门继续用它；「口径未变、数值随实现改进」在 gpu_backend.md 显式登记。
    std::uint64_t downloads = 0;
    // 与 downloads 同口径的字节数（`GpuTensor::size_bytes()`：fp16 自动减半，
    // 与 compute_context 的 diagnostics 记账同一口径）。注意**不包含**算子内部
    // 自行发起的下载（concat/elementwise_add 的 CPU 回退、复合算子子链等）——
    // 与 `downloads` 的历史口径一致，不是「全帧 D2H 总量」。
    std::uint64_t download_bytes = 0;
    // 其中「惰性按需物化」的次数（回退前为输入槽补镜像 + 帧末兜底）；eager 轨道恒 0。
    std::uint64_t lazy_mirror_downloads = 0;
    // GPU 成功但**未**物化 CPU 镜像的节点数（= 惰性轨道省掉的下载数；eager 恒 0）。
    // office@640 预期 = gpu_nodes − outputs = 37 − 1 = 36。
    int deferred_nodes = 0;
    // 回退前物化输入镜像失败（V3R1015）。该失败**没有下一档** ⇒ 整帧失败、报告不返回，
    // 故本字段只在成功帧可读（恒 0）；失败帧的实际值经
    // `GpuExecSession::last_frame_mirror_failure_nodes()` 会话侧取（修复轮：不再只剩错误串
    // 一种取证形态）。它刻意**不**混入 gpu_fail_fallback_nodes。
    int mirror_failure_nodes = 0;

    // T6 M2：命令批（每帧 begin_batch → 帧末 end_batch_submit）的取证字段。
    // 批模式关闭时三者恒 0；批模式且帧内 0 次拆批 ⇒ flushes=0、calls=1、submits=1。
    GpuBatchFrameStats batch;
};

struct GpuFrameReport {
    std::vector<Tensor> outputs;      // 按 plan.outputs 收集（GPU 结果已下载）
    std::vector<GpuNodeReport> rows;  // 与 plan.nodes 同序
    GpuFrameStats stats;
};

// ── 单帧 GPU 会话 ───────────────────────────────────────────────────────────
class GpuExecSession {
public:
    // plan 必须比会话长寿（只借用，不拷贝、不修改）。构造不抛：失败经
    // available()/error() 暴露；即使 GPU 不可用也可 run_frame（整计划 CPU，
    // gpu_plan_fallback=1），调用方按报告判定。
    explicit GpuExecSession(const ExecPlan& plan, const GpuExecOptions& opts = {});
    ~GpuExecSession();

    GpuExecSession(const GpuExecSession&) = delete;
    GpuExecSession& operator=(const GpuExecSession&) = delete;

    bool available() const noexcept;            // 是否进了 GPU 计划（DX12）
    const std::string& error() const noexcept;  // 构造期失败原因（空 = 正常）
    const std::string& device_summary() const noexcept;
    const compile::GpuDevicePlan& device_plan() const noexcept;

    // 权重驻留（bind_weights 之后调用一次）：逐节点 set_compute_device(RHI) +
    // warm_prologue_params；重复调用幂等（第二次起 0 字节）。
    mylib::result<void> upload_weights();

    // 单帧：inputs 与 plan.input_values 同序（形状由调用方保证）。
    mylib::result<GpuFrameReport> run_frame(const std::vector<Tensor>& inputs);

    // 失败帧的镜像物化失败计数（T6 M1 修复轮）。`run_frame` 失败时 `GpuFrameReport`
    // 按 result 契约不返回 ⇒ 帧内统计随局部报告一起丢弃；本出口是该计数在**失败帧**
    // 的唯一可读通道（成功帧恒为 0，与 `stats.mirror_failure_nodes` 同值）。
    // 每次 `run_frame` 入口清零，故它只描述**最近一次**帧（语义同「最后一帧的诊断」）。
    int last_frame_mirror_failure_nodes() const noexcept;

    // 本会话实际生效的下载档（构造期定死：`eager_downloads || compare_per_node ||
    // env MYLIB_V3_GPU_EAGER=1`）。给 bench/测试打印「这一跑到底是 eager 还是 lazy」，
    // 避免调用方自己重算 env 优先级而与执行器不一致。
    bool effective_eager_downloads() const noexcept;

    // T6 M2：本会话实际生效的批档（构造期定死：`batch_kernels` 被 `MYLIB_V3_GPU_BATCH`
    // 覆盖）。与 `GpuFrameStats::batch` 的区别同 eager：这里是**档位**，那里是**本帧事实**。
    bool effective_batch_kernels() const noexcept;

    // T6 M3：本会话实际生效的子批粒度（构造期定死）。0 = 未生效（批关 / K<=1 / 整帧批）；
    // K>=2 = 每 K 个节点一次 `end_batch_submit`+`begin_batch`。给 bench/测试打印
    // 「这一跑到底是整帧批还是子批」，不必自己重算 env 优先级。
    int effective_batch_chunk() const noexcept;

    // T6 M2：失败帧的批观测（`run_frame` 失败时 `GpuFrameReport` 不返回 ⇒ 统计随局部
    // 报告丢弃；本出口是**失败帧**的唯一可读通道）。成功帧恒与 `stats.batch` 同值。
    // 每次 `run_frame` 入口清零，故只描述最近一帧。
    const GpuBatchFrameStats& last_frame_batch() const noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace AI::neural_network::v3::run
