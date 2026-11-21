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
// - **回退 vs 全 CPU 位级**：回退节点走的就是现 CPU 路径 ⇒ 与「全 CPU」逐字节一致
//   （gpu_backend.md §5）。`compare_per_node` 打开时同一帧再跑一遍纯 CPU 参考，
//   逐节点打印 `max_abs/max_ulp/ulp@5e-2/max_rel`（容差门口径见 gpu_backend.md §4）。
// - **fp16 两轨显式钉住**：`GpuExecOptions::fp16_track` = "A"（`rhi::fp16_legacy_fp32
//   = true`，fp32 算 + fp16 存）/"B"（`rhi::g_dx12_native_fp16_avail_override = 1`）；
//   `conv_bn_silu` 显式走 fp32（无 native/存储变体）并计数，其余键按覆盖矩阵计数。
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

// 帧统计（可证计数；回退/异常/分流全覆盖）
struct GpuFrameStats {
    int node_count = 0;
    int gpu_nodes = 0;                  // 结果由 GPU 产出的节点数
    int cpu_nodes = 0;                  // 实际走 CPU 路径的节点数
    int gpu_plan_fallback = 0;          // 整计划未进 GPU（=1）
    int no_gpu_entry_nodes = 0;         // 无 GPU 入口/编译期未选 dx12 ⇒ CPU
    int gpu_exception_fallback_nodes = 0;  // GPU 调用抛异常 ⇒ 该节点回退 CPU
    int gpu_fail_fallback_nodes = 0;       // GPU 调用返回 failure ⇒ 该节点回退 CPU
    int gpu_internal_cpu_nodes = 0;        // 算子内部返回 CPU 结果（自身回退，如 cbs 拒绝 fp16）
    int single_device_calls = 0;        // 走 forward_device 的次数
    int multi_device_calls = 0;         // 走 forward_multi_device 的次数
    int weight_resident_nodes = 0;      // 权重驻留节点数（编译期一次上传）
    int fp16_nodes = 0;                 // 帧内按 fp16 存储执行的节点数
    int fp16_unsupported_nodes = 0;     // 显式拒绝 fp16 的节点数（conv_bn_silu）
    int fp16_native_nodes = 0;          // 有 native fp16 源的节点数（conv2d/dense）
    std::uint64_t uploads = 0;          // 帧内激活上传（算子 from_cpu 自传不计）
    std::uint64_t downloads = 0;        // 帧内激活下载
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

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace AI::neural_network::v3::run
