// weight_bind.h - 前端权重包 → ExecPlan 算子（T3）
//
// 与 T2 的 compile::bind_weights 的分工：
// - bind_weights：参照侧是「已载权重的同结构算子表」（v1 DAG / CheckpointIO），
//   按算子名配对，供 JSON 前端 + checkpoint 路径使用；
// - bind_frontend_weights：参照侧是前端产出的 WeightBundle（ONNX 识别权重，
//   库内布局，与 parameters() 同序），同样按 canonical 节点名配对（不按下标）。
//
// 优先级（T2 前置裁定，compile.cpp / weight_layout.cpp 注释同源）：
//   IR 参数槽注入（compile 的 V3C1018 段）先发生；bind_weights /
//   bind_frontend_weights 后发生并**覆盖** running 统计。IR 只声明结构参数时
//   （本前端口径）由权重包提供真实统计，不会被缺省 0/1 覆盖。
//
// 错误码：沿用回填族 V3W1001（缺同名节点/算子为空）、V3W1002（参数个数不等）、
// V3W1003（张量形状/元素数不符、BN running 统计长度不符）、V3W1004（轴置换非法）。
// T9 前置 D 新增：V3W1005（融合权重合成失败：缺注册表/规则无 weight_fold/合成拒绝）。

#pragma once

#include <cstddef>

#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::frontend {

struct FrontendBindReport {
    int nodes_bound = 0;               // 按 canonical 名配对成功的计划节点数
    std::size_t tensors_copied = 0;    // parameters() 槽拷贝数
    std::size_t elements_copied = 0;   // 拷贝的 float 元素数
    std::size_t tensors_permuted = 0;  // 非恒等轴置换数
    std::size_t bn_running_sets = 0;   // BN running 统计回填个数（递归树口径）
    // T9 前置 D：融合节点权重合成统计
    int folded_nodes = 0;              // 走 FusionRule::weight_fold 折叠的节点数
    std::size_t fold_source_nodes = 0; // 被折叠消费的源权重节点数（权重包节点口径）
};

// 把 WeightBundle 的权重按计划节点名回填进 plan.operators；BN running 统计
// （复合算子递归树内每个 BN）单独回填。规则缺失/形状不符一律确定性失败。
//
// T9 前置 D：当 plan.fusions 非空（编译时 enable_fusion=true）时，融合后的计划节点
// 在权重包里没有一组现成权重——按 plan.fusions 的溯源取各源节点的权重，
// 调注册表 FusionRule::weight_fold 合成融合节点的一组权重后再逐槽回填。
// 此时权重包与计划节点数**不再要求相等**（37 源节点 vs 23 融合节点是正常形态），
// 但每个融合节点的每个源节点都必须能在权重包里按 canonical 名找到。
// reg 为 nullptr 且存在融合节点 ⇒ V3W1005 确定性拒绝（不静默跳过合成）。
mylib::result<FrontendBindReport> bind_frontend_weights(
    ExecPlan& plan, const WeightBundle& bundle,
    const registry::Registry* reg = nullptr);

}  // namespace AI::neural_network::v3::frontend
