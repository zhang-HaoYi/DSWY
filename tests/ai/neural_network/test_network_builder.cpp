// test_network_builder.cpp - 网络构建器单元测试
// 验证 NetworkBuilder 从 JSON 构建网络的功能
//
// 测试内容：
// - 从有效 JSON 构建网络（名称/版本/算子数量）
// - 无效配置（空名称）应构建失败
// - 无算子配置应构建失败

#include "debug/test.hpp"
#include "AI/neural_network/builder/network_builder.h"

#include <string>
#include <memory>

using namespace AI::neural_network;

// ==============================================================================
// 测试夹具
// ==============================================================================

class network_builder_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// BuildFromJson：有效 JSON 构建网络
// ==============================================================================

DEBUG_TEST_F(network_builder_fixture, build_from_json) {
    std::string json = R"({
        "name": "test_network",
        "version": "1.0",
        "operators": [
            {
                "type": "conv2d",
                "name": "conv1",
                "params": {
                    "in_channels": 3,
                    "out_channels": 64,
                    "kernel_size": 3
                }
            }
        ],
        "connections": [
            {"from": "input", "to": "conv1"}
        ]
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->name().c_str(), "test_network");
    DEBUG_EXPECT_STREQ(result.value()->version().c_str(), "1.0");
    DEBUG_EXPECT_EQ(result.value()->operator_count(), static_cast<size_t>(1));
}

// ==============================================================================
// BuildFromJson：空名称应失败
// ==============================================================================

DEBUG_TEST_F(network_builder_fixture, validate_invalid_config) {
    std::string json = R"({
        "name": "",
        "operators": []
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ==============================================================================
// BuildFromJson：无算子应失败
// ==============================================================================

DEBUG_TEST_F(network_builder_fixture, no_operators_should_fail) {
    std::string json = R"({
        "name": "empty_network",
        "version": "1.0"
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ==============================================================================
// BuildFromJson：多个算子
// ==============================================================================

DEBUG_TEST_F(network_builder_fixture, multiple_operators) {
    std::string json = R"({
        "name": "multi_net",
        "version": "2.0",
        "operators": [
            {"type": "conv2d", "name": "conv1"},
            {"type": "relu", "name": "act1"},
            {"type": "dense", "name": "fc1"}
        ]
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->name().c_str(), "multi_net");
    DEBUG_EXPECT_STREQ(result.value()->version().c_str(), "2.0");
    DEBUG_EXPECT_EQ(result.value()->operator_count(), static_cast<size_t>(3));
}

// ==============================================================================
// BuildFromJson：带损失函数
// ==============================================================================

DEBUG_TEST_F(network_builder_fixture, with_loss_function) {
    std::string json = R"({
        "name": "loss_net",
        "version": "1.0",
        "operators": [
            {"type": "dense", "name": "fc1"}
        ],
        "loss": {
            "type": "mse",
            "params": {
                "reduction": "mean"
            }
        }
    })";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_TRUE(result.ok());
}

// ==============================================================================
// BuildFromJson：无效 JSON 字符串
// ==============================================================================

DEBUG_TEST_F(network_builder_fixture, invalid_json_should_fail) {
    std::string json = "this is not json {{{";

    auto result = builder::NetworkBuilder::from_json(json);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
