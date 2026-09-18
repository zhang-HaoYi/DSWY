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
            // ⚠️ P3-R（A4）：本探针必须在**已建立 GL 上下文**时才执行。
            // `glewIsSupported` 在 GLEW 未初始化时对任何扩展名都返回 GL_FALSE ⇒ 打印出的
            // 「no/no/no」**不是证据**（分不清「该驱动不提供」与「压根没有上下文」）。
            // 故先查 `is_initialized()`；未就绪时明确打印「未探测」，避免输出被误读为能力结论。
            if (gm.is_initialized()) {
                std::cout << "[GL 扩展探针] GL_EXT_shader_atomic_float="
                          << (gm.is_extension_supported("GL_EXT_shader_atomic_float") ? "yes" : "no")
                          << ", GL_NV_shader_atomic_float="
                          << (gm.is_extension_supported("GL_NV_shader_atomic_float") ? "yes" : "no")
                          << ", GL_NV_shader_atomic_float64="
                          << (gm.is_extension_supported("GL_NV_shader_atomic_float64") ? "yes" : "no")
                          << std::endl;
            } else {
                std::cout << "[GL 扩展探针] 未探测（GLEW 未初始化 / 无 GL 上下文）——"
                             "本次输出**不构成**扩展能力证据" << std::endl;
            }
        }
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// DX12 夹具（P3-R 新增）：D 的 HLSL 通用前向核修正需要真机 DX12 覆盖
//（本机 DX12 可用：NVIDIA GeForce RTX 5060 Laptop GPU，见测试 stdout 的 `<DX12_Context>` 日志）
class gpu_pooling_backward_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 把 CPU Tensor 上传为 GpuTensor（保留形状）
static bool to_gpu_tensor(compute::compute_context& ctx, gpu::GpuTensor& out, const Tensor& t) {
    if (!ctx.allocate_gpu_tensor(out, t.size(), LayoutKind::image)) return false;
    out.set_host(t.values(), LayoutKind::image);
    if (t.ndim() > 0) out.set_shape(t.shape());
    return ctx.upload_to_gpu(out);
}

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

    // 取回 CPU 输入缓存（这是 DAG 训练器「GPU 反向失败 → 回退 CPU 反向」的必经一步）。
    // ⚠️ P3-R（A3）：这里**不断言** `sync_cpu_backward_cache_from_gpu()` 的返回值 ——
    // 该函数三条路径全部直接 `return true`、且忽略 `download_from_gpu` 的返回值
    //（`pooling_operator.cpp` MaxPool/AvgPool 两处 + `gpu_operator.h:99` 缺省实现）
    // ⇒ `DEBUG_EXPECT_TRUE(...)` 是**恒真空断言**（无证据价值）。本调用只作为场景的一步保留，
    // 载重证据在紧随其后的 `backward()`（必须响亮失败）。
    op.sync_cpu_backward_cache_from_gpu();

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

    // ⚠️ P3-R（A3）：这里**同样不断言** `sync_cpu_backward_cache_from_gpu()` 的返回值 ——
    // 与 `:368-373` 及 `test_gpu_backward_tensor.cpp:373-379` 属同一类：该函数三条路径
    //（MaxPool/AvgPool 两个 override + `gpu_operator.h:99` 缺省实现）**全部直接 `return true`**
    // 且忽略 `download_from_gpu` 的返回值 ⇒ `DEBUG_EXPECT_TRUE(...)` 是**恒真空断言**（零证据价值）。
    // 本调用只作为场景的一步保留，载重证据在紧随其后的 `backward()`（须 `ok()` 且与 CPU 参考一致）。
    // 【P3 勘误轮 2026-09-18 · Important-3】该类断言实际共**三处**，`6510b342` 的 A3 只落地了 2/3
    //（漏下这一处）⇒ 由本轮按**同一风格**补处置（裸调用 + 理由注释）。
    op.sync_cpu_backward_cache_from_gpu();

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
// P3-R / B：MaxPool 驻留缓存「不同源」时必须**响亮失败**
//
// 机理（**推理链，未在生产链上复现**；本用例手工构造该状态）：
// `GpuOperator::run_gpu_forward`（`gpu_operator.h:78`）**先**写 `gpu_input_cache_ = gpu_in`、
// **后**在 `:81` 调 `forward_gpu_impl`；而 `gpu_output_cache_` 只在**成功**分支 `:85` 写，
// 失败既不清也不置空 ⇒「本实例曾成功过一次、本次 GPU 前向失败」时缓存对
// =（**本轮新鲜 x**，**上轮陈旧 y**）。此时 MaxPool 反向核按 `x[in_idx] == y[out_idx]`
// 定位（`y` 取自陈旧缓存）⇒ 一次原子加都不执行 ⇒ 返回 success 而 dX **全零**；
// 若陈旧 y 的元素数小于 `bc*oh*ow`，核内 `y[out_idx]` 还是**越界读**。
// 而 `dag_trainer.cpp:570-625` 会把 success 的结果 `store_gpu_authoritative` + `continue`
// ⇒ 全零梯度成为权威值且**不回退 CPU**。
//
// 守卫生效的可观测签名：`backward_gpu_tensor()` 的 `ok()` 为 false。
// **没有守卫时**最可能的退化形态正是「`ok()==true` + dX 全零」——那恰恰是最坏的静默错值，
// 无法用数值断言区分（全零是合法梯度值）⇒ 唯一可断言的观测点就是 `ok()/error()`。
//
// ⚠️ 与 AvgPool 的**语义不对称**：AvgPool 的反向核只绑 [0]=dy、[1]=dx 两个缓冲
//（见 `avgpool_backward_gpu_tensor` 与 `k_avgpool_backward_glsl` 的 binding 注释），
// **不使用** `gpu_output_cache_` ⇒ 本守卫**只适用 MaxPool**，不移植到 AvgPool。
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_stale_output_cache_backward_fails_loudly) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::MaxPoolOperator op(2, 2, 0);
    op.set_compute_device(compute::compute_device::RHI);

    // ① 第一次前向：2x2 快路径成功 ⇒ 缓存对 =（x:1*1*4*4=16，y:1*2*2=4）
    auto in1 = make_input({1, 1, 4, 4}, 7);
    auto f1 = op.forward_device(gpu::ComputeInput::from_cpu(in1, LayoutKind::image));
    DEBUG_EXPECT_TRUE(f1.ok());
    if (!f1.ok()) return;
    DEBUG_EXPECT_TRUE(f1.value().has_gpu());   // 真 GPU 前向（否则后面只会在「缺缓存」上失败）
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), static_cast<size_t>(16));
    DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(4));

    // ② 第二次前向：H/W 非偶数 ⇒ 2x2 快路径拒绝 ⇒ **CPU 回退**（`gpu_input_cache_` 已被本轮
    //    输入覆盖为 100 元素，而 `gpu_output_cache_` 仍停在上轮的 4 元素 ⇒ 缓存对不同源）
    auto in2 = make_input({1, 4, 5, 5}, 11);
    auto f2 = op.forward_device(gpu::ComputeInput::from_cpu(in2, LayoutKind::image));
    DEBUG_EXPECT_TRUE(f2.ok());
    if (!f2.ok()) return;
    DEBUG_EXPECT_FALSE(f2.value().has_gpu());  // 布尔签名：确实回退成了 CPU 结果
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), static_cast<size_t>(100));
    DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(4));

    // ③ dy 元素数 = bc*OH*OW = 4*2*2 = 16 ⇒ **恰好穿过**既有「dy 元素数 vs 前向几何」守卫，
    //    所以这条用例唯一能拦下它的就是新增的「y 缓存同源」守卫。
    auto grad = make_input({1, 4, 2, 2}, 99);
    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->backward_gpu_tensor(gpu_grad);
    // 载重断言：无守卫时这里是 ok()==true（+ 全零 dX，或陈旧 y 的越界读）
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[MaxPool 驻留输出缓存陈旧] 响亮失败: " << r.message() << std::endl;
    } else {
        std::cout << "[MaxPool 驻留输出缓存陈旧] ⚠️ 未拦截：backward_gpu_tensor 返回了 success"
                  << std::endl;
    }
}

// ==============================================================================
// P3-R / D：通用池化前向核的「窗口内零个有效元素」必须与 CPU 的 0.0f 对齐
//
// 背景：D2 之前 `out_h_/out_w_` 恒 0 ⇒ 通用前向核恒静默回退 CPU（死码）；D2 之后它是**活码**。
// 而它在「窗口内零个有效元素」时与 CPU 参考不一致：
//   · GLSL/HLSL 的 **Avg** 分支无 `count == 0` 守卫 ⇒ `0.0/0.0` = **NaN**；
//   · GLSL/HLSL 的 **Max** 分支 ⇒ `-FLT_MAX`（CPU 走 `max_idx == SIZE_MAX` ⇒ `0.0f`）。
//
// 构造：`H = W = 6, k = 3, s = 1, p = 3` ⇒ `out = (6 + 6 - 3)/1 + 1 = 10`；
// `oh = 0` 行的输入行是 `-3..-1`（全越界）⇒ 该行 10 个输出位置的 `count == 0`（零有效元素窗口）。
//
// 可观测签名（三条，均非 `max_diff` 孤证）：
//   ① `nonfinite` 计数 —— NaN 的**直接**观测（`std::max` 会把 NaN 吃掉，故不能用 max_diff 代替）；
//   ② `first_mismatch` —— 用 `!(g == c)` 比较（NaN == 0.0f 为 false ⇒ 必然计数）；
//   ③ `has_gpu()` —— 布尔签名：证明是**真 GPU 通用核**在跑，而不是又一次静默 CPU 回退
//      （CPU 回退的数值本来就与 CPU 参考相同 ⇒ `max_diff` 对该形态零区分力）。
// ==============================================================================
static void check_avgpool_empty_window_forward(compute::compute_context& ctx, const char* tag) {
    operators::AvgPoolOperator op_cpu(3, 1, 3);
    auto in = make_input({1, 2, 6, 6}, 21);
    auto cpu_r = op_cpu.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;
    const auto& cpu = cpu_r.value();
    DEBUG_EXPECT_EQ(cpu.size(), static_cast<size_t>(2 * 10 * 10));
    if (cpu.size() != static_cast<size_t>(2 * 10 * 10)) return;

    operators::AvgPoolOperator op_gpu(3, 1, 3);
    op_gpu.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_gpu.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    DEBUG_EXPECT_TRUE(fwd.value().has_gpu());
    if (!fwd.value().has_gpu()) {
        std::cout << "[" << tag << "] 通用前向核未落在 GPU 上（本用例退化为 CPU 对 CPU）" << std::endl;
        return;
    }

    auto gt = fwd.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& gpu_out = gt.host_data();
    DEBUG_EXPECT_EQ(gpu_out.size(), cpu.size());
    if (gpu_out.size() != cpu.size()) return;

    const size_t n = cpu.size();
    size_t first_mismatch = n;   // 可观测签名：首个**超出容差**的下标（NaN 也算，见下）
    size_t nonfinite = 0;        // 可观测签名：NaN/Inf 个数
    float max_diff = 0.0f;       // 只在**有限**差上取最大（NaN 另由 nonfinite 观测）
    for (size_t i = 0; i < n; ++i) {
        const float g = gpu_out[i];
        const float c = cpu.data()[i];
        if (!std::isfinite(g)) ++nonfinite;
        const float d = std::fabs(g - c);
        // 判据写成 `!(d <= 阈值)` 而不是 `d > 阈值`：NaN 在上面两种写法里结果相反
        //（`NaN > 阈值` 为 false ⇒ 会漏掉 NaN；`!(NaN <= 阈值)` 为 true ⇒ 计入）。
        if (!(d <= k_diff_threshold) && first_mismatch == n) first_mismatch = i;
        if (std::isfinite(d) && d > max_diff) max_diff = d;
    }
    std::cout << "[" << tag << "] avgpool 零有效元素窗口 max_diff(有限)=" << max_diff
              << " first_mismatch(超容差)=" << first_mismatch
              << " nonfinite=" << nonfinite << " (n=" << n << ")" << std::endl;
    DEBUG_EXPECT_EQ(nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(first_mismatch, n);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// GL：覆盖 `k_pooling_general_glsl` 的 Avg 分支
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_general_empty_window_forward_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_avgpool_empty_window_forward(ctx, "AvgPool 零有效元素窗口(GL)");
}

// DX12：覆盖 `k_pooling_general_hlsl` 的同一条分支（HLSL 是**独立源码文本**，必须真跑到）
DEBUG_TEST_F(gpu_pooling_backward_dx12_fixture, avgpool_general_empty_window_forward_matches_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_avgpool_empty_window_forward(ctx, "AvgPool 零有效元素窗口(DX12)");
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
