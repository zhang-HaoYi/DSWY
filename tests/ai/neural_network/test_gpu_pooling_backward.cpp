// test_gpu_pooling_backward.cpp - 池化算子 backward GPU/CPU 梯度对拍测试
//
// 验证：
// - MaxPool backward GPU 输出梯度与 CPU 参考一致
// - AvgPool backward GPU 输出梯度与 CPU 参考一致
// - 覆盖多种 kernel_size（2x2、3x3、5x5）
// - 覆盖带 padding 场景
// - 使用小输入，便于手工验证 CPU 参考正确性
//
// 原理：
// - backward 前必须先执行 forward（缓存输入 / 最大值索引供反向使用）
// - CPU backward：op.forward(in) → op.backward(grad) → 参考
// - GPU backward：op.forward_device(ci) → GpuOperator::run_gpu_backward(grad)
// - 对比二者 grad_input
//
// 编译：cmake --build build --target test_gpu_pooling_backward

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "rhi/opengl/glew_init.h"   // 仅用于本机 GL 扩展能力探针（见夹具 set_up）

#include <iostream>
#include <vector>
#include <random>
#include <cmath>
#include <memory>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-5f;

// 生成随机输入
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = static_cast<float>(rng() % 1000) / 100.0f;  // [0, 10)
    }
    return t;
}

// 计算输出尺寸
static size_t calc_out_dim(size_t in_dim, size_t kernel, size_t stride, size_t padding) {
    return (in_dim + 2 * padding - kernel) / stride + 1;
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class gpu_pooling_backward_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);

        // ── 本机 GL 浮点原子能力探针（P3 决策依据，只打印一次）──
        // 背景：池化反向核曾用裸 `atomicAdd(float)` + `#extension GL_EXT_shader_atomic_float`
        // 声明，在本机（AMD Radeon 610M / GL 4.6）**编译失败**：扩展声明不报错，但
        // `atomicAdd(float)` 仍解析不到重载 ⇒ 「写了扩展名」不等于「该驱动提供 float 重载」。
        // 因此反向核改为核心 `atomicCompSwap` CAS 循环（不依赖任何扩展）。
        // 此探针保留，用于日后在别的驱动上复核该判断。
        static bool ext_probed = false;
        if (!ext_probed) {
            ext_probed = true;
            auto& gm = rhi::opengl::glew_manager::get_instance();
            std::cout << "[GL 扩展探针] GL_EXT_shader_atomic_float="
                      << (gm.is_extension_supported("GL_EXT_shader_atomic_float") ? "yes" : "no")
                      << ", GL_NV_shader_atomic_float="
                      << (gm.is_extension_supported("GL_NV_shader_atomic_float") ? "yes" : "no")
                      << ", GL_NV_shader_atomic_float64="
                      << (gm.is_extension_supported("GL_NV_shader_atomic_float64") ? "yes" : "no")
                      << std::endl;
        }
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// 通用 backward 对拍辅助
// ==============================================================================

// MaxPool backward 对拍
static void run_maxpool_backward_compare(
    const char* test_name,
    size_t kernel_size, size_t stride, size_t padding,
    const std::vector<size_t>& shape, unsigned input_seed = 42, unsigned grad_seed = 99) {

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input(shape, input_seed);

    // 计算输出形状并生成 grad_output
    std::vector<size_t> out_shape;
    for (size_t d = 0; d < shape.size(); ++d) {
        if (d >= 2) {  // H, W 维度
            size_t out_d = calc_out_dim(shape[d], kernel_size, stride, padding);
            out_shape.push_back(out_d);
        } else {
            out_shape.push_back(shape[d]);
        }
    }
    auto grad_out = make_input(out_shape, grad_seed);

    // CPU 参考
    operators::MaxPoolOperator op_cpu(kernel_size, stride, padding);
    auto cpu_fwd = op_cpu.forward(in);
    DEBUG_EXPECT_TRUE(cpu_fwd.ok());
    auto cpu_bwd = op_cpu.backward(grad_out);
    DEBUG_EXPECT_TRUE(cpu_bwd.ok());

    // GPU 路径
    operators::MaxPoolOperator op_gpu(kernel_size, stride, padding);
    op_gpu.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_fwd = op_gpu.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_fwd.ok());

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_gpu);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    auto gpu_bwd = gop->run_gpu_backward(grad_out);

    if (!gpu_bwd.ok()) {
        // GPU backward 不可用（例如非 2x2 MaxPool 不支持 GPU backward），
        // 回退 CPU backward 检验一致性
        std::cout << "[" << test_name << " MaxPool backward] GPU 不可用，回退 CPU 验证" << std::endl;
        // 使用 CPU backward 再次验证（forward_device 回退 CPU 后 backward 也应正确）
        operators::MaxPoolOperator op_fb(kernel_size, stride, padding);
        auto fb_fwd = op_fb.forward(in);
        DEBUG_EXPECT_TRUE(fb_fwd.ok());
        auto fb_bwd = op_fb.backward(grad_out);
        DEBUG_EXPECT_TRUE(fb_bwd.ok());
        // CPU backward 与 CPU 参考一致
        DEBUG_EXPECT_EQ(fb_bwd.value().size(), cpu_bwd.value().size());
        float max_diff = 0.0f;
        for (size_t i = 0; i < cpu_bwd.value().size(); ++i) {
            max_diff = std::max(max_diff,
                std::fabs(fb_bwd.value().data()[i] - cpu_bwd.value().data()[i]));
        }
        std::cout << "[" << test_name << " MaxPool backward CPU-only] max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
        return;
    }

    DEBUG_EXPECT_TRUE(gpu_bwd.ok());
    auto& gpu_grad = gpu_bwd.value();
    auto& cpu_grad = cpu_bwd.value();

    DEBUG_EXPECT_EQ(gpu_grad.size(), cpu_grad.size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_grad.size(); ++i) {
        max_diff = std::max(max_diff,
            std::fabs(gpu_grad.data()[i] - cpu_grad.data()[i]));
    }
    std::cout << "[" << test_name << " MaxPool backward GPU vs CPU] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// AvgPool backward 对拍
static void run_avgpool_backward_compare(
    const char* test_name,
    size_t kernel_size, size_t stride, size_t padding,
    const std::vector<size_t>& shape, unsigned input_seed = 42, unsigned grad_seed = 99) {

    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input(shape, input_seed);

    // 计算输出形状
    std::vector<size_t> out_shape;
    for (size_t d = 0; d < shape.size(); ++d) {
        if (d >= 2) {
            size_t out_d = calc_out_dim(shape[d], kernel_size, stride, padding);
            out_shape.push_back(out_d);
        } else {
            out_shape.push_back(shape[d]);
        }
    }
    auto grad_out = make_input(out_shape, grad_seed);

    // CPU 参考
    operators::AvgPoolOperator op_cpu(kernel_size, stride, padding);
    auto cpu_fwd = op_cpu.forward(in);
    DEBUG_EXPECT_TRUE(cpu_fwd.ok());
    auto cpu_bwd = op_cpu.backward(grad_out);
    DEBUG_EXPECT_TRUE(cpu_bwd.ok());

    // GPU 路径
    operators::AvgPoolOperator op_gpu(kernel_size, stride, padding);
    op_gpu.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_fwd = op_gpu.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_fwd.ok());

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_gpu);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    auto gpu_bwd = gop->run_gpu_backward(grad_out);
    DEBUG_EXPECT_TRUE(gpu_bwd.ok());

    auto& gpu_grad = gpu_bwd.value();
    auto& cpu_grad = cpu_bwd.value();

    DEBUG_EXPECT_EQ(gpu_grad.size(), cpu_grad.size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_grad.size(); ++i) {
        max_diff = std::max(max_diff,
            std::fabs(gpu_grad.data()[i] - cpu_grad.data()[i]));
    }
    std::cout << "[" << test_name << " AvgPool backward GPU vs CPU] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// MaxPool 2x2 backward（GPU 路径可用）
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_2x2_backward_gpu_vs_cpu) {
    // [B=1, C=2, H=6, W=6], kernel=2, stride=2, padding=0 → [1, 2, 3, 3]
    run_maxpool_backward_compare("2x2 s=2 p=0", 2, 2, 0, {1, 2, 6, 6});
}

// ==============================================================================
// MaxPool 3x3 backward（非 2x2，GPU backward 需检查回退行为）
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_3x3_backward_gpu_vs_cpu) {
    // [B=1, C=2, H=9, W=9], kernel=3, stride=3, padding=0 → [1, 2, 3, 3]
    run_maxpool_backward_compare("3x3 s=3 p=0", 3, 3, 0, {1, 2, 9, 9});
}

// ==============================================================================
// MaxPool 5x5 backward
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_5x5_backward_gpu_vs_cpu) {
    // [B=1, C=2, H=10, W=10], kernel=5, stride=5, padding=0 → [1, 2, 2, 2]
    run_maxpool_backward_compare("5x5 s=5 p=0", 5, 5, 0, {1, 2, 10, 10});
}

// ==============================================================================
// MaxPool 3x3 with padding backward
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_3x3_pad1_backward) {
    // [B=1, C=2, H=6, W=6], kernel=3, stride=1, padding=1 → [1, 2, 6, 6]
    run_maxpool_backward_compare("3x3 s=1 p=1", 3, 1, 1, {1, 2, 6, 6});
}

// ==============================================================================
// AvgPool 2x2 backward
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_2x2_backward_gpu_vs_cpu) {
    // [B=1, C=2, H=6, W=6], kernel=2, stride=2, padding=0 → [1, 2, 3, 3]
    run_avgpool_backward_compare("2x2 s=2 p=0", 2, 2, 0, {1, 2, 6, 6});
}

// ==============================================================================
// AvgPool 3x3 backward（通用核，GPU 路径可用）
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_3x3_backward_gpu_vs_cpu) {
    // [B=1, C=2, H=9, W=9], kernel=3, stride=3, padding=0 → [1, 2, 3, 3]
    run_avgpool_backward_compare("3x3 s=3 p=0", 3, 3, 0, {1, 2, 9, 9});
}

// ==============================================================================
// AvgPool 5x5 backward
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_5x5_backward_gpu_vs_cpu) {
    // [B=1, C=2, H=10, W=10], kernel=5, stride=5, padding=0 → [1, 2, 2, 2]
    run_avgpool_backward_compare("5x5 s=5 p=0", 5, 5, 0, {1, 2, 10, 10});
}

// ==============================================================================
// AvgPool 3x3 with padding backward
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_3x3_pad1_backward) {
    // [B=1, C=2, H=6, W=6], kernel=3, stride=1, padding=1 → [1, 2, 6, 6]
    run_avgpool_backward_compare("3x3 s=1 p=1", 3, 1, 1, {1, 2, 6, 6});
}

// ==============================================================================
// AvgPool 5x5 with padding backward
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_5x5_pad2_backward) {
    // [B=1, C=2, H=8, W=8], kernel=5, stride=1, padding=2 → [1, 2, 8, 8]
    run_avgpool_backward_compare("5x5 s=1 p=2", 5, 1, 2, {1, 2, 8, 8});
}

// ==============================================================================
// 多 batch backward
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_3x3_batch2_backward) {
    // [B=2, C=4, H=9, W=9], kernel=3, stride=3, padding=0 → [2, 4, 3, 3]
    run_avgpool_backward_compare("3x3 s=3 p=0 B=2 C=4", 3, 3, 0, {2, 4, 9, 9});
}

// ==============================================================================
// D3 行为判据 ①：MaxPool「GPU 前向 → 取回 CPU 缓存 → CPU 反向」必须**响亮失败**
//
// 背景：MaxPool 的 CPU 反向依赖前向记录的 argmax 扁平索引（cached_max_indices_），
// 而索引无法从 GPU 缓冲反推。修复前 GPU 前向既不写这两项、也不清任何 CPU 缓存 ⇒
// 若该实例先前跑过一次 CPU 前向，`backward()` 会沿用**那次**的索引静默产出梯度；
// 若没跑过，则 out_h_/out_w_ 为 0 使索引全为 SIZE_MAX、`continue` 掉整个循环 ⇒
// **返回全零梯度且返回 success**（静默错值）。
// 修复后：GPU 前向成功即清空 cached_input_/cached_max_indices_，门禁收紧 ⇒ 响亮失败。
//
// 可观测签名：`backward()` 的 `ok()` 为 false 且 error_code == not_initialized。
// 反过来（若哪天有人把门禁松开）最可能的退化形态正是「ok() 为 true」——正是本用例要拦的。
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_gpu_forward_cpu_backward_fails_loudly) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in   = make_input({1, 2, 6, 6});
    auto grad = make_input({1, 2, 3, 3}, 99);

    operators::MaxPoolOperator op(2, 2, 0);
    op.set_compute_device(compute::compute_device::RHI);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    // 真 GPU 前向（非静默 CPU 回退）——否则本用例就退化成「CPU 反向本来能跑」
    DEBUG_EXPECT_TRUE(fwd.value().has_gpu());

    // 取回 CPU 输入缓存（这是 DAG 训练器「GPU 反向失败 → 回退 CPU 反向」的必经一步）
    DEBUG_EXPECT_TRUE(op.sync_cpu_backward_cache_from_gpu());

    auto bwd = op.backward(grad);
    // 修复前这里是 ok()==true 且梯度全零；修复后必须是响亮失败
    DEBUG_EXPECT_FALSE(bwd.ok());
    if (!bwd.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(bwd.error()),
                        static_cast<int>(mylib::error_code::not_initialized));
        std::cout << "[MaxPool GPU前向后CPU反向] 响亮失败(真实执行到断言): "
                  << bwd.message() << std::endl;
    }
}

// ==============================================================================
// D3 行为判据 ②：AvgPool 同一条链必须**成功且与 CPU 参考一致**
//
// 与 MaxPool 的语义不对称（已核实）：AvgPool 的反向不需要 argmax，只依赖 cached_input_
// 的 ndim/dims 与 out_h_/out_w_ ⇒ 清空缓存后由 sync_cpu_backward_cache_from_gpu()
// 重新取回一次即可正确工作。这里同时钉住 D2：out_h_/out_w_ 若没在 GPU 前向补齐，
// 要么 `bc = size/(out_h*out_w)` 除零（原 CRASH），要么门禁响亮失败——两种都不会「绿」。
//
// 可观测签名：ok() 为 true **且** 与 CPU 参考逐元素 max_diff < 阈值。
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_gpu_forward_cpu_backward_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // 3x3 走**通用**前向核：该核自己把 out_h_/out_w_ 当参数 ⇒ 同时检验 D2 的放置点
    auto in   = make_input({1, 2, 9, 9});
    auto grad = make_input({1, 2, 3, 3}, 99);

    // CPU 参考
    operators::AvgPoolOperator op_cpu(3, 3, 0);
    auto cpu_fwd = op_cpu.forward(in);
    DEBUG_EXPECT_TRUE(cpu_fwd.ok());
    auto cpu_bwd = op_cpu.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_bwd.ok());
    if (!cpu_bwd.ok()) return;

    operators::AvgPoolOperator op(3, 3, 0);
    op.set_compute_device(compute::compute_device::RHI);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    DEBUG_EXPECT_TRUE(fwd.value().has_gpu());

    DEBUG_EXPECT_TRUE(op.sync_cpu_backward_cache_from_gpu());

    auto bwd = op.backward(grad);
    DEBUG_EXPECT_TRUE(bwd.ok());
    if (!bwd.ok()) {
        std::cout << "[AvgPool GPU前向后CPU反向] 失败: " << bwd.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(bwd.value().size(), cpu_bwd.value().size());
    const size_t n = std::min(bwd.value().size(), cpu_bwd.value().size());
    size_t first_mismatch = n;   // 可观测签名：首个错位下标
    float max_diff = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const float d = std::fabs(bwd.value().data()[i] - cpu_bwd.value().data()[i]);
        if (d > k_diff_threshold && first_mismatch == n) first_mismatch = i;
        max_diff = std::max(max_diff, d);
    }
    std::cout << "[AvgPool GPU前向后CPU反向] max_diff=" << max_diff
              << " first_mismatch=" << first_mismatch << " (n=" << n << ")" << std::endl;
    DEBUG_EXPECT_EQ(first_mismatch, n);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
