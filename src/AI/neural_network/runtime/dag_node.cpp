// dag_node.cpp - DAG节点实现
// 提供DAG执行引擎的节点抽象实现

#include "AI/neural_network/runtime/dag_node.h"

namespace AI::neural_network::runtime {

DAGNode::DAGNode() : num_subtasks_(0), weight_(1) {}

void DAGNode::set_prepare_fn(std::function<void(int)> fn) {
    prepare_fn_ = std::move(fn);
}

void DAGNode::set_subtask_fn(std::function<void(int, int)> fn) {
    subtask_fn_ = std::move(fn);
}

void DAGNode::set_num_subtasks(int num) {
    num_subtasks_ = num;
}

void DAGNode::set_weight(int weight) {
    weight_ = weight;
}

void DAGNode::add_dependency(int node_index) {
    if (node_index < 0) {
        return; // 忽略无效的负索引
    }
    dependencies_.push_back(node_index);
}

} // namespace AI::neural_network::runtime
