// test_dag_builder.cpp - DAG构建器单元测试
// 验证 DAGBuilder 从 NetworkConfig 构建可执行 DAG 的正确性
//
// 测试内容：
// 1. 简单线性链 Conv→BN→ReLU 构建 DAG
// 2. 多输入 Concat 的 DAG 构建
// 3. 环检测

#include "debug/test.hpp"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/runtime/tensor_router.h"
#include "AI/neural_network/runtime/runtime_scheduler.h"

// 引入所有算子头文件，确保静态注册表初始化（链接器会拉入这些翻译单元）
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

#include <memory>

using namespace AI::neural_network;

// ==============================================================================
// 测试夹具
// ==============================================================================

class dag_builder_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// 强制链接器拉入算子翻译单元，确保静态注册表初始化
// （silu 等算子通过静态初始化注册，如果不引用其符号，链接器不会拉入对应的 .o）
[[maybe_unused]] static void* force_operator_registration = []() {
    operators::Conv2dOperator c; (void)c;
    operators::BatchNormOperator b; (void)b;
    operators::SiluOperator s; (void)s;
    operators::ConcatOperator cc; (void)cc;
    operators::UpsampleOperator u; (void)u;
    return nullptr;
}();

// ==============================================================================
// 辅助函数：构建线性链配置 Conv→BN→ReLU
// ==============================================================================

static NetworkConfig make_linear_chain_config() {
    NetworkConfig config;
    config.name = "linear_chain";
    config.version = "1.0";

    // 算子列表
    config.operators = {
        {"conv2d",    {{"in_channels", 3}, {"out_channels", 16}, {"kernel_size", 3}, {"stride", 1}, {"padding", 1}}, "conv1"},
        {"batch_norm", {{"num_features", 16}}, "bn1"},
        {"silu",      {}, "relu1"}
    };

    // 连接：conv1 → bn1 → relu1
    config.connections = {
        {"conv1", "bn1"},
        {"bn1",   "relu1"}
    };

    return config;
}

// ==============================================================================
// 辅助函数：构建多输入 Concat 配置
// ==============================================================================

static NetworkConfig make_concat_config() {
    NetworkConfig config;
    config.name = "concat_test";
    config.version = "1.0";

    // 算子列表：两个 conv → concat
    config.operators = {
        {"conv2d", {{"in_channels", 3}, {"out_channels", 8}, {"kernel_size", 3}, {"stride", 1}, {"padding", 1}}, "conv_a"},
        {"conv2d", {{"in_channels", 3}, {"out_channels", 8}, {"kernel_size", 3}, {"stride", 1}, {"padding", 1}}, "conv_b"},
        {"concat", {{"dim", 1}}, "concat1"}
    };

    // 连接：conv_a → concat1 (input_index=0), conv_b → concat1 (input_index=1)
    config.connections = {
        {"conv_a", "concat1", 0},
        {"conv_b", "concat1", 1}
    };

    return config;
}

// ==============================================================================
// 辅助函数：构建带环配置
// ==============================================================================

static NetworkConfig make_cycle_config() {
    NetworkConfig config;
    config.name = "cycle_test";
    config.version = "1.0";

    config.operators = {
        {"silu", {}, "node_a"},
        {"silu", {}, "node_b"},
        {"silu", {}, "node_c"}
    };

    // 构成环：a → b → c → a
    config.connections = {
        {"node_a", "node_b"},
        {"node_b", "node_c"},
        {"node_c", "node_a"}
    };

    return config;
}

// ==============================================================================
// 测试 1：简单线性链 Conv→BN→ReLU 构建 DAG
// ==============================================================================

DEBUG_TEST_F(dag_builder_fixture, linear_chain_topological_sort) {
    auto config = make_linear_chain_config();

    // 测试拓扑排序
    auto sorted = runtime::DAGBuilder::topological_sort(config.operators, config.connections);
    DEBUG_EXPECT_TRUE(sorted.ok());
    DEBUG_EXPECT_EQ(sorted.value().size(), static_cast<size_t>(3));

    // 验证排序顺序：conv1 在 bn1 之前，bn1 在 relu1 之前
    int conv_idx = -1, bn_idx = -1, relu_idx = -1;
    for (int i = 0; i < static_cast<int>(sorted.value().size()); ++i) {
        if (sorted.value()[i] == "conv1") conv_idx = i;
        if (sorted.value()[i] == "bn1") bn_idx = i;
        if (sorted.value()[i] == "relu1") relu_idx = i;
    }
    DEBUG_EXPECT_TRUE(conv_idx >= 0);
    DEBUG_EXPECT_TRUE(bn_idx >= 0);
    DEBUG_EXPECT_TRUE(relu_idx >= 0);
    DEBUG_EXPECT_TRUE(conv_idx < bn_idx);
    DEBUG_EXPECT_TRUE(bn_idx < relu_idx);
}

DEBUG_TEST_F(dag_builder_fixture, linear_chain_build) {
    auto config = make_linear_chain_config();

    auto result = runtime::DAGBuilder::build(config);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& dag = result.value();
    DEBUG_EXPECT_TRUE(dag != nullptr);

    // 验证算子数量
    DEBUG_EXPECT_EQ(dag->operators.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(dag->operator_names.size(), static_cast<size_t>(3));

    // 验证算子名称顺序
    DEBUG_EXPECT_TRUE(dag->operator_names[0] == "conv1");
    DEBUG_EXPECT_TRUE(dag->operator_names[1] == "bn1");
    DEBUG_EXPECT_TRUE(dag->operator_names[2] == "relu1");

    // 验证调度器已初始化
    DEBUG_EXPECT_TRUE(dag->scheduler != nullptr);
    DEBUG_EXPECT_TRUE(dag->scheduler->is_initialized());

    // 验证调度器节点数
    DEBUG_EXPECT_EQ(dag->scheduler->node_count(), static_cast<size_t>(3));

    // 验证节点依赖关系
    // conv1 无依赖，bn1 依赖 conv1，relu1 依赖 bn1
    auto node0 = dag->scheduler->node(0);
    auto node1 = dag->scheduler->node(1);
    auto node2 = dag->scheduler->node(2);
    DEBUG_EXPECT_TRUE(node0 != nullptr);
    DEBUG_EXPECT_TRUE(node1 != nullptr);
    DEBUG_EXPECT_TRUE(node2 != nullptr);

    DEBUG_EXPECT_EQ(node0->dependencies().size(), static_cast<size_t>(0));  // conv1: 无依赖
    DEBUG_EXPECT_EQ(node1->dependencies().size(), static_cast<size_t>(1));  // bn1: 依赖 conv1
    DEBUG_EXPECT_EQ(node2->dependencies().size(), static_cast<size_t>(1));  // relu1: 依赖 bn1
    DEBUG_EXPECT_EQ(node1->dependencies()[0], 0);  // bn1 → conv1 (index 0)
    DEBUG_EXPECT_EQ(node2->dependencies()[0], 1);  // relu1 → bn1 (index 1)

    // 验证 prepare_fn 已设置
    DEBUG_EXPECT_TRUE(node0->prepare_fn() != nullptr);
    DEBUG_EXPECT_TRUE(node1->prepare_fn() != nullptr);
    DEBUG_EXPECT_TRUE(node2->prepare_fn() != nullptr);
}

// ==============================================================================
// 测试 2：多输入 Concat 的 DAG 构建
// ==============================================================================

DEBUG_TEST_F(dag_builder_fixture, concat_topological_sort) {
    auto config = make_concat_config();

    auto sorted = runtime::DAGBuilder::topological_sort(config.operators, config.connections);
    DEBUG_EXPECT_TRUE(sorted.ok());
    DEBUG_EXPECT_EQ(sorted.value().size(), static_cast<size_t>(3));

    // 验证两个 conv 在 concat 之前
    int concat_idx = -1;
    int conv_a_idx = -1, conv_b_idx = -1;
    for (int i = 0; i < static_cast<int>(sorted.value().size()); ++i) {
        if (sorted.value()[i] == "concat1") concat_idx = i;
        if (sorted.value()[i] == "conv_a") conv_a_idx = i;
        if (sorted.value()[i] == "conv_b") conv_b_idx = i;
    }
    DEBUG_EXPECT_TRUE(concat_idx >= 0);
    DEBUG_EXPECT_TRUE(conv_a_idx < concat_idx);
    DEBUG_EXPECT_TRUE(conv_b_idx < concat_idx);
}

DEBUG_TEST_F(dag_builder_fixture, concat_build) {
    auto config = make_concat_config();

    auto result = runtime::DAGBuilder::build(config);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& dag = result.value();
    DEBUG_EXPECT_TRUE(dag != nullptr);

    // 验证算子数量
    DEBUG_EXPECT_EQ(dag->operators.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(dag->operator_names.size(), static_cast<size_t>(3));

    // 验证调度器
    DEBUG_EXPECT_TRUE(dag->scheduler != nullptr);
    DEBUG_EXPECT_TRUE(dag->scheduler->is_initialized());
    DEBUG_EXPECT_EQ(dag->scheduler->node_count(), static_cast<size_t>(3));

    // 找到 concat 节点（在拓扑排序中排最后）
    int concat_pos = -1;
    for (int i = 0; i < static_cast<int>(dag->operator_names.size()); ++i) {
        if (dag->operator_names[i] == "concat1") {
            concat_pos = i;
            break;
        }
    }
    DEBUG_EXPECT_TRUE(concat_pos >= 0);

    auto concat_node = dag->scheduler->node(concat_pos);
    DEBUG_EXPECT_TRUE(concat_node != nullptr);

    // concat 应该有两个依赖（conv_a 和 conv_b）
    DEBUG_EXPECT_EQ(concat_node->dependencies().size(), static_cast<size_t>(2));

    // 验证 prepare_fn 已设置
    DEBUG_EXPECT_TRUE(concat_node->prepare_fn() != nullptr);
}

// ==============================================================================
// 测试 3：环检测
// ==============================================================================

DEBUG_TEST_F(dag_builder_fixture, cycle_detection) {
    auto config = make_cycle_config();

    auto sorted = runtime::DAGBuilder::topological_sort(config.operators, config.connections);
    DEBUG_EXPECT_FALSE(sorted.ok());
    // 应该检测到环并返回错误
    DEBUG_EXPECT_TRUE(sorted.error() == mylib::error_code::invalid_argument);
}

DEBUG_TEST_F(dag_builder_fixture, cycle_detection_build) {
    auto config = make_cycle_config();

    auto result = runtime::DAGBuilder::build(config);
    // build 应该失败（拓扑排序失败）
    DEBUG_EXPECT_FALSE(result.ok());
}

// ==============================================================================
// 测试 4：空配置
// ==============================================================================

DEBUG_TEST_F(dag_builder_fixture, empty_config) {
    NetworkConfig config;
    config.name = "empty";
    config.version = "1.0";
    // 无算子、无连接

    auto result = runtime::DAGBuilder::build(config);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& dag = result.value();
    DEBUG_EXPECT_TRUE(dag != nullptr);
    DEBUG_EXPECT_EQ(dag->operators.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(dag->operator_names.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(dag->scheduler != nullptr);
    DEBUG_EXPECT_TRUE(dag->scheduler->is_initialized());
    DEBUG_EXPECT_EQ(dag->scheduler->node_count(), static_cast<size_t>(0));
}

// ==============================================================================
// 测试 5：get_dependencies 辅助函数
// ==============================================================================

DEBUG_TEST_F(dag_builder_fixture, get_dependencies_single) {
    std::vector<Connection> connections = {
        {"conv1", "bn1"},
        {"bn1", "relu1"}
    };

    auto deps = runtime::DAGBuilder::get_dependencies("bn1", connections);
    DEBUG_EXPECT_EQ(deps.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_TRUE(deps[0] == "conv1");
}

DEBUG_TEST_F(dag_builder_fixture, get_dependencies_multi) {
    std::vector<Connection> connections = {
        {"conv_a", "concat1", 0},
        {"conv_b", "concat1", 1},
        {"conv_a", "bn1"}
    };

    auto deps = runtime::DAGBuilder::get_dependencies("concat1", connections);
    DEBUG_EXPECT_EQ(deps.size(), static_cast<size_t>(2));
    // input_index=0 的排在前面
    DEBUG_EXPECT_TRUE(deps[0] == "conv_a");
    DEBUG_EXPECT_TRUE(deps[1] == "conv_b");
}

DEBUG_TEST_F(dag_builder_fixture, get_dependencies_none) {
    std::vector<Connection> connections = {
        {"conv1", "bn1"}
    };

    auto deps = runtime::DAGBuilder::get_dependencies("conv1", connections);
    DEBUG_EXPECT_EQ(deps.size(), static_cast<size_t>(0));
}

// ==============================================================================
// 测试 6：build_adjacency 辅助函数
// ==============================================================================

DEBUG_TEST_F(dag_builder_fixture, build_adjacency) {
    std::vector<Connection> connections = {
        {"a", "b"},
        {"b", "c"},
        {"a", "c"}
    };

    auto adj = runtime::DAGBuilder::build_adjacency(connections);
    // a -> [b, c]
    DEBUG_EXPECT_TRUE(adj.count("a") == 1);
    DEBUG_EXPECT_EQ(adj["a"].size(), static_cast<size_t>(2));
    // b -> [c]
    DEBUG_EXPECT_TRUE(adj.count("b") == 1);
    DEBUG_EXPECT_EQ(adj["b"].size(), static_cast<size_t>(1));
    // c 无出边
    DEBUG_EXPECT_TRUE(adj.count("c") == 0);
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
