// test_config_parser.cpp - 配置解析器单元测试
// 验证 ConfigParser 的 JSON 解析和配置验证功能
//
// 测试内容：
// - 解析完整有效的 JSON 配置
// - 解析无效 JSON 字符串
// - 解析空 operators 数组
// - 解析多算子+多连接配置
// - 验证空网络名称
// - 验证无算子网络
// - 验证合法配置
// - 解析含浮点/布尔参数的配置

#include "debug/test.hpp"
#include "AI/neural_network/config/config_parser.h"

#include <string>

using namespace AI::neural_network;

// ==============================================================================
// 测试夹具
// ==============================================================================

class config_parser_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// 解析测试
// ==============================================================================

DEBUG_TEST_F(config_parser_fixture, parse_valid_json) {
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
        ],
        "loss": {
            "type": "mse"
        }
    })";

    auto result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& config = result.value();
    DEBUG_EXPECT_STREQ(config.name.c_str(), "test_network");
    DEBUG_EXPECT_STREQ(config.version.c_str(), "1.0");
    DEBUG_EXPECT_EQ(config.operators.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_STREQ(config.operators[0].type.c_str(), "conv2d");
    DEBUG_EXPECT_STREQ(config.operators[0].name.c_str(), "conv1");
    DEBUG_EXPECT_EQ(config.connections.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_STREQ(config.loss.type.c_str(), "mse");
}

DEBUG_TEST_F(config_parser_fixture, parse_invalid_json) {
    std::string json = "invalid json";
    auto result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(config_parser_fixture, parse_empty_operators_array) {
    std::string json = R"({
        "name": "empty_ops",
        "version": "1.0",
        "operators": []
    })";

    auto result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().operators.size(), static_cast<size_t>(0));
}

DEBUG_TEST_F(config_parser_fixture, parse_multiple_operators_and_connections) {
    std::string json = R"({
        "name": "multi_op",
        "version": "2.0",
        "operators": [
            {"type": "conv2d", "name": "backbone_conv1", "params": {"in_channels": 3, "out_channels": 64, "kernel_size": 3, "stride": 1, "padding": 1}},
            {"type": "relu", "name": "backbone_relu1"},
            {"type": "linear", "name": "head_fc1", "params": {"in_features": 64, "out_features": 10}}
        ],
        "connections": [
            {"from": "input", "to": "backbone_conv1"},
            {"from": "backbone_conv1", "to": "backbone_relu1"},
            {"from": "backbone_relu1", "to": "head_fc1"},
            {"from": "head_fc1", "to": "output"}
        ],
        "loss": {
            "type": "cross_entropy",
            "params": {"reduction": "mean"}
        }
    })";

    auto result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& config = result.value();
    DEBUG_EXPECT_STREQ(config.name.c_str(), "multi_op");
    DEBUG_EXPECT_STREQ(config.version.c_str(), "2.0");
    DEBUG_EXPECT_EQ(config.operators.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(config.connections.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_STREQ(config.loss.type.c_str(), "cross_entropy");
}

// ==============================================================================
// 验证测试
// ==============================================================================

DEBUG_TEST_F(config_parser_fixture, validate_empty_name) {
    NetworkConfig config;
    config.name = "";
    config.operators.push_back(OperatorConfig{"conv2d", {}, "conv1"});

    auto result = ConfigParser::validate(config);
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(config_parser_fixture, validate_no_operators) {
    NetworkConfig config;
    config.name = "test";

    auto result = ConfigParser::validate(config);
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(config_parser_fixture, validate_valid_config) {
    NetworkConfig config;
    config.name = "valid_net";
    config.operators.push_back(OperatorConfig{"conv2d", {}, "conv1"});

    auto result = ConfigParser::validate(config);
    DEBUG_EXPECT_TRUE(result.ok());
}

// ==============================================================================
// 参数类型测试
// ==============================================================================

DEBUG_TEST_F(config_parser_fixture, parse_float_and_bool_params) {
    std::string json = R"({
        "name": "typed_net",
        "version": "1.0",
        "operators": [
            {
                "type": "conv2d",
                "name": "conv1",
                "params": {
                    "in_channels": 3,
                    "out_channels": 64,
                    "kernel_size": 3,
                    "learning_rate": 0.001,
                    "use_bias": true
                }
            }
        ],
        "connections": [
            {"from": "input", "to": "conv1"}
        ]
    })";

    auto result = ConfigParser::parse_json(json);
    DEBUG_EXPECT_TRUE(result.ok());

    auto& config = result.value();
    DEBUG_EXPECT_EQ(config.operators.size(), static_cast<size_t>(1));
    // 验证参数 map 包含正确的键数量（5个参数）
    DEBUG_EXPECT_EQ(config.operators[0].params.size(), static_cast<size_t>(5));
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
