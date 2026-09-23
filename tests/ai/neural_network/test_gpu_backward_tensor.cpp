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
#include "AI/neural_network/operators/pooling_operator.h"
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
// in_hw / stride 可参数化：默认 (8, 1) 时 H == OH、W == OW；I4 的 stride>1 用例刻意让
// 输入空间尺寸 H=16 与输出尺寸 OH=8 **不同** —— 反向里 H/W 只能来自前向缓存、OH/OW 只能来自
// dy，两类尺寸在那种用例下不再可混（否则「把 H 误写成 dy 的 shape()[2]」在数值、元素数、
// 形状三处都看不出来）。
static void check_conv2d_backward_gpu_tensor(compute::compute_context& ctx, const char* tag,
                                             size_t stride = 1, size_t in_hw = 8) {
    operators::Conv2dOperator op_c(3, 8, 3, stride, 1);   // in=3,out=8,k=3,p=1
    operators::Conv2dOperator op_g(3, 8, 3, stride, 1);
    std::mt19937 r1(2024), r2(2024);                 // 同种子 → 两侧参数一致
    op_c.init_params(r1);
    op_g.init_params(r2);

    const size_t out_hw = (in_hw + 2 * 1 - 3) / stride + 1;   // 输出空间尺寸（k=3,p=1）
    auto in = make_input({2, 3, in_hw, in_hw}, 55);   // B=2, C=3>1（覆盖批量与多输入通道）
    auto grad = make_input({2, 8, out_hw, out_hw}, 9); // [B,OC,OH,OW]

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
    // T-P1B：参数梯度批尾 readback —— 检查 Parameter 前先 flush（生产由 trainer Epilogue 调）
    gop->flush_param_grads_to_parameters();
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_gpu_buffer());
    DEBUG_EXPECT_FALSE(gpu_dx.value().has_host());
    DEBUG_EXPECT_EQ(gpu_dx.value().element_count(), cpu_dx.value().size());

    // dX 的几何必须回落到**输入**空间尺寸 H/W，而不是 dy 的 OH/OW（I4 的区分点）
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_shape());
    if (gpu_dx.value().has_shape() && gpu_dx.value().shape().size() == 4) {
        DEBUG_EXPECT_EQ(gpu_dx.value().shape()[2], in_hw);
        DEBUG_EXPECT_EQ(gpu_dx.value().shape()[3], in_hw);
    }

    const float md = max_diff_vs_cpu(ctx, gpu_dx.value(), cpu_dx.value());
    std::cout << "[" << tag << "] grad_input max_diff=" << md
              << " (H in=" << in_hw << " OH out=" << out_hw << ")" << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);

    // 参数梯度：T-P1B 后由 flush_param_grads_to_parameters 批尾回填（见上方 flush）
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
    // T-P1B：参数梯度批尾 readback —— 检查 Parameter 前先 flush
    gop->flush_param_grads_to_parameters();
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

// ── MaxPool：dX 对拍（散射式反向，需要前向输出缓存做 argmax 定位） ──
// 与 SiLU/Conv2d/BN 的关键差别：反向输入**有两份**（原始输入 x + 前向输出 y），
// 且 dx 的几何是**输入**空间（H=W=6）而不是 dy 的输出空间（OH=OW=3）——
// 形状写错时元素数断言与 shape 断言都会先炸。
static void check_maxpool_backward_gpu_tensor(compute::compute_context& ctx, const char* tag) {
    operators::MaxPoolOperator op_c(2, 2, 0);
    operators::MaxPoolOperator op_g(2, 2, 0);

    auto in   = make_input({2, 2, 6, 6}, 41);   // → 输出 [2,2,3,3]
    auto grad = make_input({2, 2, 3, 3}, 43);

    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());
    if (!cpu_dx.ok()) return;

    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    // 前向必须真的落在 GPU 上：`has_gpu()` 为 false 说明是静默 CPU 回退，
    // 那样后面的 backward_gpu_tensor 只会因「缺前向 GPU 缓存」而失败，本用例就不再是对拍。
    DEBUG_EXPECT_TRUE(fwd.value().has_gpu());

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

    // dX 必须回落到**输入**空间几何
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_shape());
    if (gpu_dx.value().has_shape() && gpu_dx.value().shape().size() == 4) {
        DEBUG_EXPECT_EQ(gpu_dx.value().shape()[2], static_cast<size_t>(6));
        DEBUG_EXPECT_EQ(gpu_dx.value().shape()[3], static_cast<size_t>(6));
    }

    const float md = max_diff_vs_cpu(ctx, gpu_dx.value(), cpu_dx.value());
    std::cout << "[" << tag << "] maxpool grad_input max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);
}

// ── AvgPool：dX 对拍 + 「GPU 前向前提下 CPU 回退反向仍可用」的语义不对称对照 ──
// 刻意取 kernel=3（非 2x2）走**通用**前向核：该核自己就把 out_h_/out_w_ 当参数，
// 几何未补齐时它会因 out_elements==0 而静默回退 CPU ⇒ `has_gpu()` 是本用例对
// 「输出几何必须在 run_gpu_forward **之前**补齐」这条修复的直接观测点。
static void check_avgpool_backward_gpu_tensor(compute::compute_context& ctx, const char* tag) {
    operators::AvgPoolOperator op_c(3, 3, 0);
    operators::AvgPoolOperator op_g(3, 3, 0);

    auto in   = make_input({2, 2, 9, 9}, 47);   // → 输出 [2,2,3,3]
    auto grad = make_input({2, 2, 3, 3}, 53);

    DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());
    if (!cpu_dx.ok()) return;

    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    DEBUG_EXPECT_TRUE(fwd.value().has_gpu());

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
    DEBUG_EXPECT_TRUE(gpu_dx.value().has_shape());
    if (gpu_dx.value().has_shape() && gpu_dx.value().shape().size() == 4) {
        DEBUG_EXPECT_EQ(gpu_dx.value().shape()[2], static_cast<size_t>(9));
        DEBUG_EXPECT_EQ(gpu_dx.value().shape()[3], static_cast<size_t>(9));
    }

    const float md = max_diff_vs_cpu(ctx, gpu_dx.value(), cpu_dx.value());
    std::cout << "[" << tag << "] avgpool grad_input max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);

    // ── 语义不对称（已核实）：AvgPool 的 CPU 反向不需要 argmax ⇒ 「GPU 前向 →
    //    sync_cpu_backward_cache_from_gpu() → CPU 反向」这条链**必须可用且正确**
    //    （MaxPool 在同一条链上是响亮失败，见 test_gpu_pooling_backward 的对应用例）。──
    // ⚠️ P3-R（A3）：这里**不断言** `sync_cpu_backward_cache_from_gpu()` 的返回值 ——
    // 该函数三条路径全部直接 `return true` 且忽略 `download_from_gpu` 的返回值
    //（MaxPool/AvgPool 两处 override + `gpu_operator.h:99`（`72f1faea` 时点；现为 `:116`）缺省实现）⇒ 断言恒真、无证据价值。
    // 本调用只作为场景的一步保留；该步的**可观测效果**由紧随其后的 `backward()` 承担：
    // 若取回没生效，`backward()` 会在 `cached_input_.size() == 0` 门禁上返回 not_initialized
    //（下一行的 `DEBUG_EXPECT_TRUE(cpu_fb.ok())` 即为此断言）。
    op_g.sync_cpu_backward_cache_from_gpu();
    auto cpu_fb = op_g.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_fb.ok());
    if (!cpu_fb.ok()) {
        std::cout << "[" << tag << "] CPU 回退反向失败: " << cpu_fb.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(cpu_fb.value().size(), cpu_dx.value().size());
    float fb_md = 0.0f;
    const size_t fb_n = std::min(cpu_fb.value().size(), cpu_dx.value().size());
    for (size_t i = 0; i < fb_n; ++i) {
        fb_md = std::max(fb_md, std::fabs(cpu_fb.value().data()[i] - cpu_dx.value().data()[i]));
    }
    std::cout << "[" << tag << "] avgpool CPU-fallback dx max_diff=" << fb_md << std::endl;
    DEBUG_EXPECT_TRUE(fb_md < k_diff_threshold);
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

// ── 用例 11：Conv2d stride=2（H(in)=16 ≠ OH(out)=8）GL 对拍 ──
// I4：这条用例专为区分「输入空间尺寸 H/W」与「输出空间尺寸 OH/OW」而加。默认用例里 H==OH==8、
// W==OW==8，把 H 误写成 dy 的 shape()[2] 时数值、元素数、形状三处全都看不出来；stride=2 让二者
// 数值不同（H=16 vs OH=8），该类回归立刻变红（dX 元素数与 dX 形状断言都会先炸）。
DEBUG_TEST_F(gpu_backward_tensor_fixture, conv2d_strided_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_conv2d_backward_gpu_tensor(ctx, "Conv2d stride=2(GL)", /*stride=*/2, /*in_hw=*/16);
}

// ── 用例 12：Conv2d stride=2 的 DX12 版本（HLSL 是独立源码文本，OH≠H 的索引同样要真跑到）──
DEBUG_TEST_F(gpu_backward_tensor_dx12_fixture, conv2d_strided_backward_gpu_tensor_vs_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_conv2d_backward_gpu_tensor(ctx, "Conv2d stride=2(DX12)", /*stride=*/2, /*in_hw=*/16);
}

// ── 用例 13：Conv2d 错形梯度 → invalid_argument（I2 形状交叉校验的否定用例）──
// 关键设计：这条梯度与「正确形状」**元素数完全相同**（2*8*4*16 = 1024 = 2*8*8*8），只是被
// reshape 成错的 OH/OW。没有交叉校验时，旧代码会按调用方给的几何静默算出一个数值不同、
// 体积不同的卷积反向（CPU 路径与改造前的旧通道都会拒绝）—— 去掉校验即变红。
DEBUG_TEST_F(gpu_backward_tensor_fixture, conv2d_wrong_shaped_gradient_returns_invalid_argument) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::Conv2dOperator op(3, 8, 3, 1, 1);
    std::mt19937 rng(2024);
    op.init_params(rng);
    op.set_compute_device(compute::compute_device::RHI);

    auto in = make_input({2, 3, 8, 8}, 61);       // 前向输出形状 [2,8,8,8]（out_h_=out_w_=8）
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;

    auto wrong = make_input({2, 8, 4, 16}, 62);   // 1024 元素（与正确形状同元素数）但 OH/OW 错
    DEBUG_EXPECT_EQ(wrong.size(), static_cast<size_t>(2 * 8 * 8 * 8));
    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, wrong));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::invalid_argument));
        std::cout << "[Conv2d 错形梯度] 显式失败: " << r.message() << std::endl;
    }
}

// ── 用例 14：BatchNorm 错形梯度 → invalid_argument（I2 形状交叉校验的否定用例）──
// 同样刻意保持元素数相同（2*3*6*4 = 144 = 2*4*6*3），只把通道维写成 3（≠ num_features_=4）。
// 通道错位会让 shader 用错通道的统计/γ 计算梯度，静默出错值——必须在 dispatch 之前拒绝。
DEBUG_TEST_F(gpu_backward_tensor_fixture, batch_norm_wrong_shaped_gradient_returns_invalid_argument) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::BatchNormOperator op(4);
    op.set_training(true);
    op.set_compute_device(compute::compute_device::RHI);

    auto in = make_input({2, 4, 6, 3}, 67);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;

    auto wrong = make_input({2, 3, 6, 4}, 68);    // 144 元素但通道维 = 3 ≠ num_features_ = 4
    DEBUG_EXPECT_EQ(wrong.size(), static_cast<size_t>(2 * 4 * 6 * 3));
    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, wrong));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::invalid_argument));
        std::cout << "[BN 错形梯度] 显式失败: " << r.message() << std::endl;
    }
}

// ── 用例 15：Conv2d 驻留输入缓存陈旧（元素数 ≠ 当前 cached_input_）→ 必须重传 cached_input_ ──
// 时序：GPU 前向 {2,3,8,8}（1536 元素 → 写 gpu_input_cache_）→ CPU 前向 {2,3,6,6}（648 元素
//      → 覆盖 cached_input_/out_h_/out_w_）→ GPU 张量反向（dy = {2,8,6,6}）。
// 若无条件复用陈旧的驻留缓存，grad_input_elements 会拿 A 的 H/W(8,8) 配 B 的 dy 几何(6,6)，
// 混合两种几何静默产出错值梯度；正确行为是与 dense_operator.cpp 同构地**重传 cached_input_**，
// 使 H/W 与 gpu_x 同源，结果与 CPU 参考一致。这是 silu「陈旧驻留缓存」用例在 conv2d 上的镜像。
DEBUG_TEST_F(gpu_backward_tensor_fixture, conv2d_stale_resident_cache_is_reuploaded) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in_gpu = make_input({2, 3, 8, 8}, 79);   // 1536 元素：进 GPU 前向、写驻留缓存
    auto in_cpu = make_input({2, 3, 6, 6}, 83);   // 648 元素：之后的 CPU 前向输入
    auto grad   = make_input({2, 8, 6, 6}, 89);   // 576 元素：与 in_cpu 的输出几何对齐

    operators::Conv2dOperator op(3, 8, 3, 1, 1);
    std::mt19937 rng(2024);
    op.init_params(rng);
    op.set_compute_device(compute::compute_device::RHI);

    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in_gpu, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;
    DEBUG_EXPECT_EQ(op.gpu_input_cache().element_count(), in_gpu.size());

    // CPU 前向覆盖 cached_input_/out_h_/out_w_/cached_batch_n_ → 驻留缓存相对当前输入陈旧
    // （先断言陈旧确实成立，否则本用例会退化成与用例 2 等价的普通对拍）
    DEBUG_EXPECT_TRUE(op.forward(in_cpu).ok());
    DEBUG_EXPECT_NE(op.gpu_input_cache().element_count(), in_cpu.size());

    operators::Conv2dOperator op_c(3, 8, 3, 1, 1);   // CPU 参考（同种子 → 参数一致）
    std::mt19937 rng_c(2024);
    op_c.init_params(rng_c);
    DEBUG_EXPECT_TRUE(op_c.forward(in_cpu).ok());
    auto cpu_dx = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(cpu_dx.ok());
    if (!cpu_dx.ok()) return;

    gpu::GpuTensor gpu_grad;
    DEBUG_EXPECT_TRUE(to_gpu_tensor(ctx, gpu_grad, grad));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto gpu_dx = gop->backward_gpu_tensor(gpu_grad);
    DEBUG_EXPECT_TRUE(gpu_dx.ok());
    if (!gpu_dx.ok()) {
        std::cout << "[Conv2d 陈旧驻留缓存] 运行失败: " << gpu_dx.message() << std::endl;
        return;
    }
    // T-P1B：参数梯度批尾 readback —— 检查 Parameter 前先 flush
    gop->flush_param_grads_to_parameters();
    DEBUG_EXPECT_EQ(gpu_dx.value().element_count(), cpu_dx.value().size());
    const float md = max_diff_vs_cpu(ctx, gpu_dx.value(), cpu_dx.value());
    std::cout << "[Conv2d 陈旧驻留缓存(重传后)] grad_input max_diff=" << md << std::endl;
    DEBUG_EXPECT_TRUE(md < k_diff_threshold);

    // dw/db 也必须按重传后的输入几何算：这正是「混合两种几何」无声出错的地方
    const float mdw = max_diff_vec(op.parameters()[0]->grad(), op_c.parameters()[0]->grad());
    const float mdb = max_diff_vec(op.parameters()[1]->grad(), op_c.parameters()[1]->grad());
    std::cout << "[Conv2d 陈旧驻留缓存(重传后)] grad_weights max_diff=" << mdw
              << ", grad_bias max_diff=" << mdb << std::endl;
    DEBUG_EXPECT_TRUE(mdw < k_diff_threshold);
    DEBUG_EXPECT_TRUE(mdb < k_diff_threshold);
}

// ── 用例 16：SiLU 「有 host 无 buffer」的 GpuTensor → invalid_argument（I3 契约校验）──
// `set_host()` 会给出「有 host、有 element_count、无 buffer」的合法对象：放行它会让
// bind_buffer 绑定空 shared_ptr（描述符写入空资源 → shader 读到不可预期数据）。
// 与 conv2d/bn 的入参校验对齐；去掉 has_gpu_buffer() 判定即变红。
DEBUG_TEST_F(gpu_backward_tensor_fixture, silu_host_only_tensor_returns_invalid_argument) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::SiluOperator op;
    op.set_compute_device(compute::compute_device::RHI);

    auto in = make_input({2, 3, 4, 4}, 71);
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(fwd.ok());
    if (!fwd.ok()) return;

    // 刻意用 set_host 构造：element_count 非 0（不是「梯度为空」那条守卫能拦住的）
    gpu::GpuTensor host_only;
    auto host_grad = make_input({2, 3, 4, 4}, 73);
    host_only.set_host(host_grad.values(), LayoutKind::image);
    host_only.set_shape(host_grad.shape());
    DEBUG_EXPECT_FALSE(host_only.has_gpu_buffer());
    DEBUG_EXPECT_GT(host_only.element_count(), static_cast<size_t>(0));

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op);
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    auto r = gop->backward_gpu_tensor(host_only);
    DEBUG_EXPECT_FALSE(r.ok());
    if (!r.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(r.error()),
                        static_cast<int>(mylib::error_code::invalid_argument));
        std::cout << "[SiLU 无 GPU 缓冲梯度] 显式失败: " << r.message() << std::endl;
    }
}

// ── 用例 17：MaxPool GPU 张量反向（GL） ──
// P3 新增：池化此前**完全没有** backward_gpu_tensor 覆盖（本文件只覆盖 Silu/Conv2d/BN）。
DEBUG_TEST_F(gpu_backward_tensor_fixture, maxpool_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_maxpool_backward_gpu_tensor(ctx, "MaxPool(GL)");
}

// ── 用例 18：AvgPool GPU 张量反向（GL，走通用前向核） ──
DEBUG_TEST_F(gpu_backward_tensor_fixture, avgpool_backward_gpu_tensor_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_avgpool_backward_gpu_tensor(ctx, "AvgPool(GL)");
}

// ── DX12 池化反向：**仍不加用例** —— D4 的编译阻塞已解除，但暴露出 D5（数值错）──
//
// **P3 记录（D4，编译期阻塞）**：两个 DX12 池化反向用例红，签名逐字为
//   Unexpected exception: 着色器编译失败: ... error X3013: 'InterlockedCompareExchange':
//   no matching 3 parameter intrinsic method
//   ... Possible intrinsic methods are:
//   RWByteAddressBuffer<uint>.InterlockedCompareExchange(uint, uint, uint, out uint original)
// 根因 = `pooling_shader.h` HLSL 侧助手写成**三参**形式（该 API 只有四参、返回 void）
// ⇒ **DX12 侧池化反向从未成功编译过**。
//
// **P3-R 实测（本轮）**：
//  ① **D4 已修**：两处助手改为四参 `(dest, compare=旧值, value=新值, out 原值)` 后，真机 DX12
//     （RTX 5060 / `D3DCompile` `cs_5_1`，见 `dx12_shader.h:632`）**不再报 X3013**，用例能跑到
//     数值对拍阶段。反例实验（**以条件编译停用四参、临时恢复三参**，手法与 SHA256 还原证据见计划台账
//     「P3 修复轮实况」②C3）的**打印态 = 18 条 `[ OK ]` + 1 条 `[ FAILED ]` + 无 summary 行 +
//     进程退出码 `0xC0000409`**；**用例级**才是 2 条红（maxpool 那条打印了 FAILED 行，avgpool 那条
//     在进程以 0xC0000409 退出前未及打印 FAILED 行、其逐字错误文本仍在日志中）。
//     【P3 勘误轮 2026-09-18 · Important-4】原写 `18 OK + 2 FAILED` 会被读成**打印态** ⇒ 口径改为
//     「**打印态 1 条 / 用例级 2 条 + 退出码 `0xC0000409`**」。
//     ⇒ 该 3 参形式在 fxc/D3DCompile 上也同样不存在（措辞即其风格：**规范级推断 + 本机实测**）。
//  ② **但数值仍然不对（新登记 D5，本轮未修）**，故这两条用例**再次撤除**：
//     〔**2026-09-22 补正**：D5 **已修** —— 反向核改 gather 式去原子、门禁恒真，见
//      `pooling_shader.h` 「D5 修复 / 方向 A」与 `pooling_backward_numeric_match_on_dx12_hlsl`；
//      下列数值与「撤除」结论均为**历史存史**，不再是现役缺陷。〕
//     · `[MaxPool(DX12)] maxpool grad_input max_diff=0.993`（阈值 1e-3）
//     · `[AvgPool(DX12)] avgpool grad_input max_diff=0.110778`（同用例的 CPU 回退通道仍为 `0`
//       ⇒ 错在 GPU 核，不在测试/几何）
//     · 把助手从字节寻址 `addr = idx * 4u` 改成元素寻址 `idx` 后更差（`1.98` / `0.796`）。
//     【P3 勘误轮 2026-09-18 · Minor-1】上面这组数的**载重证据**是：`gpu_maxabs` **恰为 2 倍**
//     （`1.986 = 2 × 0.993`、`0.221556 = 2 × 0.110778`）+ AvgPool 反向 `324/324` 元素**全非零差异**
//     且 `first_mismatch = 0`；**不得**改用「`n_gpu == 2 × n_cpu` 占满 `144/144`」这类**带 epsilon 的
//     非互斥分类桶**计数（`0 ≈ 2×0` 会把 108 个**零元素**计入「2×」桶，且 GL **通过态**行也打印同一个
//     `108` ⇒ 自相矛盾）。
//  ③ **根因 = 未定**（【P3 勘误轮 2026-09-18 · Important-2】取证轮的受控探针把原推断**削去/打断**）：
//     · 已**排除/削弱**：① 值路径损坏 —— **同一 UAV 视图**下 `Load/Store` 往返**正确**；
//       ② 重复派发 / 线程体重复执行 —— 每线程恰一次 `InterlockedAdd`，回读得 `asfloat(1)`。
//     · **未判别**：CAS intrinsic 在本仓 **UAV 描述符**下的行为。
//     · `D3DCompile`/`cs_5_1` 下 typed `RWStructuredBuffer<*>` 家族**没有** `InterlockedCompareExchange`
//       （离线实测 `X3088: ... does not have method`；`RWStructuredBuffer<uint>` 的 `InterlockedAdd`
//       可用但救不了浮点）**仍成立**，且本仓 DX12 的 `storage_buffer` UAV 一律按结构化创建
//       （`dx12_descriptor_set.h:379-381`：`NumElements = size / 4`、`StructureByteStride = sizeof(float)`）
//       —— 但这只是**候选根因之一**，**不得**再写「raw/字节地址视图 × 结构化描述符不匹配**就是**根因」。
//     · ⚠️ **不得**把缺陷写成「**专属 `InterlockedCompareExchange` 用法**」—— 源码 CAS 循环逐行复核为
//       **教科书式正确**、指不出任何错误写法 ⇒ 只能表述为「**缺陷定位于 CAS 原子路径**」。
//     · ⚠️ 原「把 `StructureByteStride` 临时改成 0」的隔离实验**不构成归因证据**：它改的是**全局**
//       描述符创建 ⇒ 让**所有**结构化核同时失效（GL/DX12 全线红）、无法干净归因；探针 B 对「raw 视图
//       是否生效」亦**零判别力**（字节地址 `idx×4` 与元素下标/4 在数学上给出同一个 `81`）。
//     · **unverifiable 附注**：「恰好 2×」可能是「**一次 spurious 重试后才收敛**」的固定点 ——
//       已有可判别假设但**未做**：回读 CAS 的 `out original` 序列，或给重试循环加迭代计数。
//  ④ **shader 文本内存在能给出正确数值的写法**（【P3 勘误轮 2026-09-18 · Important-1】取证轮 probe D：
//     CAS 循环 → 普通 `Load/Store` 读改写，**RHI 一行未改**）⇒ 同一几何下 DX12 两条用例
//     `max_diff = 0 / 7.45e-09`、`20 tests ran / 20 PASSED`。⚠️ **但该证据取自零写竞争几何**
//     （`stride == kernel`：`36 线程 × 1 元/线程 = 36` 与 `36 × 9 = 324` 两个用例都是**每个输入只被写一次**）
//     ⇒ **不能**据此认为一般重叠窗口也适用。⇒ 原句「修复方向在 RHI 侧（为该缓冲提供
//     `StructureByteStride == 0` 的 raw UAV 视图/描述符类型），**不在本轮的 shader 文本内**」
//     **已被证伪**；RHI 侧的 raw 描述符是**充分但非必要条件**；一般重叠窗口下是否存在**正确且原子**的
//     shader 写法**尚未验证**。
//     ⇒ **DX12 池化反向仍不可用**（不得写成「已可用」）。
// 撤除而非早退（沿用 P3 判据）：用早退把它们变绿会掩盖上述事实。

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
