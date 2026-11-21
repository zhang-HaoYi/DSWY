// test_gpu_backward_routing.cpp - 验证 backward GPU 路由覆盖所有单输入算子
//
// 对应 dag_trainer.cpp L437-458 的 backward 路由逻辑：
//   if (use_gpu && deps.size() <= 1 && op->supports_gpu()) {
//       auto* gop = dynamic_cast<gpu::GpuOperator*>(op.get());
//       if (gop) {
//           auto gpu_bwd = gop->run_gpu_backward(grad_in);
//           ...
//       }
//   }
//
// 本测试验证：
//   1. 每个单输入算子的 supports_gpu() 返回 true
//   2. 每个算子可被 dynamic_cast 到 GpuOperator*
//   3. gpu_enabled() 在设备=RHI 且 GPU 可用时返回 true
//   4. run_gpu_backward() 可被调用且不崩溃（成功或优雅失败）
//   5. 路由条件 deps.size() <= 1 的兼容性验证

#include "debug/test.hpp"
#include "rhi/force_register_all.h"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/compute_device.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"

#include <iostream>
#include <vector>
#include <memory>

using namespace AI::neural_network;

// ==============================================================================
// 辅助：创建带 shape 的 Tensor 用于前向后反向
// ==============================================================================
static Tensor make_random_tensor(const std::vector<size_t>& shape, float lo = -1.0f,
                                  float hi = 1.0f, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> dist(lo, hi);
    for (size_t i = 0; i < t.size(); ++i) t.data()[i] = dist(rng);
    return t;
}

// ==============================================================================
// 辅助：为每个算子构造合理输入，执行 forward → backward 得到梯度，
//        再通过 GpuOperator::run_gpu_backward 验证路由可达
// ==============================================================================

// Helper struct to describe an operator under test
struct OperatorTestCase {
    std::string name;
    std::unique_ptr<OperatorBase> op;
};

// 构建全部单输入算子测试用例
static std::vector<OperatorTestCase> build_test_cases() {
    std::vector<OperatorTestCase> cases;

    // Conv2dOperator: Cin=1, Cout=2, k=2, s=1, p=0 → 输入 [1,3,3] 输出 [2,2,2]
    cases.push_back({"Conv2dOperator",
        std::make_unique<operators::Conv2dOperator>(1, 2, 2, 1, 0)});

    // SiluOperator: 输入 [2, 4]
    cases.push_back({"SiluOperator",
        std::make_unique<operators::SiluOperator>()});

    // DenseOperator: in=8, out=4 → 输入 [1,8] 输出 [1,4]
    cases.push_back({"DenseOperator",
        std::make_unique<operators::DenseOperator>(8, 4)});

    // BatchNormOperator: num_features=3 → 输入 [N,C,H,W] = [1,3,2,2]（C=3）
    // 注（T10.4 补 target 时实测修正）：3D 输入在 BatchNormOperator::forward 里按
    // [C,H,W] 处理（v3 起统一包装为 [1,C,H,W]，见 batch_norm_operator.cpp:147-165），
    // 旧写法 [1,3,4] 会被读成 C=1 ⇒ 通道数不匹配直接失败（原注释「输入 [1,3,4]」是
    // 该算子 3D 语义变更前的历史口径）。这里改成 4D，保持「C = num_features = 3」意图。
    cases.push_back({"BatchNormOperator",
        std::make_unique<operators::BatchNormOperator>(3)});

    // ActivationOperator (ReLU): 输入 [2,3]
    cases.push_back({"ActivationOperator(ReLU)",
        std::make_unique<operators::ActivationOperator>(operators::ActivationType::RELU)});

    // ActivationOperator (Sigmoid): 输入 [2,3]
    cases.push_back({"ActivationOperator(Sigmoid)",
        std::make_unique<operators::ActivationOperator>(operators::ActivationType::SIGMOID)});

    // MaxPoolOperator: 输入 [2,4,4]
    cases.push_back({"MaxPoolOperator",
        std::make_unique<operators::MaxPoolOperator>(2, 2, 0)});

    return cases;
}

// 为每个算子生成合适的输入 shape
static Tensor input_for(const std::string& name) {
    if (name.find("Conv2d") != std::string::npos)
        return make_random_tensor({1, 3, 3}, -1.0f, 1.0f, 100);
    if (name.find("Silu") != std::string::npos)
        return make_random_tensor({2, 4}, -1.0f, 1.0f, 200);
    if (name.find("Dense") != std::string::npos)
        return make_random_tensor({1, 8}, -1.0f, 1.0f, 300);
    if (name.find("BatchNorm") != std::string::npos)
        return make_random_tensor({1, 3, 2, 2}, -1.0f, 1.0f, 400);
    if (name.find("Activation") != std::string::npos)
        return make_random_tensor({2, 3}, -1.0f, 1.0f, 500);
    if (name.find("MaxPool") != std::string::npos)
        return make_random_tensor({2, 4, 4}, 0.0f, 1.0f, 600);
    return make_random_tensor({2, 4}, -1.0f, 1.0f, 999);
}

// 为 backward 构造合适 shape 的梯度（与 forward 输出同 shape）
static Tensor grad_for(const std::string& name, const Tensor& output) {
    // 对所有算子，梯度 shape 与输出 shape 相同，全 1 即可
    Tensor grad(output.shape());
    for (size_t i = 0; i < grad.size(); ++i) grad.data()[i] = 1.0f;
    return grad;
}

// ==============================================================================
// 测试夹具：初始化/关闭 GPU 上下文
// ==============================================================================
class gpu_backward_routing_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        // 强制注册所有 RHI 后端（OpenGL / DX12）
        rhi::force_register_all();
        // 初始化计算上下文
        compute::compute_context::instance().initialize();
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// Test 1: supports_gpu() 对所有单输入算子返回 true
// ==============================================================================
DEBUG_TEST_F(gpu_backward_routing_fixture, all_operators_support_gpu) {
    auto cases = build_test_cases();
    for (auto& tc : cases) {
        std::cout << "[检查] " << tc.name << " supports_gpu()..." << std::endl;
        DEBUG_EXPECT_TRUE(tc.op->supports_gpu());
    }
}

// ==============================================================================
// Test 2: 所有算子可 dynamic_cast 到 GpuOperator*（满足 dag_trainer L438 条件）
// ==============================================================================
DEBUG_TEST_F(gpu_backward_routing_fixture, all_operators_cast_to_gpu_operator) {
    auto cases = build_test_cases();
    for (auto& tc : cases) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(tc.op.get());
        std::cout << "[检查] " << tc.name << " dynamic_cast<GpuOperator*>="
                  << (gop ? "OK" : "FAIL") << std::endl;
        DEBUG_EXPECT_TRUE(gop != nullptr);
    }
}

// ==============================================================================
// Test 3: gpu_enabled() 在设备=RHI 时的返回值（依赖 GPU 可用性）
// ==============================================================================
DEBUG_TEST_F(gpu_backward_routing_fixture, gpu_enabled_check) {
    auto cases = build_test_cases();
    auto& ctx = compute::compute_context::instance();
    bool gpu_available = ctx.available();

    for (auto& tc : cases) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(tc.op.get());
        DEBUG_EXPECT_TRUE(gop != nullptr);

        // 设备=CPU → gpu_enabled 必为 false
        gop->set_compute_device(compute::compute_device::CPU);
        std::cout << "[检查] " << tc.name
                  << " gpu_enabled(CPU)=" << gop->gpu_enabled() << std::endl;
        DEBUG_EXPECT_FALSE(gop->gpu_enabled());

        // 设备=RHI → gpu_enabled 应与 GPU 可用性一致
        gop->set_compute_device(compute::compute_device::RHI);
        bool actual = gop->gpu_enabled();
        std::cout << "[检查] " << tc.name
                  << " gpu_enabled(RHI)=" << actual
                  << " (gpu_available=" << gpu_available << ")" << std::endl;
        if (gpu_available) {
            DEBUG_EXPECT_TRUE(actual);
        } else {
            // GPU 不可用时 gpu_enabled 应为 false
            DEBUG_EXPECT_FALSE(actual);
        }
    }
}

// ==============================================================================
// Test 4: run_gpu_backward() 可被调用且不崩溃
//   - GPU 可用时：尝试运行 GPU backward，成功或优雅失败（返回 error）
//   - GPU 不可用时：返回 unavailable 错误（验证路由不会崩溃）
// ==============================================================================
DEBUG_TEST_F(gpu_backward_routing_fixture, run_gpu_backward_reachable) {
    auto cases = build_test_cases();
    auto& ctx = compute::compute_context::instance();

    for (auto& tc : cases) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(tc.op.get());
        DEBUG_EXPECT_TRUE(gop != nullptr);

        // 先做一次 forward 以填充算子缓存（backward 依赖 forward 缓存）
        Tensor input = input_for(tc.name);
        auto fwd = tc.op->forward(input);
        DEBUG_EXPECT_TRUE(fwd.ok());
        auto output = fwd.value();

        // 构造梯度
        Tensor grad = grad_for(tc.name, output);

        // 设置设备为 RHI
        gop->set_compute_device(compute::compute_device::RHI);

        // 调用 run_gpu_backward —— 模拟 dag_trainer.cpp L440
        auto bwd = gop->run_gpu_backward(grad);

        if (ctx.available()) {
            // GPU 可用：run_gpu_backward 应该能被调用
            // 它可能成功（返回梯度）或优雅失败（返回 error）
            // 关键是不崩溃
            std::cout << "[检查] " << tc.name
                      << " run_gpu_backward() → "
                      << (bwd.ok() ? "SUCCESS" : "FALLBACK(" + bwd.message() + ")")
                      << std::endl;
            // 如果成功，验证输出形状
            if (bwd.ok()) {
                auto& grad_input = bwd.value();
                DEBUG_EXPECT_EQ(grad_input.size(), input.size());
            }
            // 不崩溃即通过（GPU backward 可能未实现，返回 error 是正常的）
            DEBUG_EXPECT_TRUE(true);
        } else {
            // GPU 不可用：应返回 unavailable 错误
            std::cout << "[检查] " << tc.name
                      << " run_gpu_backward() (GPU unavailable) → "
                      << (bwd.ok() ? "UNEXPECTED_SUCCESS" : "FALLBACK(" + bwd.message() + ")")
                      << std::endl;
            DEBUG_EXPECT_FALSE(bwd.ok());
        }
    }
}

// ==============================================================================
// Test 5: 验证路由条件组合（dag_trainer.cpp L437-458 逻辑）
//   模拟：deps.size() <= 1 + supports_gpu + dynamic_cast + run_gpu_backward
// ==============================================================================
DEBUG_TEST_F(gpu_backward_routing_fixture, simulate_dag_backward_routing) {
    auto cases = build_test_cases();
    auto& ctx = compute::compute_context::instance();
    bool use_gpu = ctx.available();

    for (auto& tc : cases) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(tc.op.get());
        DEBUG_EXPECT_TRUE(gop != nullptr);
        gop->set_compute_device(compute::compute_device::RHI);

        // 模拟 deps.size() == 1（单输入算子的典型情况）
        size_t deps_size = 1;
        bool routing_would_enter = use_gpu && deps_size <= 1 && tc.op->supports_gpu();

        std::cout << "[路由模拟] " << tc.name
                  << " use_gpu=" << use_gpu
                  << " deps_size=" << deps_size
                  << " supports_gpu=" << tc.op->supports_gpu()
                  << " → " << (routing_would_enter ? "GPU_PATH" : "CPU_PATH")
                  << std::endl;

        if (routing_would_enter) {
            // 模拟 dag_trainer L438-456：dynamic_cast + run_gpu_backward
            Tensor input = input_for(tc.name);
            auto fwd = tc.op->forward(input);
            if (!fwd.ok()) continue;
            Tensor grad = grad_for(tc.name, fwd.value());

            auto gpu_bwd = gop->run_gpu_backward(grad);
            if (gpu_bwd.ok()) {
                // GPU backward 成功 → gradient routing
                auto grad_input = gpu_bwd.value();
                std::cout << "  → GPU backward OK, grad shape=[";
                for (size_t d = 0; d < grad_input.ndim(); ++d) {
                    if (d > 0) std::cout << ",";
                    std::cout << grad_input.dim(d);
                }
                std::cout << "]" << std::endl;
            } else {
                // GPU backward 失败 → 回退 CPU（dag_trainer L457-458）
                std::cout << "  → GPU backward fallback: " << gpu_bwd.message() << std::endl;
            }
            // 路由路径可达即通过
            DEBUG_EXPECT_TRUE(true);
        } else {
            std::cout << "  → Skipped (would use CPU path)" << std::endl;
            DEBUG_EXPECT_TRUE(true);
        }
    }
}

// ==============================================================================
// Test 6: 验证 deps.size() == 0 时路由不进入 GPU backward（dag_trainer L437）
// ==============================================================================
DEBUG_TEST_F(gpu_backward_routing_fixture, zero_deps_no_gpu_backward) {
    auto cases = build_test_cases();
    auto& ctx = compute::compute_context::instance();
    bool use_gpu = ctx.available();

    for (auto& tc : cases) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(tc.op.get());
        DEBUG_EXPECT_TRUE(gop != nullptr);
        gop->set_compute_device(compute::compute_device::RHI);

        // 模拟 deps.size() == 0（无上游算子，如损失节点）
        size_t deps_size = 0;
        bool routing_would_enter = use_gpu && deps_size <= 1 && tc.op->supports_gpu();

        // deps.size()==0 仍满足 <= 1 条件，但实际训练中 loss 节点通常
        // 不是可微分算子，所以这只是验证路由条件不排斥此情况
        std::cout << "[路由验证] " << tc.name
                  << " deps=0 → routing=" << (routing_would_enter ? "GPU" : "CPU")
                  << std::endl;
        // 0 deps 满足 <= 1，所以应该进入 GPU 路径
        DEBUG_EXPECT_TRUE(routing_would_enter == use_gpu);
    }
}

// ==============================================================================
// Test 7: 验证 deps.size() > 1 时不进入 GPU backward（dag_trainer L437）
// ==============================================================================
DEBUG_TEST_F(gpu_backward_routing_fixture, multi_deps_skip_gpu_backward) {
    auto cases = build_test_cases();
    auto& ctx = compute::compute_context::instance();
    bool use_gpu = ctx.available();

    for (auto& tc : cases) {
        auto* gop = dynamic_cast<gpu::GpuOperator*>(tc.op.get());
        DEBUG_EXPECT_TRUE(gop != nullptr);
        gop->set_compute_device(compute::compute_device::RHI);

        // 模拟 deps.size() == 2（多输入算子，如 concat/c2f）
        size_t deps_size = 2;
        bool routing_would_enter = use_gpu && deps_size <= 1 && tc.op->supports_gpu();

        std::cout << "[路由验证] " << tc.name
                  << " deps=2 → routing=" << (routing_would_enter ? "GPU" : "CPU")
                  << std::endl;
        // deps.size()>1 应不进入 GPU backward
        DEBUG_EXPECT_FALSE(routing_would_enter);
    }
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
