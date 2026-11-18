// weight_layout.h - 编译期权重重排：按算子声明布局把权重回填进 ExecPlan
//
// 方案 §6 T2 pass 2「编译期权重重排（按算子声明布局，逐位对拍）」的落点：
// 权重不进 IR（Value 无数据载荷、缓存键与权重无关），因此重排发生在
// **编译后回填阶段**——bind_weights 把参照算子（同结构、已载权重）的参数
// 张量按 plan.nodes[i].weight_axis_perm 置换后拷入 plan 算子。
//
// - v1 原生布局（OIHW 等）为恒等置换：默认路径逐字节拷贝 ⇒ 逐位对拍 memcmp==0
// - 非恒等规则必须在 CompileOptions::weight_axis_perm 中按 op_key 声明，
//   编译器本身没有硬编码的布局假设
// - 不引用 v1 图构建器：参照侧只接受（名字表, 算子表）两个平行向量（决策 14）

#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::compile {

struct WeightBindReport {
    int nodes_bound = 0;          // 按名配对成功的节点数
    std::size_t tensors_copied = 0;
    std::size_t elements_copied = 0;
    std::size_t tensors_permuted = 0;  // 非恒等轴置换的张量数
    // T9 主轮：融合 plan 的权重合成统计（v1 算子表 / checkpoint 路线）
    int folded_nodes = 0;              // 走 FusionRule::weight_fold 合成的节点数
    std::size_t fold_source_nodes = 0; // 被合成的源算子数
};

// 张量轴置换：dst 轴 d 取 src 轴 perm[d]（perm 为 src 轴的重排）。
// perm 为空 = 恒等（返回拷贝）；rank 不匹配 / 非置换 ⇒ 确定性错误。
mylib::result<Tensor> transpose_axes(const Tensor& src,
                                     const std::vector<int>& perm);

// 把 src_ops 中与 plan 节点同名的算子参数回填进 plan.operators。
// 规则：名字缺失 / 参数个数不等 / 参数形状不兼容 ⇒ 失败（前缀 V3W<code>），
// 不做任何静默跳过。成功后 plan 算子即可前向。
//
// T9 主轮：`reg` 非空且 `plan.fusions` 非空时，融合节点在 v1 算子表里没有一颗
// 「融合后」的同名算子权重——此时按 plan.fusions 的溯源取 conv/bn/silu 三源算子
// 的权重与 running 统计，调注册表 FusionRule::weight_fold 合成后再逐槽回填
// （合成公式只在注册表里；本函数零权重算术）。此时**不要求源算子数与计划节点数
// 相等**（37 源 vs 23 融合是正常形态）。失败给确定性码：V3W1001（缺源算子，
// 报文含完整清单）/ V3W1002 / V3W1003 / V3W1005（缺注册表 / 规则无 weight_fold /
// 合成拒绝）。
mylib::result<WeightBindReport> bind_weights(
    ExecPlan& plan,
    const std::vector<std::string>& src_names,
    const std::vector<std::shared_ptr<OperatorBase>>& src_ops,
    const registry::Registry* reg = nullptr);

}  // namespace AI::neural_network::v3::compile
