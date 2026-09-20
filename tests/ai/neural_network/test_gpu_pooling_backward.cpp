// test_gpu_pooling_backward.cpp - 池化算子 backward GPU/CPU 梯度对拍测试
//
// 验证：
// - MaxPool backward GPU 输出梯度与 CPU 参考一致
// - AvgPool backward GPU 输出梯度与 CPU 参考一致
// - 覆盖多种 kernel_size（2x2、3x3、5x5）
// - 覆盖带 padding 场景
// - 使用小输入，便于手工验证 CPU 参考正确性
// - 〔池化收口轮 / 任务 A〕**跨通道一致性**：同一实例状态下两条反向通道
//   （`run_gpu_backward` / `backward_gpu_tensor`）必须给出同一 `error_code`
//   —— 两条通道的驻留判据已合并到同一助手，本项是该不变量的回归保护
//   （用例 `backward_channel_guard_consistency_same_state`）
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
#include <string>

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
    //（`pooling_operator.cpp` MaxPool/AvgPool 两处 + `gpu_operator.h:99`（`72f1faea` 时点；现为 `:116`）缺省实现）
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
    //（MaxPool/AvgPool 两个 override + `gpu_operator.h:99`（`72f1faea` 时点；现为 `:116`）缺省实现）**全部直接 `return true`**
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
// `GpuOperator::run_gpu_forward`（`gpu_operator.h:78`，`72f1faea` 时点；现为 `:95`）**先**写 `gpu_input_cache_ = gpu_in`、
// **后**在 `:81`（`72f1faea` 时点；现为 `:98`）调 `forward_gpu_impl`；而 `gpu_output_cache_` 只在**成功**分支 `:85`（`72f1faea` 时点；现为 `:102`）写，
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
//
// 〔**2026-09-19 补正（池化收口轮 / 任务 A + 任务 B）**：上面「机理」段描述的是**改动前**的基类行为
//   （`gpu_output_cache_` 只在成功分支写、失败既不清也不置空）—— 其中「失败既不清也不置空」
//   **自本轮起为假**：`GpuOperator::run_gpu_forward` 已在**入口无条件失效** y（见 `gpu_operator.h`
//   的契约注释，任务 B）⇒「本轮新鲜 x + 上轮陈旧 y」这一缓存对在基类层面已被排除。
//   同时「本守卫」自任务 A 起**只有一处实现**（匿名命名空间的 `check_maxpool_backward_residency`
//   ④，两条通道共用）⇒ 本段所述判据的**代码位置**已不在 `backward_gpu_tensor` 内联处。
//   本用例**保留**（它仍是「同基数不同源 ⇒ 必须响亮失败」的唯一覆盖面），但其载重判据自 R1 起
//   如该用例内〔2026-09-19 补正〕所述已迁移为「缺前向 GPU 输出缓存守卫」。〕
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
    //    输入覆盖为 100 元素）
    //    〔**2026-09-19 补正（P4 返工轮 / R1）**：原断言 `gpu_output_cache().element_count() == 4`
    //      钉的是「非 GPU 出口**留下**上轮陈旧 y」这一**缺陷态**；R1 起非 GPU 出口会**释放** y 缓存
    //      ⇒ 现值 **0**。因此本条用例的载重判据由「驻留 y 同源守卫」**迁移为**「缺前向 GPU 输出缓存守卫」
    //      （两者同码 `unavailable`，判据强度不变）；「同源守卫」自身的分支经 `forward_device` 已**不可达**
    //      （详见 `check_maxpool_backward_residency` 的 ④ 注释与本文件
    //      `maxpool_same_cardinality_stale_output_cache_backward_fails_loudly`）。〕
    auto in2 = make_input({1, 4, 5, 5}, 11);
    auto f2 = op.forward_device(gpu::ComputeInput::from_cpu(in2, LayoutKind::image));
    DEBUG_EXPECT_TRUE(f2.ok());
    if (!f2.ok()) return;
    DEBUG_EXPECT_FALSE(f2.value().has_gpu());  // 布尔签名：确实回退成了 CPU 结果
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), static_cast<size_t>(100));
    DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(0));

    // ③ dy 元素数 = bc*OH*OW = 4*2*2 = 16 ⇒ **恰好穿过**既有「dy 元素数 vs 前向几何」守卫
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
// dX 对拍统计（P4 修复轮新增用例共用）
//
// 可观测签名（三条，均**不**依赖 `max_diff` 孤证）：
//   ① `first_mismatch` —— 位置是否错；
//   ② `nonzero_cpu/gpu` —— 散射式反向里「散到几个位置」是离散量：少散/多散/散错都会立刻改变它；
//   ③ `max_abs_cpu/gpu` —— 识别「**倍化**」形态（DX12 实测为精确 2×，见 I-2 用例）。
// 反面参考：`max_diff` **无法**区分「真 GPU 算错」与「静默回退 CPU 后本来就对」，故每条用例
// 都必须另配布尔签名（`ok()` / `has_gpu()` / `error()`）。
// ==============================================================================
struct dx_cmp_result {
    size_t n = 0;
    size_t nonzero_cpu = 0;
    size_t nonzero_gpu = 0;
    size_t first_mismatch = 0;
    float max_diff = 0.0f;
    float max_abs_cpu = 0.0f;
    float max_abs_gpu = 0.0f;
    bool size_mismatch = false;
};

static dx_cmp_result dx_compare(const Tensor& cpu, const float* gpu, size_t n_gpu) {
    dx_cmp_result c;
    c.n = cpu.size();
    c.first_mismatch = c.n;
    if (n_gpu != c.n) {
        c.size_mismatch = true;
        return c;
    }
    for (size_t i = 0; i < c.n; ++i) {
        const float cv = cpu.data()[i];
        const float gv = gpu[i];
        if (cv != 0.0f) ++c.nonzero_cpu;
        if (gv != 0.0f) ++c.nonzero_gpu;
        c.max_abs_cpu = std::max(c.max_abs_cpu, std::fabs(cv));
        c.max_abs_gpu = std::max(c.max_abs_gpu, std::fabs(gv));
        const float d = std::fabs(gv - cv);
        // `!(d <= 阈值)` 而非 `d > 阈值`：NaN 在前者计入、在后者被漏掉
        if (!(d <= k_diff_threshold) && c.first_mismatch == c.n) c.first_mismatch = i;
        if (d > c.max_diff) c.max_diff = d;
    }
    return c;
}

static void dx_print(const char* tag, const dx_cmp_result& c) {
    std::cout << "[" << tag << "] 非零=" << c.nonzero_gpu << "/" << c.n
              << " (CPU 参考=" << c.nonzero_cpu << ")"
              << " first_mismatch=" << c.first_mismatch
              << " max_diff=" << c.max_diff
              << " max|CPU dX|=" << c.max_abs_cpu
              << " max|GPU dX|=" << c.max_abs_gpu << std::endl;
}

// ==============================================================================
// P4 修复轮 / I-3：**旧通道**（`run_gpu_backward` → `backward_gpu_impl`）的驻留缓存守卫
//
// ── 取证（逐行核对 `pooling_operator.cpp`，非推断）──
// P3 只给**新**通道（`backward_gpu_tensor`）加了守卫；两个**旧**通道只是原样转调自由函数
//（`maxpool_backward_gpu_impl` / `avgpool_backward_gpu_impl`），而这两个自由函数内部
// **既没有**「dy 元素数 vs `bc*oh*ow`」尺寸守卫，**也没有**「驻留 y 同源」守卫，
// **更没有**几何守卫 ⇒ 冷实例（`out_h_ == out_w_ == 0`）上自身的除法是**整数除零**。
// 实测（本轮探针，GL 后端）：`AvgPoolOperator` 冷实例调用 `run_gpu_backward` 使进程 **CRASHED**。
//
// ── 为什么判据只能是 `ok()/error()`，不能是 `max_diff` ──
// 没有守卫时的退化形态是「`ok()==true` + dX **全零**」（陈旧 y 与新鲜 x 几乎不相等 ⇒
// 反向核一次原子加都不执行），而「全零」本身是合法梯度值 ⇒ 数值断言对它零区分力。
// 本用例因此以 `!ok()` + `error()==unavailable` 为载重断言；
// 反面（未拦截时）的**精确红签名**由 `else` 分支打印（success + 非零=0）。
//
// ── 正例对照 ──
// 守卫不得误拒合法同源流程 ⇒ 见 `maxpool_old_channel_valid_residency_still_runs_on_gpu`。
// ⚠️ 该对照**必要**：既有 `run_maxpool_backward_compare` 在 `run_gpu_backward` 失败时会走
// 「回退 CPU 验证」分支并照样绿 ⇒ 光看既有 4 条用例无法发现「旧通道被守卫整体拒之门外」。
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_old_channel_stale_output_cache_backward_fails_loudly) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // CPU 参考（同一 in2/grad）：未拦截时 dX 应当与之接近/全零，用于打印红签名
    auto in2 = make_input({1, 4, 5, 5}, 11);
    auto grad = make_input({1, 4, 2, 2}, 99);
    operators::MaxPoolOperator op_cpu(2, 2, 0);
    auto cpu_f = op_cpu.forward(in2);
    auto cpu_b = op_cpu.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_f.ok() && cpu_b.ok());
    if (!cpu_b.ok()) return;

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
    //    输入覆盖为 100 元素）
    //    〔**2026-09-19 补正（P4 返工轮 / R1）**：原断言 `gpu_output_cache().element_count() == 4`
    //      钉的是缺陷态（非 GPU 出口留下上轮 y）；R1 起该出口**释放** y 缓存 ⇒ 现值 **0**，
    //      载重判据由「同源守卫」迁移为「缺缓存守卫」（同码 `unavailable`）。〕
    auto f2 = op.forward_device(gpu::ComputeInput::from_cpu(in2, LayoutKind::image));
    DEBUG_EXPECT_TRUE(f2.ok());
    if (!f2.ok()) return;
    DEBUG_EXPECT_FALSE(f2.value().has_gpu());  // 布尔签名：确实回退成了 CPU 结果
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), static_cast<size_t>(100));
    DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(0));

    // ③ dy 元素数 = bc*OH*OW = 4*2*2 = 16 ⇒ **恰好穿过**「dy vs 前向几何」尺寸守卫
    //    ⇒ 这条用例唯一能拦下它的就是「驻留 y 同源」守卫
    //    〔**2026-09-19 补正（P4 收尾轮 / T1·R6 fail）**：上句**自 R1（`aa40a26b`）起已为假** ——
    //      实际拦下本用例的**不是**「驻留 y 同源」守卫（其判据是**基数相等**；且此处 y 已在 ② 被
    //      R1 清空 ⇒ 该分支**根本不被求值**），而是**缺缓存守卫**：
    //      `pooling_operator.cpp:439`（时点 = `d5fecf8b`）的
    //      `if (!input_cache.has_gpu_buffer() || !output_cache.has_gpu_buffer())` —— 它在
    //      `check_maxpool_backward_residency` 里位于**基数/同源守卫之前**（① 在 ④ 之前，
    //      ① = `:439-443`、④ = `:471-477`）。
    //      **实测 stdout（本会话实跑，GL 后端，逐字）**：
    //        `[旧通道 MaxPool 驻留输出缓存陈旧] 响亮失败: MaxPool backward GPU: 缺少前向 GPU 输入/输出缓存`
    //      （**不是**「驻留 y 元素数 4 ≠ 16」）。该实测与上方
    //      `maxpool_stale_output_cache_backward_fails_loudly` 的〔2026-09-19 补正（P4 返工轮 / R1）〕
    //      「载重判据由『同源守卫』**迁移为**『缺前向 GPU 输出缓存守卫』」**互相印证**，
    //      原句（撰写于 R1 之前）与本补正**不再矛盾**；原句保留仅为存史。〕
    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;

    auto r = gop->run_gpu_backward(grad);
    // 载重断言（布尔签名）：**没有**守卫时这里是 ok()==true（dX 全零；陈旧 y 元素数不足时还是越界读）
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[旧通道 MaxPool 驻留输出缓存陈旧] 响亮失败: " << r.message() << std::endl;
    } else {
        // 红签名（守卫被停用时的形态）：success + dX 全零
        dx_cmp_result c = dx_compare(cpu_b.value(), r.value().values().data(), r.value().size());
        std::cout << "[旧通道 MaxPool 驻留输出缓存陈旧] ⚠️ 未拦截：run_gpu_backward 返回了 success"
                  << std::endl;
        dx_print("旧通道 MaxPool 驻留输出缓存陈旧(未拦截)", c);
    }
}

// 冷实例（从未前向）调用旧通道：几何缓存全 0。修复前该场景下自由函数内的除法是整数除零
//（MaxPool 侧实测侥幸只返回失败；AvgPool 侧实测 **CRASHED**，见下一个用例）。
// 本用例钉住「必须返回 failure 且 error==unavailable（= 交调用方回退 CPU）」，而不是 UB。
// ⚠️ 覆盖率诚实说明：MaxPool 的守卫顺序是「缺缓存」先于「几何」⇒ 本用例实际命中的是**缓存守卫**，
//    几何守卫在 MaxPool 这条路径上**单独不可触达**（防线内的不可达分支，零覆盖）。
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_old_channel_cold_instance_backward_fails_loudly) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto grad = make_input({1, 2, 3, 3}, 37);

    operators::MaxPoolOperator op(2, 2, 0);
    op.set_compute_device(compute::compute_device::RHI);
    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;

    auto r = gop->run_gpu_backward(grad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[旧通道 MaxPool 冷实例] 响亮失败: " << r.message() << std::endl;
    } else {
        dx_print("[旧通道 MaxPool 冷实例] ⚠️ 未拦截", dx_compare(grad, r.value().values().data(),
                                                                 r.value().size()));
    }
}

// 同上，AvgPool 侧：**实测修复前 CRASHED**（整数除零 ⇒ #DE），是本轮最高价值的一条回归。
// 与 MaxPool 的差别：AvgPool 旧通道的守卫不要求「输入缓存存在」（自由函数不读它）⇒ 本用例
// 命中的是**几何守卫**（消息「前向几何缓存缺失」），即整数除零的直接入口守卫。
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_old_channel_cold_instance_backward_fails_loudly) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto grad = make_input({1, 2, 3, 3}, 37);

    operators::AvgPoolOperator op(2, 2, 0);
    op.set_compute_device(compute::compute_device::RHI);
    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;

    auto r = gop->run_gpu_backward(grad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[旧通道 AvgPool 冷实例（修复前 CRASHED）] 响亮失败: " << r.message() << std::endl;
    } else {
        dx_print("[旧通道 AvgPool 冷实例] ⚠️ 未拦截", dx_compare(grad, r.value().values().data(),
                                                                r.value().size()));
    }
}

// 尺寸守卫（AvgPool 旧通道）：dy 的元素数与前向几何不自洽时必须拒绝。
// 构造：前向 [1,2,6,6] k=2/s=2/p=0 ⇒ out=[1,2,3,3]、驻留 x 推出 B*C=2；
// 传入 16 元素的 dy（4*2*2）⇒ `4*2*2=16` 与 `16/9` 不自洽 ⇒ 必须 invalid_argument。
// 修复前：自由函数按 `bc = 16/9 = 1` 自己推算几何 ⇒ 用错几何算出**返回 success 的错值**。
// ⚠️ 口径：本项属 **guard-only（防护性）** —— 未找到生产链上 dy 与几何不一致的调用方。
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_old_channel_mismatched_gradient_backward_fails_loudly) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::AvgPoolOperator op(2, 2, 0);
    op.set_compute_device(compute::compute_device::RHI);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(make_input({1, 2, 6, 6}, 21),
                                                            LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    DEBUG_EXPECT_TRUE(fwd.value().has_gpu());
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), static_cast<size_t>(72));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;

    auto grad_bad = make_input({1, 4, 2, 2}, 55);   // 16 元素；几何要求 2*3*3=18 或 72 才自洽
    auto r = gop->run_gpu_backward(grad_bad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::invalid_argument));
        std::cout << "[旧通道 AvgPool dy 与几何不自洽] 响亮失败: " << r.message() << std::endl;
    } else {
        std::cout << "[旧通道 AvgPool dy 与几何不自洽] ⚠️ 未拦截：返回 success，dX 元素数="
                  << r.value().size() << std::endl;
    }
}

// ── I-3 正例对照：守卫**不得**误拒合法同源流程 ──
// 覆盖 `run_maxpool_backward_compare` 使用的全部 4 组几何（2x2 / 3x3s3p0 / 5x5s5p0 / 3x3s1p1）。
// 布尔签名：前向 `has_gpu()`=1 **且** 旧通道 `run_gpu_backward().ok()`=true（= 真跑 GPU 反向）。
// 为什么这条对照不能省：既有 4 条用例在旧通道失败时会静默走「回退 CPU 验证」分支并照样绿
//（该分支打印 `MaxPool backward CPU-only`），所以「守卫把旧通道整体拒之门外」**不会**被它们发现。
static void check_old_channel_valid_residency(compute::compute_context& /*ctx*/, const char* tag,
                                             size_t k, size_t s, size_t p,
                                             const std::vector<size_t>& shape) {
    std::vector<size_t> out_shape = shape;
    for (size_t d = 2; d < shape.size(); ++d)
        out_shape[d] = (shape[d] + 2 * p - k) / s + 1;
    auto in = make_input(shape, 42);
    auto grad = make_input(out_shape, 99);

    operators::MaxPoolOperator op_cpu(k, s, p);
    auto cf = op_cpu.forward(in);
    auto cb = op_cpu.backward(grad);
    DEBUG_EXPECT_TRUE(cf.ok() && cb.ok());
    if (!cb.ok()) return;

    operators::MaxPoolOperator op(k, s, p);
    op.set_compute_device(compute::compute_device::RHI);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    DEBUG_EXPECT_TRUE(fwd.value().has_gpu());    // 布尔签名 ①：前向真跑 GPU

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->run_gpu_backward(grad);
    // 布尔签名 ②：守卫**没有**误拒（旧通道确实跑起来了）
    DEBUG_EXPECT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[" << tag << "] ⚠️ 合法同源流程被守卫误拒: " << r.message() << std::endl;
        return;
    }
    dx_cmp_result c = dx_compare(cb.value(), r.value().values().data(), r.value().size());
    dx_print(tag, c);
    DEBUG_EXPECT_EQ(c.first_mismatch, c.n);
    DEBUG_EXPECT_TRUE(c.max_diff < k_diff_threshold);
}

DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_old_channel_valid_residency_still_runs_on_gpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_old_channel_valid_residency(ctx, "旧通道正例 2x2 s=2 p=0", 2, 2, 0, {1, 2, 6, 6});
    check_old_channel_valid_residency(ctx, "旧通道正例 3x3 s=3 p=0", 3, 3, 0, {1, 2, 9, 9});
    check_old_channel_valid_residency(ctx, "旧通道正例 5x5 s=5 p=0", 5, 5, 0, {1, 2, 10, 10});
    check_old_channel_valid_residency(ctx, "旧通道正例 3x3 s=1 p=1", 3, 1, 1, {1, 2, 6, 6});
}

// ==============================================================================
// P4 修复轮 / I-2：DX12 池化**反向**后端门禁（只挡反向，绝不挡前向）
//
// ── 实测（本机 RTX 5060 Laptop，DX12；GL 同批 13 组全部与 CPU 一致）──
// 13 组几何 × 2 条通道 × 2 个算子（Max/Avg）**全部**与 CPU 不符，且**与几何无关**：
//   · Max k=2/s=2/p=0（**无写竞争**，每个输入只属于一个窗口）：max|CPU dX|=9.91 → max|GPU dX|=**19.82 = 2×**；
//     k=3/s=3/p=0、k=5/s=5/p=0 同为**精确 2×**；Avg 全部组合同为精确 2×
//     （k=2/s=2/p=0：2.4775 → 4.955）；
//   · 重叠窗口（s<k）除倍化外还有额外交互（Max k=3/s=1/p=1：47.07 → 56.13）。
// ⇒ 不存在「实测安全几何」可分档（**推翻了本项任务的前提**：D5 的暴露面不是「非 2x2 才错」，
//   而是「DX12 上所有池化反向都错」，AvgPool 同样在内、2x2 在 A3 之前就已可达）
// ⇒ 门禁按**后端**施加（`pooling_gpu_backward_trusted_on_active_backend()`），不按 (k,s,p) 枚举。
//
// ── 判据（三条，均非 `max_diff` 孤证）──
//   ① 布尔签名：两条反向通道都必须 `!ok()` 且 `error()==unavailable`（门禁生效）；
//   ② 布尔签名：前向 `has_gpu()`=1（**前向门禁未被误伤** —— 这是 P4/A3 的全部意义）；
//   ③ 回退数值：AvgPool 走**真实**回退链（GPU 前向 → `sync_cpu_backward_cache_from_gpu()` →
//      `backward()`）后与 CPU 参考逐位一致（`first_mismatch==n`）。
//      MaxPool 侧**没有**可用回退（GPU 前向清空了 argmax 索引 = D3 契约）⇒ 改用
//      「`backward()` 必须**响亮失败**」作判据：拒绝走 GPU 后的 CPU 路径不会静默产出错值。
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_dx12_fixture, pooling_backward_refused_on_dx12_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // ── ① MaxPool：SPPF 生产同型 (k=5,s=1,p=2)：前向仍走 GPU、反向被拒绝 ──
    {
        const size_t k = 5, s = 1, p = 2;
        auto in = make_input({1, 8, 8, 8}, 31);
        auto grad = make_input({1, 8, 8, 8}, 37);   // (8 + 4 - 5)/1 + 1 = 8 ⇒ 保尺寸

        operators::MaxPoolOperator op_cpu(k, s, p);
        DEBUG_EXPECT_TRUE(op_cpu.forward(in).ok());
        auto cb = op_cpu.backward(grad);
        DEBUG_EXPECT_TRUE(cb.ok());
        if (!cb.ok()) return;

        operators::MaxPoolOperator op(k, s, p);
        op.set_compute_device(compute::compute_device::RHI);
        auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
        DEBUG_EXPECT_TRUE(fwd.ok());
        if (!fwd.ok()) return;
        // ② 布尔签名：**非 2x2 前向仍走 GPU**（门禁只挡反向）
        DEBUG_EXPECT_TRUE(fwd.value().has_gpu());

        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;

        // ① 布尔签名：旧通道被拒
        auto r_old = gop->run_gpu_backward(grad);
        DEBUG_EXPECT_FALSE(r_old.ok());
        if (!r_old.ok()) {
            DEBUG_EXPECT_EQ(static_cast<int>(r_old.error()),
                            static_cast<int>(mylib::error_code::unavailable));
            std::cout << "[DX12 MaxPool(5,1,2) 旧通道] 门禁拒绝: " << r_old.message() << std::endl;
        } else {
            dx_print("[DX12 MaxPool(5,1,2) 旧通道] ⚠️ 门禁未生效（预期: 精确 2× 偏差）",
                     dx_compare(cb.value(), r_old.value().values().data(), r_old.value().size()));
        }

        // ① 布尔签名：新通道被拒
        gpu::GpuTensor gg;
        DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gg, grad));
        auto r_tensor = gop->backward_gpu_tensor(gg);
        DEBUG_EXPECT_FALSE(r_tensor.ok());
        if (!r_tensor.ok()) {
            DEBUG_EXPECT_EQ(static_cast<int>(r_tensor.error()),
                            static_cast<int>(mylib::error_code::unavailable));
            std::cout << "[DX12 MaxPool(5,1,2) 新通道] 门禁拒绝: " << r_tensor.message() << std::endl;
        }

        // ③ MaxPool 的 CPU 路径在 GPU 前向后**必须响亮失败**（D3：argmax 索引不可从 GPU 反推），
        //    即「拒绝走 GPU」不会换来一条静默全零的假回退。
        op.sync_cpu_backward_cache_from_gpu();
        auto bwd = op.backward(grad);
        DEBUG_EXPECT_FALSE(bwd.ok());
        if (!bwd.ok()) {
            std::cout << "[DX12 MaxPool(5,1,2)] 回退路径响亮失败（D3 契约）: " << bwd.message()
                      << std::endl;
        } else {
            dx_print("[DX12 MaxPool(5,1,2)] ⚠️ 回退路径返回 success（应响亮失败）",
                     dx_compare(cb.value(), bwd.value().values().data(), bwd.value().size()));
        }
    }

    // ── ① AvgPool：门禁拒绝 + **真实** CPU 回退链与 CPU 参考一致 ──
    {
        const size_t k = 3, s = 3, p = 0;   // 2x2 以外的最简单非重叠几何
        auto in = make_input({1, 2, 9, 9}, 21);
        auto grad = make_input({1, 2, 3, 3}, 99);

        operators::AvgPoolOperator op_cpu(k, s, p);
        DEBUG_EXPECT_TRUE(op_cpu.forward(in).ok());
        auto cb = op_cpu.backward(grad);
        DEBUG_EXPECT_TRUE(cb.ok());
        if (!cb.ok()) return;

        operators::AvgPoolOperator op(k, s, p);
        op.set_compute_device(compute::compute_device::RHI);
        auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
        DEBUG_EXPECT_TRUE(fwd.ok());
        if (!fwd.ok()) return;
        DEBUG_EXPECT_TRUE(fwd.value().has_gpu());   // 前向仍走 GPU

        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;

        auto r_old = gop->run_gpu_backward(grad);
        DEBUG_EXPECT_FALSE(r_old.ok());
        if (!r_old.ok()) {
            DEBUG_EXPECT_EQ(static_cast<int>(r_old.error()),
                            static_cast<int>(mylib::error_code::unavailable));
            std::cout << "[DX12 AvgPool(3,3,0) 旧通道] 门禁拒绝: " << r_old.message() << std::endl;
        } else {
            dx_print("[DX12 AvgPool(3,3,0) 旧通道] ⚠️ 门禁未生效（预期: 精确 2× 偏差）",
                     dx_compare(cb.value(), r_old.value().values().data(), r_old.value().size()));
        }

        gpu::GpuTensor gg;
        DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gg, grad));
        auto r_tensor = gop->backward_gpu_tensor(gg);
        DEBUG_EXPECT_FALSE(r_tensor.ok());
        if (!r_tensor.ok()) {
            DEBUG_EXPECT_EQ(static_cast<int>(r_tensor.error()),
                            static_cast<int>(mylib::error_code::unavailable));
            std::cout << "[DX12 AvgPool(3,3,0) 新通道] 门禁拒绝: " << r_tensor.message() << std::endl;
        }

        // ③ 真实回退链：GPU 前向驻留 → sync 取回 CPU 反向缓存 → CPU backward ⇒ 必须与参考一致
        //    （AvgPool 反向不需要 argmax ⇒ 与 MaxPool 的语义不对称，这条链是**可用且正确**的）
        op.sync_cpu_backward_cache_from_gpu();
        auto bwd = op.backward(grad);
        DEBUG_EXPECT_TRUE(bwd.ok());
        if (!bwd.ok()) {
            std::cout << "[DX12 AvgPool(3,3,0)] 回退 CPU 反向失败: " << bwd.message() << std::endl;
            return;
        }
        dx_cmp_result c = dx_compare(cb.value(), bwd.value().values().data(), bwd.value().size());
        dx_print("DX12 AvgPool(3,3,0) 门禁后回退 CPU", c);
        DEBUG_EXPECT_EQ(c.first_mismatch, c.n);
        DEBUG_EXPECT_TRUE(c.max_diff < k_diff_threshold);
    }
}

// ==============================================================================
// 【R1（P4 返工轮）】**基数相同但来源不同**的陈旧 y —— 守卫零区分力，须由
// `MaxPoolOperator::forward_device` 的非 GPU 出口清 `gpu_output_cache_` 堵住
//
// 构造（规格门静态论证 → 本轮**实测复现**）：
//   ① 同一 `(2,2,0)` 实例：`forward_device([1,4,4,4])` 成功 ⇒ y = 4*2*2 = **16** 元素；
//   ② 再 `forward_device([1,4,5,4])`：H=5 为奇数 ⇒ 2x2 快路径拒绝（`pooling_operator.cpp:109-113`）
//      ⇒ **CPU 回退**；而 `derive_out_hw` 已在尝试前把 `out_h_/out_w_` 写成 2/2；
//   ③ dy = `[1,4,2,2]` = 16 元素 ⇒ `bc = 80/(5*4) = 4`、`bc*oh*ow = 4*2*2 = 16` ⇒
//      **尺寸守卫（`16 == dy.size()`）与「同源」守卫（`y.count 16 == 16`）双双通过** ⇒
//      反向核按 `x[in_idx] == y[out_idx]` 用**陈旧 y** 定位 argmax ⇒ 新鲜 x 与陈旧 y 恒不相等
//      ⇒ 一次原子加都不执行 ⇒ **success + 全零 dX**（本仓最坏形态：静默错值 + 不回退 CPU）。
//
// ── 零区分力说明（必须随用例一起读）──
// 本构造证明「驻留 y 同源」守卫的实际判据是**基数相等**而**不是来源同一** ⇒ 守卫**拦不住**它；
// 唯一有效处置是 R1：`forward_device` 的**三条**非 GPU 出口同时清 `gpu_output_cache_`
//（① `!in.has_cpu()` 出口 / ② CPU `forward()` 失败出口 / ③ CPU 回退成功出口 —— 逐条对应
//  `pooling_operator.cpp` 的 `MaxPoolOperator::forward_device`，三者**都**在该函数返回前清 y 缓存）
// ⇒ 该场景退化为「缺 y 缓存」⇒ 两条反向入口都**响亮失败**（`unavailable`）。
//
// 载重判据（布尔签名，非 `max_diff`）：两条反向入口的 `!ok()`；修复前的红签名由 `else` 分支打印。
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, maxpool_same_cardinality_stale_output_cache_backward_fails_loudly) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // CPU 参考（同一 in2/grad、走**纯 CPU** 实例）：用于打印「未拦截」时的对照
    auto in2 = make_input({1, 4, 5, 4}, 11);
    auto grad = make_input({1, 4, 2, 2}, 99);
    operators::MaxPoolOperator op_cpu(2, 2, 0);
    auto cpu_f = op_cpu.forward(in2);
    auto cpu_b = op_cpu.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_f.ok() && cpu_b.ok());
    if (!cpu_b.ok()) return;
    // dX 的形状是**输入**形状 `[1,4,5,4]`（80 元素），其中 16 个非零（4 通道 × 4 个输出位置各散一次）
    DEBUG_EXPECT_EQ(cpu_b.value().size(), static_cast<size_t>(80));
    {   // 非零计数也是可观测签名（位置类：散射式反向里「散到几个位置」是离散量）
        size_t nz = 0;
        for (size_t i = 0; i < cpu_b.value().size(); ++i) {
            if (cpu_b.value().data()[i] != 0.0f) ++nz;
        }
        DEBUG_EXPECT_EQ(nz, static_cast<size_t>(16));
    }

    operators::MaxPoolOperator op(2, 2, 0);
    op.set_compute_device(compute::compute_device::RHI);

    // ① 第一次前向成功 ⇒ y 卡在 16 元素
    auto in1 = make_input({1, 4, 4, 4}, 7);
    auto f1 = op.forward_device(gpu::ComputeInput::from_cpu(in1, LayoutKind::image));
    DEBUG_EXPECT_TRUE(f1.ok());
    if (!f1.ok()) return;
    DEBUG_EXPECT_TRUE(f1.value().has_gpu());
    DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(16));

    // ② 第二次前向：H=5 奇数 ⇒ 快路径拒绝 ⇒ CPU 回退（出口必须清 y 缓存）
    auto f2 = op.forward_device(gpu::ComputeInput::from_cpu(in2, LayoutKind::image));
    DEBUG_EXPECT_TRUE(f2.ok());
    if (!f2.ok()) return;
    DEBUG_EXPECT_FALSE(f2.value().has_gpu());   // 布尔签名：确实回退成了 CPU 结果
    // ⭐ 载重断言（R1 的核心）：非 GPU 出口必须已释放 y 缓存 —— 否则下方反向会静默全零
    DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(0));
    // x 缓存仍是**本轮新鲜**输入（由 run_gpu_forward 写入）⇒ 不参与本缺口，无需清理
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), static_cast<size_t>(80));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;

    // ③ 旧通道：dy 元素数 16 == bc*oh*ow == 陈旧 y 的基数 ⇒ 两条守卫都拦不住
    auto r_old = gop->run_gpu_backward(grad);
    DEBUG_EXPECT_FALSE(r_old.ok());
    if (!r_old.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r_old.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[基数相同/陈旧 y · 旧通道] 响亮失败: " << r_old.message() << std::endl;
    } else {
        dx_print("[基数相同/陈旧 y · 旧通道] ⚠️ 未拦截（预期: success + 全零 dX）",
                 dx_compare(cpu_b.value(), r_old.value().values().data(), r_old.value().size()));
    }

    // ③' 新通道：同样必须响亮失败
    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, grad));
    auto r_new = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_FALSE(r_new.ok());
    if (!r_new.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r_new.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[基数相同/陈旧 y · 新通道] 响亮失败: " << r_new.message() << std::endl;
    } else {
        gpu::GpuTensor dl = r_new.value().share_buffer();
        ctx.download_from_gpu(dl);
        dx_print("[基数相同/陈旧 y · 新通道] ⚠️ 未拦截（预期: success + 全零 dX）",
                 dx_compare(cpu_b.value(), dl.host_data().data(), dl.host_data().size()));
    }
}

// ==============================================================================
// 【R1 对照（P4 返工轮）】**同一「基数相同 + 上轮 y 残留」场景在 AvgPool 上不产生错值** ——
// 用以实证「该缺口不适用 AvgPool ⇒ AvgPool 零改动」的结论（不是为对称而改）。
//
// 静态取证（本文件 `pooling_operator.cpp` 的 bind 点，逐行核对）：
//   · MaxPool 反向**两条**入口都绑 4 个缓冲 `dy=0, x=1, **y=2**, dx=3`（旧通道 `:313-318`、
//     新通道 `:1067-1071`）⇒ 核内读 y；
//   · AvgPool 反向**两条**入口只绑 2 个 `dy=0, dx=1`（`:394-395` / `:1486-1488`）⇒ **从不读 y**
//    （与 `AvgPoolOperator::backward_gpu_tensor` 上方的既有注释「AvgPool 反向**不需要**前向输出缓存
//     （无 argmax）」一致）。
// 因此本用例**预期成功且数值正确**（与 MaxPool 同场景的「响亮失败」形成对照）。
// 可观测签名：`ok()==true` + 与 CPU 参考逐元素一致（`first_mismatch == n`），并打印 `max|dX|` 量级。
// ==============================================================================
DEBUG_TEST_F(gpu_pooling_backward_fixture, avgpool_same_cardinality_scenario_backward_still_correct) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in2 = make_input({1, 4, 5, 4}, 11);
    auto grad = make_input({1, 4, 2, 2}, 99);

    operators::AvgPoolOperator op_cpu(2, 2, 0);
    auto cpu_f = op_cpu.forward(in2);
    auto cpu_b = op_cpu.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_f.ok() && cpu_b.ok());
    if (!cpu_b.ok()) return;

    operators::AvgPoolOperator op(2, 2, 0);
    op.set_compute_device(compute::compute_device::RHI);

    // ① 成功一次（GPU）⇒ y 缓存被写入；② 再前向（H=5 奇数 ⇒ 快路径拒绝）⇒ CPU 回退
    auto f1 = op.forward_device(gpu::ComputeInput::from_cpu(make_input({1, 4, 4, 4}, 7),
                                                           LayoutKind::image));
    DEBUG_EXPECT_TRUE(f1.ok());
    if (!f1.ok()) return;
    DEBUG_EXPECT_TRUE(f1.value().has_gpu());
    auto f2 = op.forward_device(gpu::ComputeInput::from_cpu(in2, LayoutKind::image));
    DEBUG_EXPECT_TRUE(f2.ok());
    if (!f2.ok()) return;
    DEBUG_EXPECT_FALSE(f2.value().has_gpu());   // 布尔签名：CPU 回退

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->run_gpu_backward(grad);      // 旧通道（证明该通道在 AvgPool 上依旧可用）
    DEBUG_EXPECT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[AvgPool 同场景] 反向失败: " << r.message() << std::endl;
        return;
    }
    dx_cmp_result c = dx_compare(cpu_b.value(), r.value().values().data(), r.value().size());
    dx_print("AvgPool 同场景（不绑 y ⇒ 不受陈旧 y 影响）", c);
    DEBUG_EXPECT_EQ(c.first_mismatch, c.n);
    DEBUG_EXPECT_TRUE(c.max_diff < k_diff_threshold);
}

// ==============================================================================
// 【池化收口轮 / 任务 A】**跨通道一致性**：同一实例状态下两条反向通道必须给出同一 `error_code`
//
// 背景（任务 A 的改动）：同一组驻留判据原先在**两处**各写一遍（旧通道调
// `check_maxpool_backward_residency` / `check_avgpool_backward_residency`，新通道内联同码守卫），
// 同步责任只写在注释里 ⇒ 将来只改一份会让两条通道对**同一状态**给出**不同**结论
// （一条拒绝、另一条静默走错值）。本轮把两条通道合并到同一助手后，本用例是这条不变量的
// **唯一观测点**：状态矩阵（每个状态各自构造在**独立实例**上）——
//   ① **冷实例**（从未前向）：两条通道都必须拒绝（`unavailable`）；
//   ② **缺 y**（曾 GPU 成功过、本轮 CPU 回退 ⇒ R1 + 基类入口失效后 y 为空）：`unavailable`；
//   ③ **dy 与几何不匹配**：`invalid_argument`；
//   ④ **y 基数与本次几何不同源**：`unavailable`（唯一能打到助手 ④ 的构造，见下）。
// 判据一律是 `error_code`（**不是** `max_diff`，也不是消息文本）；消息另作二级断言（见 `expect_same_message`）。
//
// ── ④ 的构造法（**当前唯一可达路径**，须随本用例一起读）──
// 基类入口失效（任务 B）+ R1 之后，「经 `forward_device` 的出口」已无法留下「y 非空但与本次几何
// 不同源」的状态（非 GPU 出口必清 y、成功出口必覆写 y）⇒ 本状态走**纯 CPU 前向**构造：
//   `forward_device([1,4,4,4])`（GPU 成功 ⇒ x=64、y=16、out=2/2）
//   再直接调 `op.forward([1,4,6,6])` —— 纯 CPU 口**不触碰 GPU 缓存**（只写 `cached_input_` /
//   `cached_max_indices_` / `out_h_/out_w_`）⇒ 状态 =（x=64、y=16、out=3/3）
//   ⇒ 助手 ③ 用 `bc = 64/(4*4) = 4`、`bc*oh*ow = 36`，传 36 元素的 dy ⇒ ③ 通过、**④ 命中**（y=16 ≠ 36）。
// ⚠️ 该构造同时是一条**反面证据**：纯 CPU 前向仍能留下陈旧缓存对（基类入口失效覆盖不到它 ——
//    见 `gpu_operator.h` 契约注释里点明的例外）⇒ 助手 ④ 必须继续保留作纵深防御。
// ==============================================================================
struct channel_outcome {
    bool ok = false;
    int err = 0;
    std::string msg = "(ok)";
};

// 旧通道探针（CPU 梯度进出）：`run_gpu_backward` → `backward_gpu_impl`
static channel_outcome probe_old_channel(gpu::GpuOperator* gop, const Tensor& dy) {
    channel_outcome c;
    auto r = gop->run_gpu_backward(dy);
    c.ok = r.ok();
    if (r.ok()) return c;   // ok 时不读 message（result 的 message 只在 failure 下有定义）
    c.err = static_cast<int>(r.error());
    c.msg = r.message();
    return c;
}

// 新通道探针（GPU 张量进出）：`backward_gpu_tensor`
static channel_outcome probe_new_channel(gpu::GpuOperator* gop, compute::compute_context& ctx,
                                         const Tensor& dy) {
    channel_outcome c;
    gpu::GpuTensor g;
    if (!to_gpu_tensor(ctx, g, dy)) {   // dy 上传失败 ⇒ 本探针无效（-1 不会与任何 error_code 撞上）
        c.err = -1;
        c.msg = "(dy 上传失败，探针无效)";
        return c;
    }
    auto r = gop->backward_gpu_tensor(g);
    c.ok = r.ok();
    if (r.ok()) return c;
    c.err = static_cast<int>(r.error());
    c.msg = r.message();
    return c;
}

// 断言两条通道对同一状态给出同一结论。
// `expect_same_message` 只对**四条驻留判据**路径为真（两条通道跑同一助手 ⇒ 消息同源）；
// 入口**专有前提**（如 AvgPool 新通道的「必须有 x」）不在其中 ⇒ 那种状态只断言 `error_code`。
static void assert_channels_agree(const char* tag, const channel_outcome& o,
                                  const channel_outcome& n, bool expect_same_message) {
    std::cout << "[" << tag << "] 旧通道: ok=" << o.ok << " err=" << o.err << " msg=\"" << o.msg
              << "\" | 新通道: ok=" << n.ok << " err=" << n.err << " msg=\"" << n.msg << "\""
              << std::endl;
    DEBUG_EXPECT_EQ(static_cast<int>(o.ok), static_cast<int>(n.ok));
    DEBUG_EXPECT_EQ(o.err, n.err);   // ⭐ 载重断言：同一状态 ⇒ 同一 error_code
    if (expect_same_message) {
        // 用 `==` 而不是 `DEBUG_EXPECT_EQ`：后者走 `debug_test_to_string` 字符串化，
        // 对 std::string 不是逐字比较（本仓框架陷阱）
        DEBUG_EXPECT_TRUE(o.msg == n.msg);
    }
}

DEBUG_TEST_F(gpu_pooling_backward_fixture, backward_channel_guard_consistency_same_state) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // ── ① MaxPool 冷实例：从未前向（缓存全空、几何全 0）──
    {
        operators::MaxPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;
        auto dy = make_input({1, 2, 3, 3}, 37);
        auto o = probe_old_channel(gop, dy);
        auto n = probe_new_channel(gop, ctx, dy);
        assert_channels_agree("跨通道/冷实例(MaxPool)", o, n, /*expect_same_message=*/true);
        DEBUG_EXPECT_EQ(o.err, static_cast<int>(mylib::error_code::unavailable));
    }

    // ── ② MaxPool 缺 y：曾 GPU 成功过 ⇒ 再 CPU 回退（非 GPU 出口清 y）──
    {
        operators::MaxPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto f1 = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 1, 4, 4}, 7), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f1.ok() && f1.value().has_gpu());
        auto f2 = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 4, 5, 5}, 11), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f2.ok() && !f2.value().has_gpu());
        // 状态前提：y 已被释放（否则本状态就不叫「缺 y」）
        DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(0));
        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;
        auto dy = make_input({1, 4, 2, 2}, 99);
        auto o = probe_old_channel(gop, dy);
        auto n = probe_new_channel(gop, ctx, dy);
        assert_channels_agree("跨通道/缺 y(MaxPool)", o, n, /*expect_same_message=*/true);
        DEBUG_EXPECT_EQ(o.err, static_cast<int>(mylib::error_code::unavailable));
    }

    // ── ③ MaxPool dy 与几何不匹配：助手 ③（尺寸守卫）──
    {
        operators::MaxPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto f = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 2, 6, 6}, 21), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f.ok() && f.value().has_gpu());   // x=72 ⇒ bc=2、out=3/3 ⇒ dy 需 18
        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;
        auto dy = make_input({1, 4, 2, 2}, 55);   // 16 ≠ 18
        auto o = probe_old_channel(gop, dy);
        auto n = probe_new_channel(gop, ctx, dy);
        assert_channels_agree("跨通道/dy 不匹配(MaxPool)", o, n, /*expect_same_message=*/true);
        DEBUG_EXPECT_EQ(o.err, static_cast<int>(mylib::error_code::invalid_argument));
    }

    // ── ④ MaxPool y 基数与本次几何不同源（助手 ④；构造法见本段上方注释）──
    {
        operators::MaxPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto f1 = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 4, 4, 4}, 7), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f1.ok() && f1.value().has_gpu());
        DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(16));
        // 纯 CPU 前向：把 out_h_/out_w_ 改成 3/3（GPU 缓存**不动**）
        auto cpu_only = op.forward(make_input({1, 4, 6, 6}, 13));
        DEBUG_EXPECT_TRUE(cpu_only.ok());
        // 状态前提（本状态的立论基础）：y 仍是上一轮 GPU 前向留下的 16 元素
        DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(16));
        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;
        auto dy = make_input({1, 4, 3, 3}, 99);   // 36 = bc(4) * 3 * 3 ⇒ ③ 通过、④ 命中
        auto o = probe_old_channel(gop, dy);
        auto n = probe_new_channel(gop, ctx, dy);
        assert_channels_agree("跨通道/y 基数不同源(MaxPool)", o, n, /*expect_same_message=*/true);
        DEBUG_EXPECT_EQ(o.err, static_cast<int>(mylib::error_code::unavailable));
    }

    // ── ⑤ AvgPool 冷实例：两条通道都拒绝，但**消息不同源**（各入口的专有前提不同，见下）──
    {
        operators::AvgPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;
        auto dy = make_input({1, 2, 3, 3}, 37);
        auto o = probe_old_channel(gop, dy);   // 旧通道：助手 ①「前向几何缓存缺失」
        auto n = probe_new_channel(gop, ctx, dy);   // 新通道：入口专有前提「缺少前向 GPU 输入缓存」
        assert_channels_agree("跨通道/冷实例(AvgPool)", o, n, /*expect_same_message=*/false);
        DEBUG_EXPECT_EQ(o.err, static_cast<int>(mylib::error_code::unavailable));
    }

    // ── ⑥ AvgPool dy 与几何不匹配：两条通道都走助手 ② ⇒ 同码**同消息** ──
    {
        operators::AvgPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto f = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 2, 6, 6}, 21), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f.ok() && f.value().has_gpu());   // x=72 ⇒ bc=2、out=3/3 ⇒ dy 需 2*3*3=18
        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;
        auto dy = make_input({1, 4, 2, 2}, 55);   // 16 元素，`16 % 9 != 0` ⇒ 助手 ② 短消息
        auto o = probe_old_channel(gop, dy);
        auto n = probe_new_channel(gop, ctx, dy);
        assert_channels_agree("跨通道/dy 不匹配(AvgPool)", o, n, /*expect_same_message=*/true);
        DEBUG_EXPECT_EQ(o.err, static_cast<int>(mylib::error_code::invalid_argument));
    }
    // ── ⑦【池化收口轮 / 任务 B 的直接判据】基类入口失效：**AvgPool** 的非 GPU 出口在失败后
    //    也不得留下上一轮的 y ──
    // 为什么必须用 AvgPool 而不是 MaxPool：MaxPool 的 `forward_device` 出口**自己**清了 y（R1）
    // ⇒ 观察不到基类的效果；AvgPool **有意不清**（其两条反向通道都不绑 y，见
    // `AvgPoolOperator::forward_device` 的 R1 取证段）⇒ 让「失败后 y 为空」成立的**唯一**机制
    // 就是 `GpuOperator::run_gpu_forward` 的入口失效。
    // ⚠️ 本块是**任务 B 的唯一可证伪观测点**：把 `gpu_operator.h` 的入口失效那一行去掉，本块必红
    //（本报告附了该反例实验的实测 stdout）。
    {
        operators::AvgPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto f1 = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 4, 4, 4}, 7), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f1.ok() && f1.value().has_gpu());
        // 状态前提：第 1 轮 GPU 成功 ⇒ y = bc(4) * 2 * 2 = 16
        DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(16));
        auto f2 = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 4, 5, 5}, 11), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f2.ok() && !f2.value().has_gpu());   // H=5 为奇数 ⇒ 快路径拒绝 ⇒ CPU 回退
        // ⭐ 载重断言（任务 B）：失败出口的 y 必须为空（入口即失效）
        DEBUG_EXPECT_EQ(op.gpu_output_cache().element_count(), static_cast<size_t>(0));
    }

    // ── ⑧ AvgPool「n 整除 oh*ow 但驻留 x 推出的 B*C 不符」子状态：任务 A **唯一的行为差异**观测点 ──
    // 状态：`forward_device([1,2,6,6])` GPU 成功 ⇒ x=72、`bc_x = 72/36 = 2`、out=3/3；
    // 传 **9 元素** 的 dy ⇒ `9 % 9 == 0`（过助手 ②）、`bc_dy = 1 ≠ bc_x = 2` ⇒ 命中助手 ③。
    // 为什么单列这一状态：内联版（任务 A 之前的新通道）在同一状态走的是
    // `bc == 0 || bc*oh*ow != n` 那条，输出**短**消息「梯度元素数与前向几何不一致」；
    // 助手 ③ 输出的是**更详细**的「…（驻留 x 推出 B*C=2，dy 推出 B*C=1）」。
    // 这是本轮切助手在**错误码 / 检查顺序不变**的前提下唯一的行为差异（消息细化），
    // 故必须有一处**实测**（而不是读码推断）来钉住它 —— 本块即该观测点。
    {
        operators::AvgPoolOperator op(2, 2, 0);
        op.set_compute_device(compute::compute_device::RHI);
        auto f = op.forward_device(
            gpu::ComputeInput::from_cpu(make_input({1, 2, 6, 6}, 21), LayoutKind::image));
        DEBUG_EXPECT_TRUE(f.ok() && f.value().has_gpu());
        DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), static_cast<size_t>(72));
        auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
        DEBUG_EXPECT_TRUE(gop != nullptr);
        if (!gop) return;
        auto dy = make_input({1, 1, 3, 3}, 55);   // 9 元素：整除 9，但推不出 bc=2
        auto o = probe_old_channel(gop, dy);
        auto n = probe_new_channel(gop, ctx, dy);
        assert_channels_agree("跨通道/x 与 dy 推 BC 不符(AvgPool)", o, n, /*expect_same_message=*/true);
        DEBUG_EXPECT_EQ(o.err, static_cast<int>(mylib::error_code::invalid_argument));
        // 载重断言：两条通道给出的都是**详细**形式（含两端 B*C），不是内联版的短形式
        DEBUG_EXPECT_TRUE(o.msg.find("驻留 x 推出 B*C=") != std::string::npos);
    }
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
