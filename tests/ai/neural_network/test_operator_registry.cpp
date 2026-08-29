// test_operator_registry.cpp - 算子注册表单元测试
// 验证 OperatorRegistry 基于 TypeRegistry 的注册/创建/查询功能
//
// 测试内容：
// - 注册算子工厂并按类型名创建实例
// - 查询已注册类型列表
// - 创建未注册类型返回错误
// - 重复注册返回 already_exists 错误

#include "debug/test.hpp"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"

#include <algorithm>
#include <string>
#include <memory>
#include <vector>
#include <random>

using namespace AI::neural_network;

// ==============================================================================
// 测试用 Mock 算子
// ==============================================================================

class TestOperator : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        return mylib::result<Tensor>::success(input);
    }

    mylib::result<Tensor> backward(const Tensor& grad) override {
        return mylib::result<Tensor>::success(grad);
    }

    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> empty;
        return empty;
    }

    std::string type() const override { return "test"; }

    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }

    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }
};

// 第二种测试算子，用于多类型注册测试
class TestOperator2 : public OperatorBase {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        return mylib::result<Tensor>::success(input);
    }

    mylib::result<Tensor> backward(const Tensor& grad) override {
        return mylib::result<Tensor>::success(grad);
    }

    const std::vector<Parameter*>& parameters() override {
        static std::vector<Parameter*> empty;
        return empty;
    }

    std::string type() const override { return "test2"; }
    size_t param_count() const override { return 42; }

    mylib::result<void> init_params(std::mt19937& /*rng*/) override {
        return mylib::result<void>::success();
    }

    mylib::result<std::string> serialize() const override {
        return mylib::result<std::string>::success("{}");
    }
    mylib::result<void> deserialize(const std::string& /*data*/) override {
        return mylib::result<void>::success();
    }
};

// ==============================================================================
// 测试夹具
// ==============================================================================

class operator_registry_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 每个测试前清空注册表，避免测试间干扰
        registry::OperatorRegistry::get_registry().clear();
    }

    void tear_down() override {}
};

// ==============================================================================
// 注册与创建测试
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, register_and_create) {
    // 注册算子
    auto register_result = registry::OperatorRegistry::register_operator("test",
        []() { return std::make_unique<TestOperator>(); });
    DEBUG_EXPECT_TRUE(register_result.ok());

    // 检查是否已注册
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("test"));

    // 创建算子
    auto create_result = registry::OperatorRegistry::create("test");
    DEBUG_EXPECT_TRUE(create_result.ok());
    DEBUG_EXPECT_STREQ(create_result.value()->type().c_str(), "test");
}

// ==============================================================================
// 查询已注册类型
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, get_registered_types) {
    // 注册两个算子
    registry::OperatorRegistry::register_operator("test",
        []() { return std::make_unique<TestOperator>(); });
    registry::OperatorRegistry::register_operator("test2",
        []() { return std::make_unique<TestOperator2>(); });

    auto types = registry::OperatorRegistry::registered_types();
    DEBUG_EXPECT_TRUE(types.size() >= 2);

    // 检查两种类型都在列表中
    auto it1 = std::find(types.begin(), types.end(), "test");
    auto it2 = std::find(types.begin(), types.end(), "test2");
    DEBUG_EXPECT_TRUE(it1 != types.end());
    DEBUG_EXPECT_TRUE(it2 != types.end());
}

// ==============================================================================
// 创建未注册类型
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, create_unregistered) {
    auto result = registry::OperatorRegistry::create("unregistered");
    DEBUG_EXPECT_TRUE(!result.ok());
}

// ==============================================================================
// 重复注册
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, duplicate_register) {
    // 首次注册
    auto r1 = registry::OperatorRegistry::register_operator("test",
        []() { return std::make_unique<TestOperator>(); });
    DEBUG_EXPECT_TRUE(r1.ok());

    // 重复注册应返回 already_exists
    auto r2 = registry::OperatorRegistry::register_operator("test",
        []() { return std::make_unique<TestOperator>(); });
    DEBUG_EXPECT_TRUE(!r2.ok());
    DEBUG_EXPECT_TRUE(r2.error() == mylib::error_code::already_exists);
}

// ==============================================================================
// is_registered 查询
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, is_registered_checks) {
    DEBUG_EXPECT_TRUE(!registry::OperatorRegistry::is_registered("test"));

    registry::OperatorRegistry::register_operator("test",
        []() { return std::make_unique<TestOperator>(); });
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("test"));
    DEBUG_EXPECT_TRUE(!registry::OperatorRegistry::is_registered("other"));
}

// ==============================================================================
// 创建的实例独立性（每次创建返回独立实例）
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, create_returns_unique_instances) {
    registry::OperatorRegistry::register_operator("test",
        []() { return std::make_unique<TestOperator>(); });

    auto r1 = registry::OperatorRegistry::create("test");
    auto r2 = registry::OperatorRegistry::create("test");
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_TRUE(r2.ok());

    // 两次创建返回不同指针
    DEBUG_EXPECT_TRUE(r1.value().get() != r2.value().get());
}

// ==============================================================================
// 注册表初始状态为空
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, initial_state_empty) {
    // set_up 已清空注册表
    auto types = registry::OperatorRegistry::registered_types();
    DEBUG_EXPECT_TRUE(types.empty());
}

// ==============================================================================
// param_count 通过创建的实例验证
// ==============================================================================

DEBUG_TEST_F(operator_registry_fixture, created_operator_preserves_behavior) {
    registry::OperatorRegistry::register_operator("test2",
        []() { return std::make_unique<TestOperator2>(); });

    auto result = registry::OperatorRegistry::create("test2");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value()->param_count(), static_cast<size_t>(42));
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
