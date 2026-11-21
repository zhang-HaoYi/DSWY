// gpu_device_plan.h - V3 后端计划（plan 节点后端字段 → 运行期 GPU 路由）
//
// 方案 T10 §4 / §6 T10.3（docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md）：
// - **后端字段进 plan、不进 hash**：`PlanNode::backend`（"cpu"/"dx12"）由注册表能力
//   `OperatorDesc::gpu_backends` + 成本模型在编译期定；与 `block_kernel_kind` 同款
//   先例（不入 canonical_json / plan_hash，G7 台账逐字节不变）。
// - 本文件只做「后端计划」：把编译期声明（plan.nodes[i].backend）与运行期事实
//   （算子是否有 GPU 入口、设备是否真是 DX12、节点输入数）落成逐节点路由表。
//   不含执行逻辑、不改 plan、不碰权重。
// - **不允许** GL 冒充 GPU 计划：`compute_context` 在 DX12 不可用时会回退 GL
//   （RHI 候选链语义），T10 只认 `backend == directx12`；否则整计划走 CPU
//   （`gpu_plan_fallback`）。理由见 gpu_backend.md §3.3。
// - GPU 槽编号 = `plan.memory` 槽号（不引入第二套编号）；本计划只按节点给路由，
//   槽位由执行器按 `slot_of_value_` 映射，故这里不复制槽表。

#pragma once

#include <string>
#include <vector>

#include "AI/neural_network/v3/compile/exec_plan.h"

namespace AI::neural_network::v3::compile {

// 逐节点 GPU 路由（编译期后端 + 运行期入口能力）
struct GpuRoute {
    int node = -1;              // plan.nodes 下标
    std::string name;           // 节点名
    std::string op_key;         // 注册表算子键
    std::string plan_backend;   // PlanNode::backend（编译期，不入 hash）
    std::string exec_backend;   // 运行期实际后端："dx12" | "cpu"
    int arity = 0;              // 节点输入数（= plan 输入端口数）
    bool multi_entry = false;   // 多输入 ⇒ 只有 forward_multi_device 入口
    bool gpu_entry = false;     // 算子有 GPU 入口（GpuOperator 且 supports_gpu）
    std::string reason;         // exec_backend=="cpu" 时的确定性原因
};

// 后端计划（只读快照：执行器按它路由，不反写）
struct GpuDevicePlan {
    bool available = false;       // 是否可进 GPU 计划（DX12 且算子有 GPU 入口）
    std::string backend;          // "directx12" / "none"
    std::string device_summary;   // 设备自证一行（adapter/feature_level/fp16/queue）
    std::vector<GpuRoute> routes; // 与 plan.nodes 同序
    int gpu_nodes = 0;            // exec_backend=="dx12" 的节点数
    int cpu_nodes = 0;            // exec_backend=="cpu" 的节点数
    int multi_nodes = 0;          // arity>1 的节点数（需 multi_device 入口）
    std::string describe() const;
};

// 算子是否具备 GPU 入口：多继承 GpuOperator 且 supports_gpu()。
bool node_has_gpu_entry(const OperatorBase& op) noexcept;

// 由 plan 构造后端计划（消费 plan 的只读字段 + compute_context 的设备事实）。
GpuDevicePlan build_gpu_device_plan(const ExecPlan& plan);

}  // namespace AI::neural_network::v3::compile
