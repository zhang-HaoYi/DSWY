// test_gpu_backward_tensor.cpp - GpuOperator::backward_gpu_tensor 对拍测试
//
// 验证 conv2d / batch_norm / silu 的 **GPU 张量反向**（新虚函数，梯度进、dX 出，全程不出 GPU）
// 与 CPU backward 一致，且参数梯度（权重/偏置/BN 的 gamma,beta）仍在核内下载并累积到 Parameter。
//
// 与既有 `run_gpu_backward`（CPU 梯度通道）的关系：
// - `run_gpu_backward`   ：梯度在 CPU 上，内部上传→跑核→下载 dX。既有通道，本文件**不**改其行为，
//   但用回归测试（test_gpu_conv2d / test_gpu_batch_norm / test_gpu_dx12_cbs_silu）钉住它。
// - `backward_gpu_tensor`：梯度已在 GPU 上，直接共享缓冲、只返回 GPU 上的 dX（本文件被测对象）。
//
// 断言口径：
// - 【dX 不出 GPU】返回值必须 `has_gpu_buffer()` 且 `!has_host()` —— 后者是「核内没有顺手下载一次」
//   的直接证据（任何多余的 download_from_gpu 都会给 host_data 填上镜像）。
// - 【数值】把 dX 下载后与 CPU backward 逐元素对拍（max_diff < 1e-3）。
// - 【长度】GPU 返回的 dX 元素数必须等于 CPU 参考的元素数（含对拍助手内置的长度断言）：
//   逐元素比较用 min(size)，没有长度断言时「GPU 梯度整体丢失/为空」会真空通过。
// - 【参数梯度】conv2d 的 dw/db、BN 的 dgamma/dbeta 必须与 CPU 参考一致（证明「dX 不出 GPU」没有
//   把参数梯度一并省掉）。
// - 【回退契约】缺省实现（未 override）与「缺前向 GPU 输入缓存」都必须返回 failure(unavailable)，
//   而不是静默产出垃圾缓冲 —— 这是上层「失败→回退 CPU」的立足点。这两例是阴性对照，实现前即应绿。
//
// 为什么必须跑 DX12（不是可选）：
// - 既有 `test_gpu_conv2d`（4 例）与 `test_gpu_batch_norm`（3 例）**都只有 opengl 夹具**，
//   这条新路径在 DX12 上零覆盖；`test_gpu_dx12_cbs_silu` 虽双后端，但走的是旧通道
//   `run_gpu_backward`。本项目有前科：batched 反向曾有 3 处 conv2d_backward getter 漏传
//   `backend_type_`，DX12 误走 GLSL→HLSL 翻译器报 X3000 —— 新路径必须真实执行到 DX12
//   （原生 HLSL，不依赖翻译器）。
//
// 编译：cmake --build build --config Release --target test_gpu_backward_tensor

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/basic/parameter.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <vector>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-3f;

// 两个后端各一套夹具（fixture 决定后端；ctx.initialize 已初始化时为 no-op）
class gpu_backward_tensor_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

class gpu_backward_tensor_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 确定性伪随机填充（种子固定，CPU 参考与 GPU 输入来自同一份数据）
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// 把 CPU Tensor 上传为 GpuTensor（保留形状：反向里形状即 B/OC/OH/OW 的来源）
static bool to_gpu_tensor(compute::compute_context& ctx, gpu::GpuTensor& out, const Tensor& t) {
    if (!ctx.allocate_gpu_tensor(out, t.size(), LayoutKind::image)) return false;
    out.set_host(t.values(), LayoutKind::image);
    if (t.ndim() > 0) out.set_shape(t.shape());
    return ctx.upload_to_gpu(out);
}

// 下载 GpuTensor 并逐元素对比 CPU Tensor；下载失败返回 1e30 使断言必红
// 长度必须相等：若不相等，下面的 min() 逐元素比较会在 GPU 输出整体丢失/为空时「真空通过」
static float max_diff_vs_cpu(compute::compute_context& ctx, const gpu::GpuTensor& g,
                             const Tensor& cpu) {
    gpu::GpuTensor dl = g.share_buffer();
    if (!ctx.download_from_gpu(dl)) return 1e30f;
    DEBUG_EXPECT_EQ(dl.host_data().size(), cpu.size());
    float md = 0.0f;
    const size_t n = std::min(dl.host_data().size(), cpu.size());
    for (size_t i = 0; i < n; ++i) {
        md = std::max(md, std::fabs(dl.host_data()[i] - cpu.data()[i]));
    }
    return md;
}

// 两个 Parameter 梯度向量的逐元素最大差
// 长度必须相等：理由同上（min() 比较不能替长度断言作保）
static float max_diff_vec(const core::aligned_vector<float>& a,
                          const core::aligned_vector<float>& b) {
    DEBUG_EXPECT_EQ(a.size(), b.size());
    float md = 0.0f;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        md = std::max(md, std::fabs(a[i] - b[i]));
    }
    return md;
}

// ── SiLU：dX = dy * (sig + x*sig*(1-sig))，无参数 ──
static void check_silu_backward_gpu_tensor(compute::compute_context& ctx, const char* tag) {
    operators::SiluOperator op_c;
    operators::SiluOperator op_g;

    auto in = make_input({2, 3, 4, 4}, 7);
    auto grad = make_input({2, 3, 4, 4}, 11);

    // CPU 参考：forward 填 cached_sigmoid_/cached_output_，backward 才有解
    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());
    if (!cpu_dx.ok()) return;

    // GPU 前向：填 gpu_input_cache_（GPU 张量反向的输入来源，零重传）
    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;

    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto gpu_dx = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());
    if (!gpu_dx.ok()) {
        std::cout << "[" << tag << "] 运行失败: " << gpu_dx.message() << std::endl;
        return;
    }
    // 契约：dX 全程不出 GPU —— 有 GPU 缓冲、且没有被顺手下载出 host 镜像
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_gpu_buffer());
    DEBUG_EXPECT_FALSE(gpu_dx.value().has_host());
    DEBUG_EXPECT_EQ(gpu_dx.value().element_count(), cpu_dx.value().size());

    const float md = max_diff_vs_cpu(ctx, gpu_dx.value(), cpu_dx.value());
    std::cout << "[" << tag << "] max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);
}

// ── Conv2d：dX 对拍 + dw/db 仍累积到 Parameter ──
static void check_conv2d_backward_gpu_tensor(compute::compute_context& ctx, const char* tag) {
    operators::Conv2dOperator op_c(3, 8, 3, 1, 1);   // in=3,out=8,k=3,s=1,p=1
    operators::Conv2dOperator op_g(3, 8, 3, 1, 1);
    std::mt19937 r1(2024), r2(2024);                 // 同种子 → 两侧参数一致
    op_c.init_params(r1);
    op_g.init_params(r2);

    auto in = make_input({2, 3, 8, 8}, 55);          // B=2, C=3>1（覆盖批量与多输入通道）
    auto grad = make_input({2, 8, 8, 8}, 9);         // [B,OC,OH,OW]

    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());
    if (!cpu_dx.ok()) return;

    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;

    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto gpu_dx = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());
    if (!gpu_dx.ok()) {
        std::cout << "[" << tag << "] 运行失败: " << gpu_dx.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_gpu_buffer());
    DEBUG_EXPECT_FALSE(gpu_dx.value().has_host());
    DEBUG_EXPECT_EQ(gpu_dx.value().element_count(), cpu_dx.value().size());

    const float md = max_diff_vs_cpu(ctx, gpu_dx.value(), cpu_dx.value());
    std::cout << "[" << tag << "] grad_input max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);

    // 参数梯度仍必须在核内下载并累积（dX 不出 GPU 不等于省掉参数梯度）
    const float mdw = max_diff_vec(op_g.parameters()[0]->grad(), op_c.parameters()[0]->grad());
    const float mdb = max_diff_vec(op_g.parameters()[1]->grad(), op_c.parameters()[1]->grad());
    std::cout << "[" << tag << "] grad_weights max_diff=" << mdw
              << ", grad_bias max_diff=" << mdb << std::endl;
    DEBUG_EXPECT_TRUE(mdw < k_diff_threshold);
    DEBUG_EXPECT_TRUE(mdb < k_diff_threshold);
}

// ── BatchNorm：dX 对拍 + dgamma/dbeta 仍累积（训练态 batch 统计来自 GPU 前向驻留）──
static void check_batch_norm_backward_gpu_tensor(compute::compute_context& ctx, const char* tag) {
    auto in = make_input({2, 4, 6, 3}, 11);    // B=2 触发 batch 统计/索引分支
    auto grad = make_input({2, 4, 6, 3}, 7);

    operators::BatchNormOperator op_c(4);
    op_c.set_training(true);
    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());
    if (!cpu_dx.ok()) return;

    operators::BatchNormOperator op_g(4);
    op_g.set_training(true);
    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;

    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto gpu_dx = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());
    if (!gpu_dx.ok()) {
        std::cout << "[" << tag << "] 运行失败: " << gpu_dx.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_gpu_buffer());
    DEBUG_EXPECT_FALSE(gpu_dx.value().has_host());
    DEBUG_EXPECT_EQ(gpu_dx.value().element_count(), cpu_dx.value().size());

    const float md = max_diff_vs_cpu(ctx, gpu_dx.value(), cpu_dx.value());
    std::cout << "[" << tag << "] grad_input max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);

    const float mdg = max_diff_vec(op_g.parameters()[0]->grad(), op_c.parameters()[0]->grad());
    const float mdb = max_diff_vec(op_g.parameters()[1]->grad(), op_c.parameters()[1]->grad());
    std::cout << "[" << tag << "] dgamma max_diff=" << mdg
              << ", dbeta max_diff=" << mdb << std::endl;
    DEBUG_EXPECT_TRUE(mdg < k_diff_threshold);
    DEBUG_EXPECT_TRUE(mdb < k_diff_threshold);
}

// ── 用例 1：SiLU GPU 张量反向对拍（GL） ──
DEBUG_TEST_F(gpu_backward_tensor_fixture, silu_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_silu_backward_gpu_tensor(ctx, "Silu(GL)");
}

// ── 用例 2：Conv2d GPU 张量反向对拍（GL） ──
DEBUG_TEST_F(gpu_backward_tensor_fixture, conv2d_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_conv2d_backward_gpu_tensor(ctx, "Conv2d(GL)");
}

// ── 用例 3：BatchNorm GPU 张量反向对拍（GL） ──
DEBUG_TEST_F(gpu_backward_tensor_fixture, batch_norm_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_batch_norm_backward_gpu_tensor(ctx, "BN(GL)");
}

// ── 用例 4：缺省实现必须显式失败（阴性对照；不依赖 GPU 上下文） ──
// 这里刻意用一个只继承 GpuOperator 的空类型：它只能拿到缺省 `backward_gpu_tensor`。
// 语义：无 GPU 张量反向实现的算子必须报 unavailable，让调用方回退 CPU——绝不静默返回空缓冲。
namespace {
class no_gpu_backward_operator : public gpu::GpuOperator {};
} // namespace

DEBUG_TEST_F(gpu_backward_tensor_fixture, default_impl_returns_unavailable) {
    no_gpu_backward_operator op;
    gpu::GpuTensor grad;
    grad.set_host(std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}, LayoutKind::image);
    grad.set_shape({4});

    auto r = op.backward_gpu_tensor(grad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[缺省 backward_gpu_tensor] 显式失败: " << r.message() << std::endl;
    }
}

// ── 用例 5：缺前向 GPU 输入缓存 → unavailable（交调用方回退 CPU，不崩溃）──
// SiLU 反向的输入只能来自前向驻留的 gpu_input_cache_（零重传）；若从未跑 GPU 前向，
// 必须显式失败而不是读空缓存算出一堆垃圾。
DEBUG_TEST_F(gpu_backward_tensor_fixture, silu_missing_forward_cache_returns_unavailable) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::SiluOperator op;
    op.set_compute_device(compute::compute_device::RHI);

    auto grad = make_input({2, 3, 4, 4}, 13);
    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->backward_gpu_tensor(gpu_grad);   // 未跑前向 → 无 GPU 输入缓存
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::unavailable));
        std::cout << "[SiLU 缺前向 GPU 缓存] 显式失败: " << r.message() << std::endl;
    }
}

// ── 用例 6：Conv2d GPU 张量反向（DX12 原生 HLSL；既有 conv2d 测试无 DX12 覆盖） ──
DEBUG_TEST_F(gpu_backward_tensor_dx12_fixture, conv2d_backward_gpu_tensor_vs_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_conv2d_backward_gpu_tensor(ctx, "Conv2d(DX12)");
}

// ── 用例 7：BatchNorm GPU 张量反向（DX12 原生 HLSL；既有 bn 测试无 DX12 覆盖） ──
DEBUG_TEST_F(gpu_backward_tensor_dx12_fixture, batch_norm_backward_gpu_tensor_vs_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_batch_norm_backward_gpu_tensor(ctx, "BN(DX12)");
}

// ── 用例 8：SiLU GPU 张量反向（DX12；与 test_gpu_dx12_cbs_silu 互补——那里走旧通道） ──
DEBUG_TEST_F(gpu_backward_tensor_dx12_fixture, silu_backward_gpu_tensor_vs_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_silu_backward_gpu_tensor(ctx, "Silu(DX12)");
}

// ── 用例 9：SiLU 前向输入缓存与梯度元素数不一致 → invalid_argument（尺寸守卫）──
// silu 是逐元素算子：前向输入与梯度的元素数必须相等。这里用 96 元素的前向输入配 72 元素的梯度，
// 守卫必须在跑 shader 之前拒绝——否则会把错配输入算出的梯度静默当成本次结果（或越界读）。
// 这是修复「驻留缓存一致性缺失」的否定用例：去掉守卫即变红。
DEBUG_TEST_F(gpu_backward_tensor_fixture, silu_cache_size_mismatch_returns_invalid_argument) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::SiluOperator op;
    op.set_compute_device(compute::compute_device::RHI);

    auto in = make_input({2, 3, 4, 4}, 17);                    // 96 元素 → 驻留输入缓存
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;

    auto mismatch = make_input({2, 3, 4, 3}, 19);              // 72 元素 ≠ 96
    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, mismatch));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::invalid_argument));
        std::cout << "[SiLU 缓存尺寸不一致] 显式失败: " << r.message() << std::endl;
    }
}

// ── 用例 10：驻留输入缓存陈旧（元素数 ≠ 当前 cached_input_）→ 旧通道必须重新上传 ──
// 时序：GPU 前向（96 元素 → 驻留缓存 96）→ CPU 前向（72 元素 → 覆盖 cached_input_）
//      → `run_gpu_backward`(72 元素梯度)。
// 若沿用陈旧的 96 元素驻留缓存，尺寸守卫会拒绝整个反向（旧通道被打断）；正确行为是
// 按 `dense_operator.cpp` 既有先例「不一致就重新上传 cached_input_」，结果与 CPU 参考一致。
DEBUG_TEST_F(gpu_backward_tensor_fixture, silu_stale_resident_cache_is_reuploaded) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in_gpu = make_input({2, 3, 4, 4}, 23);   // 96 元素：进 GPU 前向、写驻留缓存
    auto in_cpu = make_input({2, 3, 4, 3}, 29);   // 72 元素：之后的 CPU 前向输入
    auto grad   = make_input({2, 3, 4, 3}, 31);   // 72 元素：与 in_cpu 对齐

    operators::SiluOperator op;
    op.set_compute_device(compute::compute_device::RHI);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in_gpu, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), in_gpu.size());

    // CPU 前向覆盖 cached_input_ → 驻留缓存相对当前输入变成陈旧（先断言陈旧确实成立）
    DEBUG_EXPECT_TRUE(op.forward(in_cpu).ok());
    DEBUG_EXPECT_NE(op.gpu_input_cache().element_count(), in_cpu.size());

    operators::SiluOperator op_c;                 // CPU 参考
    DEBUG_EXPECT_TRUE(op_c.forward(in_cpu).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());
    if (!cpu_dx.ok()) return;

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto got = gop->run_gpu_backward(grad);       // 旧通道（CPU 梯度进、CPU 梯度出）
    DEBUG_EXPECT_TRUE(got.ok());
    if (!got.ok()) {
        std::cout << "[SiLU 陈旧驻留缓存] 运行失败: " << got.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(got.value().size(), cpu_dx.value().size());
    float md = 0.0f;
    const size_t n = std::min(got.value().size(), cpu_dx.value().size());
    for (size_t i = 0; i < n; ++i) {
        md = std::max(md, std::fabs(got.value().data()[i] - cpu_dx.value().data()[i]));
    }
    std::cout << "[SiLU 陈旧驻留缓存(重传后)] max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
