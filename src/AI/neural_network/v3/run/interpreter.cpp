// interpreter.cpp - V3 参考解释器实现（只消费 ExecPlan，顺序执行）
//
// 执行语义（与 V1 execute_dag_forward_ 逐条对应，保证位级一致）：
// - 输入：inputs[i] → plan.input_values[i]（lowering 保证该序 = V1 源序）
// - 取入：按 Node::inputs 的 map 字典序（端口零填充 ⇒ = V1 的
//   input_index 升序、-1 稳定排后）
// - 单输入 forward；多输入 forward_multi —— DetectHead/Concat override，
//   其余算子基类缺省 = forward(inputs[0])，与 V1 的 else 分支逐字等价
// - 输出：按 plan.outputs 收集（lowering 已镜像 forward_dag 的 detect/叶规则）
//
// 红线（C4/C5）：不引用 v1 图构建器 / 算子内调度器；执行期无外部模型格式解析
// 解析；plan 只读（const ExecPlan&），执行期零图变换。

#include "AI/neural_network/v3/run/interpreter.h"

#include <map>
#include <sstream>

namespace AI::neural_network::v3::run {

mylib::result<std::vector<Tensor>> Interpreter::forward(
    const std::vector<Tensor>& inputs) {
    if (inputs.size() != plan_.input_values.size()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "V3R1001 输入数 " + std::to_string(inputs.size()) + " 与计划输入数 " +
                std::to_string(plan_.input_values.size()) + " 不匹配");
    }
    if (plan_.operators.size() != plan_.nodes.size()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::internal_error,
            "V3R1005 计划算子数与节点数不等");
    }

    // 每帧独立值槽（不跨帧共享；plan 不被修改）
    std::map<std::string, Tensor> slots;
    for (size_t i = 0; i < inputs.size(); ++i) {
        slots[plan_.input_values[i]] = inputs[i];
    }

    for (size_t ni = 0; ni < plan_.nodes.size(); ++ni) {
        const PlanNode& n = plan_.nodes[ni];
        const auto& op = plan_.operators[ni];

        std::vector<Tensor> in;
        in.reserve(n.inputs.size());
        for (const auto& [port, vname] : n.inputs) {  // map 字典序 = 执行取入序
            (void)port;
            auto it = slots.find(vname);
            if (it == slots.end()) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 节点 " + n.name + " 的输入值未就绪: " + vname);
            }
            in.push_back(it->second);
        }
        if (in.empty()) {
            return mylib::result<std::vector<Tensor>>::failure(
                mylib::error_code::invalid_argument,
                "V3R1002 节点 " + n.name + " 无输入");
        }

        mylib::result<Tensor> fwd = mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "V3R1003 未执行");
        if (in.size() == 1) {
            fwd = op->forward(in[0]);
        } else {
            fwd = op->forward_multi(in);
        }
        if (!fwd.ok()) {
            return mylib::result<std::vector<Tensor>>::failure(
                fwd.error(),
                "V3R1003 节点 [" + n.name + "] forward 失败: " + fwd.message());
        }
        // T2 契约：每节点恰一个输出端口（后置校验已保证）
        slots[n.outputs.begin()->second] = std::move(fwd).value();
    }

    std::vector<Tensor> outputs;
    outputs.reserve(plan_.outputs.size());
    for (const auto& o : plan_.outputs) {
        auto it = slots.find(o);
        if (it == slots.end()) {
            return mylib::result<std::vector<Tensor>>::failure(
                mylib::error_code::invalid_argument,
                "V3R1004 输出值缺失: " + o);
        }
        outputs.push_back(it->second);
    }
    return mylib::result<std::vector<Tensor>>::success(std::move(outputs));
}

}  // namespace AI::neural_network::v3::run
