// test_loss_registry.cpp - 损失函数注册表单元测试
// 验证 LossRegistry 的注册、创建、查询功能
//
// 测试内容：
// - 注册损失函数并创建实例
// - 查询已注册类型
// - 创建未注册类型返回错误
// - 多类型注册与查询
// - 重复注册处理

#include "debug/test.hpp"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/core/loss.h"

#include <string>
#include <memory>
#include <vector>

using namespace AI::neural_network;

// ==============================================================================
// 测试用 Tensor 占位类型（真正的 Tensor 实现在后续任务中定义）
// ==============================================================================
namespace AI::neural_network {

class Tensor {
public:
    Tensor() = default;
    explicit Tensor(int /*unused*/) {}
};

} // namespace AI::neural_network

// ==============================================================================
// 测试用损失函数实现
// ==============================================================================

class TestMSELoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<float>::success(0.5f);
    }

    mylib::result<Tensor> gradient(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<Tensor>::success(Tensor());
    }

    std::string type() const override { return "mse"; }
    mylib::result<std::string> serialize_config() const override {
        return mylib::result<std::string>::success("{}");
    }
    std::string format_loss() const override {
        return "loss " + std::to_string(last_value_) + " (test_mse)";
    }
};

class TestCrossEntropyLoss : public LossBase {
public:
    mylib::result<float> compute(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<float>::success(1.2f);
    }

    mylib::result<Tensor> gradient(const Tensor& /*pred*/, const Tensor& /*target*/) override {
        return mylib::result<Tensor>::success(Tensor());
    }

    std::string type() const override { return "cross_entropy"; }
    mylib::result<std::string> serialize_config() const override {
        return mylib::result<std::string>::success("{\"type\":\"cross_entropy\"}");
    }
    std::string format_loss() const override {
        return "loss " + std::to_string(last_value_) + " (test_ce)";
    }
};

// ==============================================================================
// 测试夹具
// ==============================================================================

class loss_registry_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 每个测试前清空注册表，避免测试间干扰
        registry::LossRegistry::get_registry().clear();
    }

    void tear_down() override {}
};

// ==============================================================================
// 注册与创建测试
// ==============================================================================

DEBUG_TEST_F(loss_registry_fixture, register_and_create_mse) {
    auto register_result = registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<TestMSELoss>(); });
    DEBUG_EXPECT_TRUE(register_result.ok());

    DEBUG_EXPECT_TRUE(registry::LossRegistry::is_registered("mse"));

    auto create_result = registry::LossRegistry::create("mse");
    DEBUG_EXPECT_TRUE(create_result.ok());
    DEBUG_EXPECT_STREQ(create_result.value()->type().c_str(), "mse");
}

DEBUG_TEST_F(loss_registry_fixture, create_unregistered) {
    auto result = registry::LossRegistry::create("unregistered");
    DEBUG_EXPECT_TRUE(!result.ok());
}

// ==============================================================================
// 类型查询测试
// ==============================================================================

DEBUG_TEST_F(loss_registry_fixture, registered_types_empty) {
    auto types = registry::LossRegistry::registered_types();
    DEBUG_EXPECT_EQ(types.size(), static_cast<size_t>(0));
}

DEBUG_TEST_F(loss_registry_fixture, registered_types_after_registration) {
    registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<TestMSELoss>(); });
    registry::LossRegistry::register_loss("cross_entropy",
        []() { return std::make_unique<TestCrossEntropyLoss>(); });

    auto types = registry::LossRegistry::registered_types();
    DEBUG_EXPECT_EQ(types.size(), static_cast<size_t>(2));
}

// ==============================================================================
// 重复注册测试
// ==============================================================================

DEBUG_TEST_F(loss_registry_fixture, duplicate_register_fails) {
    auto r1 = registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<TestMSELoss>(); });
    DEBUG_EXPECT_TRUE(r1.ok());

    // 重复注册同一类型应失败
    auto r2 = registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<TestMSELoss>(); });
    DEBUG_EXPECT_TRUE(!r2.ok());
}

// ==============================================================================
// is_registered 查询测试
// ==============================================================================

DEBUG_TEST_F(loss_registry_fixture, is_registered_false) {
    DEBUG_EXPECT_TRUE(!registry::LossRegistry::is_registered("mse"));
}

DEBUG_TEST_F(loss_registry_fixture, is_registered_true) {
    registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<TestMSELoss>(); });
    DEBUG_EXPECT_TRUE(registry::LossRegistry::is_registered("mse"));
}

// ==============================================================================
// 工厂函数创建正确性测试
// ==============================================================================

DEBUG_TEST_F(loss_registry_fixture, created_loss_has_correct_type) {
    registry::LossRegistry::register_loss("cross_entropy",
        []() { return std::make_unique<TestCrossEntropyLoss>(); });

    auto result = registry::LossRegistry::create("cross_entropy");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "cross_entropy");
}

DEBUG_TEST_F(loss_registry_fixture, created_loss_can_compute) {
    registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<TestMSELoss>(); });

    auto result = registry::LossRegistry::create("mse");
    DEBUG_EXPECT_TRUE(result.ok());

    Tensor pred, target;
    auto compute_result = result.value()->compute(pred, target);
    DEBUG_EXPECT_TRUE(compute_result.ok());
    DEBUG_EXPECT_FLOAT_EQ(compute_result.value(), 0.5f, 1e-6);
}

DEBUG_TEST_F(loss_registry_fixture, created_loss_can_serialize) {
    registry::LossRegistry::register_loss("cross_entropy",
        []() { return std::make_unique<TestCrossEntropyLoss>(); });

    auto result = registry::LossRegistry::create("cross_entropy");
    DEBUG_EXPECT_TRUE(result.ok());

    auto serialize_result = result.value()->serialize_config();
    DEBUG_EXPECT_TRUE(serialize_result.ok());
    DEBUG_EXPECT_STREQ(serialize_result.value().c_str(), "{\"type\":\"cross_entropy\"}");
}

// ==============================================================================
// 多次创建测试
// ==============================================================================

DEBUG_TEST_F(loss_registry_fixture, multiple_creates_independent) {
    registry::LossRegistry::register_loss("mse",
        []() { return std::make_unique<TestMSELoss>(); });

    auto r1 = registry::LossRegistry::create("mse");
    auto r2 = registry::LossRegistry::create("mse");
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_TRUE(r2.ok());

    // 每次创建都是独立实例
    DEBUG_EXPECT_TRUE(r1.value().get() != r2.value().get());
    // 但类型相同
    DEBUG_EXPECT_STREQ(r1.value()->type().c_str(), "mse");
    DEBUG_EXPECT_STREQ(r2.value()->type().c_str(), "mse");
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
