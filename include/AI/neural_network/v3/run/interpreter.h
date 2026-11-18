// interpreter.h - V3 参考解释器：只消费 ExecPlan，顺序执行
//
// 方案 §6 T2 / C4 执行同源：
// - 唯一输入是 const ExecPlan&（plan 只读，执行期零图变换，C5）
// - 节点序 / 取入端口序 / 输出收集序全部来自 plan，运行期不排序、不决策
// - 复用 v1/v2 算子数值内核（plan.operators 实例），顺序执行保语义：
//   单输入 forward、多输入 forward_multi（基类缺省 = forward(inputs[0])，
//   与 V1 对非 detect/concat 多输入算子的 else 分支逐字等价）
// - 不引用 v1 图构建器 / 算子内调度器（C4/C5 红线）；执行期无外部模型格式解析
//
// 并发契约（与 V1 同）：单解释器实例不支持并发 forward（每帧自带值槽，
// 但算子实例有前向缓存）；多帧由 T4 执行器以多实例/帧槽承接。

#pragma once

#include <vector>

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::run {

class Interpreter {
public:
    // plan 必须比本解释器长寿（只借用，不拷贝、不修改）
    explicit Interpreter(const ExecPlan& plan) : plan_(plan) {}

    Interpreter(const Interpreter&) = delete;
    Interpreter& operator=(const Interpreter&) = delete;

    // 顺序执行 plan：inputs[i] 写入 plan.input_values[i] 对应值槽，
    // 按 nodes 序逐节点前向，按 plan.outputs 收集输出。
    // 失败给确定性错误（前缀 V3R<code> + 节点/端口名）。
    mylib::result<std::vector<Tensor>> forward(const std::vector<Tensor>& inputs);

    const ExecPlan& plan() const noexcept { return plan_; }

private:
    const ExecPlan& plan_;
};

}  // namespace AI::neural_network::v3::run
