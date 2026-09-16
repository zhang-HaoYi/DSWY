// test_gpu_concat_layout.cpp - Concat + LayoutAdaptor GPU/CPU 数值对拍测试
//
// 验证：
// - Concat GPU 前向输出与 CPU 前向输出一致
// - LayoutAdaptor image→seq / seq→image GPU 输出与 CPU 一致
// - GPU 不可用时静默回退 CPU，结果仍正确
//
// 编译：
//   cmake --build build --target test_gpu_concat_layout

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/layout_adaptor_operator.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>
#include <string>
#include <cstddef>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-5f;

// 生成随机输入张量
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = static_cast<float>(rng() % 1000) / 100.0f;
    }
    return t;
}

// 计算最大绝对差（支持 aligned_allocator）
template<typename Alloc>
static float max_abs_diff(const Tensor& a, const std::vector<float, Alloc>& b) {
    float max_d = 0.0f;
    size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        float d = std::fabs(a.data()[i] - b[i]);
        if (d > max_d) max_d = d;
    }
    return max_d;
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class gpu_concat_layout_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// DX12/HLSL 侧夹具（P1：concat 的 HLSL 分支需一并验证）
class gpu_concat_layout_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// Concat GPU 对拍：2 个输入沿 dim=1 拼接
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_2inputs_dim1_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::ConcatOperator op(1);

    auto in0 = make_input({1, 3, 4, 4}, 10);
    auto in1 = make_input({1, 5, 4, 4}, 20);

    // CPU 前向
    auto cpu_r = op.forward_multi({in0, in1});
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    // GPU 前向：全部输入放 GPU，触发 GPU 路径
    gpu::ComputeInput ci0 = gpu::ComputeInput::from_cpu(in0, LayoutKind::image);
    gpu::ComputeInput ci1 = gpu::ComputeInput::from_cpu(in1, LayoutKind::image);
    auto gpu_r = op.forward_multi_device({ci0, ci1});
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    // 下载结果对比
    //
    // ⚠️ 阈值断言一律写 `DEBUG_EXPECT_TRUE(a < b)`：`debug::test` 的 `expect_lt_impl`
    // 先做**字符串**比较（`"105" < "1e-05"` 字典序为真）再回退数值 ⇒
    // `DEBUG_EXPECT_LT(max_diff, k_diff_threshold)` 会静默放过 max_diff=105 这种错值。
    // 本文件 6 处盲断言已于 P1 修复轮全部改为真 C++ 比较（I1）。
    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "concat_2inputs_dim1: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    } else {
        // GPU 不可用时应走 CPU 回退
        float max_diff = max_abs_diff(cpu_r.value(), gpu_r.value().cpu.values());
        std::cout << "concat_2inputs_dim1 (CPU fallback): max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    }
}

// ==============================================================================
// Concat GPU 对拍：3 个输入沿 dim=1 拼接
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_3inputs_dim1_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::ConcatOperator op(1);

    auto in0 = make_input({1, 2, 3, 3}, 10);
    auto in1 = make_input({1, 4, 3, 3}, 20);
    auto in2 = make_input({1, 3, 3, 3}, 30);

    auto cpu_r = op.forward_multi({in0, in1, in2});
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    auto gpu_r = op.forward_multi_device({
        gpu::ComputeInput::from_cpu(in0, LayoutKind::image),
        gpu::ComputeInput::from_cpu(in1, LayoutKind::image),
        gpu::ComputeInput::from_cpu(in2, LayoutKind::image)
    });
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    // ⚠️ 本用例的输入**恒用 `from_cpu`** ⇒ 预期走算子内部 CPU 回退 ⇒ `has_gpu()==false`
    // ⇒ **else 分支才是实际执行的对拍路径**。P1 修复轮之前这里没有 else 分支，
    // 于是「下载 → 对拍 → 断言」整段从不执行（日志一行输出都没有）⇒ 只剩
    // `cpu_r.ok() && gpu_r.ok()` 两个真断言，属空转用例。两侧都必须比较：
    // 走 GPU 就与下载结果比，走 CPU 回退就与 `cpu.values()` 比（见 I1）。
    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "concat_3inputs_dim1: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    } else {
        float max_diff = max_abs_diff(cpu_r.value(), gpu_r.value().cpu.values());
        std::cout << "concat_3inputs_dim1 (CPU fallback): max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    }
}

// ==============================================================================
// LayoutAdaptor image→seq GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, layout_image_to_seq_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::LayoutAdaptorOperator op(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);

    // 输入: [1, 3, 2, 2] → 输出 [1, 4, 3]（T=H*W=4, C=3）
    auto in = make_input({1, 3, 2, 2}, 42);

    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    // 同 concat_3inputs_dim1：输入用 `from_cpu` ⇒ 预期 CPU 回退 ⇒ else 分支才是实际
    // 对拍路径（P1 修复轮前此处无 else ⇒ 整段对拍从未执行，见 I1）
    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "layout_image_to_seq: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    } else {
        float max_diff = max_abs_diff(cpu_r.value(), gpu_r.value().cpu.values());
        std::cout << "layout_image_to_seq (CPU fallback): max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    }
}

// ==============================================================================
// LayoutAdaptor seq→image GPU 对拍
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, layout_seq_to_image_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::LayoutAdaptorOperator op(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
    op.set_spatial(2, 2);

    auto in = make_input({1, 4, 3}, 42);

    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::sequence);
    auto gpu_r = op.forward_device(ci);
    DEBUG_EXPECT_TRUE(gpu_r.ok());

    // 同 layout_image_to_seq_gpu_vs_cpu：else 分支才是实际对拍路径（见 I1）
    if (gpu_r.value().has_gpu()) {
        auto gt = gpu_r.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(cpu_r.value(), gt.host_data());
        std::cout << "layout_seq_to_image: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    } else {
        float max_diff = max_abs_diff(cpu_r.value(), gpu_r.value().cpu.values());
        std::cout << "layout_seq_to_image (CPU fallback): max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    }
}

// ==============================================================================
// LayoutAdaptor 往返对拍：image→seq→image 应还原
// ==============================================================================
DEBUG_TEST_F(gpu_concat_layout_fixture, layout_roundtrip_gpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input({1, 3, 2, 2}, 99);

    // CPU 往返
    operators::LayoutAdaptorOperator op1(operators::LayoutAdaptorKind::IMAGE_TO_SEQ);
    auto seq_cpu = op1.forward(in);
    DEBUG_EXPECT_TRUE(seq_cpu.ok());

    operators::LayoutAdaptorOperator op2(operators::LayoutAdaptorKind::SEQ_TO_IMAGE);
    op2.set_spatial(2, 2);
    auto img_cpu = op2.forward(seq_cpu.value());
    DEBUG_EXPECT_TRUE(img_cpu.ok());

    // GPU 往返：先上传输入到 GPU
    gpu::GpuTensor gpu_in;
    ctx.allocate_gpu_tensor(gpu_in, in.size(), LayoutKind::image);
    gpu_in.set_host(in.values(), LayoutKind::image);
    gpu_in.set_shape({1, 3, 2, 2});  // [B,C,H,W]
    ctx.upload_to_gpu(gpu_in);

    auto seq_gpu = op1.forward_device(gpu::ComputeInput::from_gpu(gpu_in, LayoutKind::image));
    if (!seq_gpu.ok()) {
        std::cerr << "image_to_seq forward_device 失败: " << seq_gpu.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(seq_gpu.ok());

    auto img_gpu = op2.forward_device(
        gpu::ComputeInput::from_gpu(seq_gpu.value().gpu, LayoutKind::sequence));
    if (!img_gpu.ok()) {
        std::cerr << "seq_to_image forward_device 失败: " << img_gpu.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(img_gpu.ok());

    if (img_gpu.value().has_gpu()) {
        auto gt = img_gpu.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        float max_diff = max_abs_diff(img_cpu.value(), gt.host_data());
        std::cout << "layout_roundtrip: max_diff=" << max_diff << std::endl;
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    }
}

// ==============================================================================
// P1：Concat「全部输入都在 GPU」时的 shader 路径对拍
//
// 背景：既有用例（上面的 concat_2inputs_dim1 / concat_3inputs_dim1）恒用
// `ComputeInput::from_cpu` ⇒ 命中 concat_operator.cpp 的 `all_gpu` 门
// （任一输入非 GPU 即整体回退 CPU）⇒ **shader 路径从未被执行过**。
// 因此下面的用例一律把每个输入都上传到 GPU 并用 `from_gpu` 构造，
// 并断言「输出确实在 GPU」（took_shader_path），否则本用例就是假绿。
// ==============================================================================

// 生成「值可直读」的确定性张量：data[i] = base + i
static Tensor make_ramp(const std::vector<size_t>& shape, float base) {
    Tensor t(shape);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = base + static_cast<float>(i);
    }
    return t;
}

// 全 GPU 输入 concat 对拍结果（断言只能写在用例体内，helper 内不可用 DEBUG_EXPECT_*）
struct full_gpu_concat_result {
    bool cpu_ok = false;             // CPU 参考前向成功（参考语义：[p][c][s]）
    bool gpu_ok = false;             // forward_multi_device 返回 success
    bool took_shader_path = false;   // 输出在 GPU ⇒ 确实走了 shader（未静默回退 CPU）
    bool download_ok = false;        // 输出下载成功
    size_t n_gpu = 0;                // 下载回来的元素数
    size_t n_cpu = 0;                // CPU 参考元素数
    float max_diff = 0.0f;           // 仅在长度一致时有效
    size_t n_nonfinite = 0;          // 非有限值计数（max_diff 对 NaN 是盲的）
    bool any_mismatch = false;       // 是否存在不一致元素
    size_t first_mismatch = 0;       // 首个不一致下标
    std::vector<float> gpu_values;   // 下载回来的输出（供用例直接读期望值）
    std::string message;             // 失败原因（供打印）
};

// 测量：对**已构造好的** GPU 输入调 forward_multi_device，并与 CPU 参考对拍
//
// P1 修复轮（M3）：从 run_concat_all_gpu 里拆出来 —— 测量段要能被「手工构造 GPU 输入」
// 的用例（缺 shape/host 元数据的形态）复用，避免两处对拍逻辑漂移。
static full_gpu_concat_result measure_concat_gpu(compute::compute_context& ctx,
                                                 operators::ConcatOperator& op,
                                                 const std::vector<gpu::ComputeInput>& gpu_inputs,
                                                 const Tensor& cpu_ref) {
    full_gpu_concat_result r;
    r.cpu_ok = true;
    r.n_cpu = cpu_ref.size();

    auto gpu_r = op.forward_multi_device(gpu_inputs);
    r.gpu_ok = gpu_r.ok();
    if (!r.gpu_ok) { r.message = "GPU 前向失败: " + gpu_r.message(); return r; }

    // 关键取证：输出是否在 GPU。输出在 CPU 说明走了 CPU 回退（对消用例可用，对
    // 「必须走 shader」的用例则失去意义 ⇒ 由调用方的 took_shader_path 断言覆盖）。
    r.took_shader_path = gpu_r.value().has_gpu();

    // 与 CPU 参考对拍（同一段逻辑同时吃「下载回来的 host_data」与「CPU 回退的 cpu.values()」）
    auto compare = [&](const auto& vals) {
        for (size_t i = 0; i < r.n_cpu; ++i) {
            float d = std::fabs(cpu_ref.data()[i] - vals[i]);
            if (!std::isfinite(vals[i])) ++r.n_nonfinite;
            if (d > r.max_diff) r.max_diff = d;
            if (d > k_diff_threshold && !r.any_mismatch) {
                r.any_mismatch = true;
                r.first_mismatch = i;
            }
        }
    };

    if (r.took_shader_path) {
        auto gt = gpu_r.value().gpu.share_buffer();
        r.download_ok = ctx.download_from_gpu(gt);
        if (!r.download_ok) { r.message = "输出下载失败"; return r; }
        r.n_gpu = gt.host_data().size();
        r.gpu_values.assign(gt.host_data().begin(), gt.host_data().end());
        if (r.n_gpu != r.n_cpu) { r.message = "长度不一致"; return r; }
        compare(gt.host_data());
    } else {
        r.download_ok = true;            // CPU 回退无需下载
        r.n_gpu = gpu_r.value().cpu.size();
        r.gpu_values.assign(gpu_r.value().cpu.values().begin(),
                            gpu_r.value().cpu.values().end());
        if (r.n_gpu != r.n_cpu) { r.message = "长度不一致（CPU 回退）"; return r; }
        compare(gpu_r.value().cpu.values());
    }
    return r;
}

// 全部输入上传 GPU → from_gpu → forward_multi_device → 与 CPU 参考对拍
static full_gpu_concat_result run_concat_all_gpu(compute::compute_context& ctx,
                                                 int dim,
                                                 const std::vector<Tensor>& inputs) {
    full_gpu_concat_result r;
    operators::ConcatOperator op(dim);

    // CPU 参考（concat_operator.cpp 的 [p][c][s] 布局是权威语义）
    auto cpu_r = op.forward_multi(inputs);
    r.cpu_ok = cpu_r.ok();
    if (!r.cpu_ok) { r.message = "CPU 参考前向失败: " + cpu_r.message(); return r; }
    r.n_cpu = cpu_r.value().size();

    // 构造全 GPU 输入
    std::vector<gpu::ComputeInput> gpu_inputs;
    gpu_inputs.reserve(inputs.size());
    for (auto& t : inputs) {
        gpu::GpuTensor gt;
        if (!ctx.allocate_gpu_tensor(gt, t.size(), LayoutKind::image)) {
            r.message = "分配输入 GPU 缓冲失败"; return r;
        }
        gt.set_host(t.values(), LayoutKind::image);
        gt.set_shape(t.shape());
        if (!ctx.upload_to_gpu(gt)) { r.message = "输入上传 GPU 失败"; return r; }
        gpu_inputs.push_back(gpu::ComputeInput::from_gpu(gt, LayoutKind::image));
    }
    for (auto& ci : gpu_inputs) {
        if (!ci.has_gpu()) { r.message = "输入未落到 GPU（from_gpu 无效）"; return r; }
    }

    return measure_concat_gpu(ctx, op, gpu_inputs, cpu_r.value());
}

// 统一的打印 + 断言（只传不回；用例体内使用）
//
// ⚠️ 这里刻意用 `DEBUG_EXPECT_TRUE(a < b)` 而不是 `DEBUG_EXPECT_LT(a, b)`：
// debug::test 的 expect_lt_impl 先做**字符串**比较（`actual1 < actual2`）再回退数值，
// 而 `"105" < "1e-05"` 在字典序下为 true ⇒ `DEBUG_EXPECT_LT(max_diff, 1e-5f)`
// 会**静默放过** max_diff=105 这种明显错值（本任务实测踩中）。
#define CONCAT_ALL_GPU_PRINT(tag, r, expect_elems)                                          \
    do {                                                                                    \
        std::cout << tag << ": took_shader=" << (r).took_shader_path                        \
                  << " n_gpu=" << (r).n_gpu << " n_cpu=" << (r).n_cpu                       \
                  << " max_diff=" << (r).max_diff                                           \
                  << " nonfinite=" << (r).n_nonfinite                                       \
                  << " first_mismatch=" << (r).first_mismatch                               \
                  << " msg=[" << (r).message << "]" << std::endl;                           \
        DEBUG_EXPECT_TRUE((r).cpu_ok);                                                      \
        DEBUG_EXPECT_TRUE((r).gpu_ok);                                                      \
        DEBUG_EXPECT_TRUE((r).took_shader_path);   /* 不得静默回退 CPU */                    \
        DEBUG_EXPECT_TRUE((r).download_ok);                                                 \
        DEBUG_EXPECT_EQ(static_cast<size_t>(expect_elems), (r).n_gpu);                      \
        DEBUG_EXPECT_EQ((r).n_cpu, (r).n_gpu);                                              \
        DEBUG_EXPECT_EQ(static_cast<size_t>(0), (r).n_nonfinite);                           \
        DEBUG_EXPECT_TRUE((r).max_diff < k_diff_threshold);                                 \
    } while (0)

// ------------------------------------------------------------------------------
// 用例 A：已知最小复现 [1,4,6,6] × 2、dim=1（prefix=1、suffix=36、total_dim=8）
// 期望值可直读：out[0]==0、out[36]==36（in0 第 1 通道首元素）、out[144]==1000（in1 首元素）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_all_gpu_dim1_prefix1_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in0 = make_ramp({1, 4, 6, 6}, 0.0f);      // 0..143
    auto in1 = make_ramp({1, 4, 6, 6}, 1000.0f);   // 1000..1143

    auto r = run_concat_all_gpu(ctx, 1, {in0, in1});
    CONCAT_ALL_GPU_PRINT("[A] concat_all_gpu [1,4,6,6]x2 dim=1", r, 288);

    // 直接读期望值（逐元素可推理，不依赖随机数）
    if (r.download_ok && r.gpu_values.size() == 288) {
        DEBUG_EXPECT_EQ(0.0f, r.gpu_values[0]);       // out[0] = in0[0]
        DEBUG_EXPECT_EQ(36.0f, r.gpu_values[36]);     // out[36] = in0[36]（第 1 通道首元素）
        DEBUG_EXPECT_EQ(143.0f, r.gpu_values[143]);   // out[143] = in0 末元素
        DEBUG_EXPECT_EQ(1000.0f, r.gpu_values[144]);  // out[144] = in1[0]
        DEBUG_EXPECT_EQ(1143.0f, r.gpu_values[287]);  // out[287] = in1 末元素
    } else {
        DEBUG_EXPECT_TRUE(false);  // 未能取到输出样本 ⇒ 用例必须红（不得空转绿）
    }
}

// ------------------------------------------------------------------------------
// 用例 B1：prefix > 1 钉住写侧 —— [2,4,6,6] × 2、dim=1
// prefix=2、suffix=36、total_dim=8、total_elems=576
// 期望：out[p][c][s]，p 在最外层 ⇒ out[0..287] 是 p=0 段、out[288..575] 是 p=1 段
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_all_gpu_prefix_gt_1_dim1_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in0 = make_ramp({2, 4, 6, 6}, 0.0f);      // 0..287
    auto in1 = make_ramp({2, 4, 6, 6}, 1000.0f);   // 1000..1287

    auto r = run_concat_all_gpu(ctx, 1, {in0, in1});
    CONCAT_ALL_GPU_PRINT("[B1] concat_all_gpu [2,4,6,6]x2 dim=1 (prefix=2)", r, 576);

    if (r.download_ok && r.gpu_values.size() == 576) {
        // p=0 段：out[s] = in0[s]（s<144）、out[144+s] = in1[s]
        DEBUG_EXPECT_EQ(0.0f, r.gpu_values[0]);
        DEBUG_EXPECT_EQ(143.0f, r.gpu_values[143]);
        DEBUG_EXPECT_EQ(1000.0f, r.gpu_values[144]);
        DEBUG_EXPECT_EQ(1143.0f, r.gpu_values[287]);
        // p=1 段：out[288+s] = in0[144+s] ⇒ out[288] == 144；out[432] == 1000+144 == 1144
        DEBUG_EXPECT_EQ(144.0f, r.gpu_values[288]);
        DEBUG_EXPECT_EQ(287.0f, r.gpu_values[431]);
        DEBUG_EXPECT_EQ(1144.0f, r.gpu_values[432]);
        DEBUG_EXPECT_EQ(1287.0f, r.gpu_values[575]);
    } else {
        DEBUG_EXPECT_TRUE(false);
    }
}

// ------------------------------------------------------------------------------
// 用例 B2：沿 dim=2 的 prefix > 1 —— [1,6,2,3] + [1,6,3,3]
// prefix=6、suffix=3、dim_sizes=[2,3]、total_dim=5、total_elems=90
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_all_gpu_prefix_gt_1_dim2_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in0 = make_ramp({1, 6, 2, 3}, 0.0f);      // 0..35
    auto in1 = make_ramp({1, 6, 3, 3}, 1000.0f);   // 1000..1053

    auto r = run_concat_all_gpu(ctx, 2, {in0, in1});
    CONCAT_ALL_GPU_PRINT("[B2] concat_all_gpu [1,6,2,3]+[1,6,3,3] dim=2 (prefix=6,suffix=3)", r, 90);

    if (r.download_ok && r.gpu_values.size() == 90) {
        // 每 p 段 15 元素 = [c=0..1 来自 in0 的 6 个] + [c=2..4 来自 in1 的 9 个]
        DEBUG_EXPECT_EQ(0.0f, r.gpu_values[0]);       // p=0,c=0 段首 = in0[0]
        DEBUG_EXPECT_EQ(5.0f, r.gpu_values[5]);       // p=0,c=0 段末 = in0[5]
        DEBUG_EXPECT_EQ(1000.0f, r.gpu_values[6]);    // p=0,c=2 段首 = in1[0]
        DEBUG_EXPECT_EQ(1008.0f, r.gpu_values[14]);   // p=0,c=4 段末 = in1[8]
        DEBUG_EXPECT_EQ(8.0f, r.gpu_values[17]);      // p=1,c=0 段末 = in0[8]
        DEBUG_EXPECT_EQ(12.0f, r.gpu_values[30]);     // p=2,c=0 段首 = in0[12]
        DEBUG_EXPECT_EQ(1018.0f, r.gpu_values[36]);   // p=2,c=2 段首 = in1[18]
    } else {
        DEBUG_EXPECT_TRUE(false);
    }
}

// ------------------------------------------------------------------------------
// 用例 B3：边界 suffix == 1（沿最后一个维度拼）—— [1,2,3,4] + [1,2,3,5]、dim=3
// prefix=6、suffix=1、dim_sizes=[4,5]、total_dim=9、total_elems=54
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_all_gpu_suffix1_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in0 = make_ramp({1, 2, 3, 4}, 0.0f);      // 0..23
    auto in1 = make_ramp({1, 2, 3, 5}, 1000.0f);   // 1000..1029

    auto r = run_concat_all_gpu(ctx, 3, {in0, in1});
    CONCAT_ALL_GPU_PRINT("[B3] concat_all_gpu [1,2,3,4]+[1,2,3,5] dim=3 (prefix=6,suffix=1)", r, 54);

    if (r.download_ok && r.gpu_values.size() == 54) {
        // 每个 p 段：out[p*9 + 0..3] = in0[p*4 + 0..3]，out[p*9 + 4..8] = in1[p*5 + 0..4]
        DEBUG_EXPECT_EQ(0.0f, r.gpu_values[0]);
        DEBUG_EXPECT_EQ(3.0f, r.gpu_values[3]);
        DEBUG_EXPECT_EQ(1000.0f, r.gpu_values[4]);
        DEBUG_EXPECT_EQ(4.0f, r.gpu_values[9]);       // p=1 段首元素 = in0[4]
    } else {
        DEBUG_EXPECT_TRUE(false);
    }
}

// ------------------------------------------------------------------------------
// 用例 B4（P1 修复轮 I2）：**3 输入**全 GPU 拼接 —— 生产同形覆盖
//
// 背景：用例 A/B1/B2/B3 全是 **2 输入**，而生产链上的 concat 是 3 输入
// （`test_gpu_c2f.cpp:1764-1772` 的 `cat1 = concat(c1, c2, input)`）。宿主的
// `dim_sizes` 收集与核内的 `cum` 累加都是**多输入循环**，`i ≥ 2` 的路径
// （`cum` 二次累加 / 第三段 c 区间）此前在 GPU 侧零覆盖。
//
// 形状：in0 [2,2,3,3] + in1 [2,3,3,3] + in2 [2,4,3,3]、dim=1
//   ⇒ prefix=2、suffix=9、dim_sizes=[2,3,4]、total_dim=9、total_elems=2*9*9=162
//   既跨 i≥2（第三段 c∈[5,9)），又跨 prefix>1（p=1 段）—— 两者同时压到内核上。
// 期望值可直读（make_ramp：data[i] = base + i）：
//   [p=0] out[0]=0(i0,c=0,s=0) out[17]=17(i0,c=1 末) out[18]=1000(i1 首)
//         out[44]=1026(i1,c=4 末) out[45]=2000(i2 首) out[80]=2035(i2,c=8 末)
//   [p=1] out[81]=18(i0 第 2 个 p 段首) out[99]=1027(i1) out[126]=2036(i2 首)
//         out[161]=2071(i2 末元素)
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_all_gpu_3inputs_prefix_gt_1_dim1_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in0 = make_ramp({2, 2, 3, 3}, 0.0f);      // 0..35
    auto in1 = make_ramp({2, 3, 3, 3}, 1000.0f);   // 1000..1053
    auto in2 = make_ramp({2, 4, 3, 3}, 2000.0f);   // 2000..2071

    auto r = run_concat_all_gpu(ctx, 1, {in0, in1, in2});
    CONCAT_ALL_GPU_PRINT("[B4] concat_all_gpu [2,2,3,3]+[2,3,3,3]+[2,4,3,3] dim=1 (3 输入,prefix=2)",
                         r, 162);

    if (r.download_ok && r.gpu_values.size() == 162) {
        DEBUG_EXPECT_EQ(0.0f, r.gpu_values[0]);        // p=0,i=0 段首
        DEBUG_EXPECT_EQ(17.0f, r.gpu_values[17]);      // p=0,i=0 段末（c=1）
        DEBUG_EXPECT_EQ(1000.0f, r.gpu_values[18]);    // p=0,i=1 段首
        DEBUG_EXPECT_EQ(1026.0f, r.gpu_values[44]);    // p=0,i=1 段末（c=4）
        DEBUG_EXPECT_EQ(2000.0f, r.gpu_values[45]);    // p=0,i=2 段首 ← cum 二次累加
        DEBUG_EXPECT_EQ(2035.0f, r.gpu_values[80]);    // p=0,i=2 段末（c=8）
        DEBUG_EXPECT_EQ(18.0f, r.gpu_values[81]);      // p=1 段首
        DEBUG_EXPECT_EQ(1027.0f, r.gpu_values[99]);    // p=1,i=1 段首
        DEBUG_EXPECT_EQ(2036.0f, r.gpu_values[126]);   // p=1,i=2 段首
        DEBUG_EXPECT_EQ(2071.0f, r.gpu_values[161]);   // 末元素
    } else {
        DEBUG_EXPECT_TRUE(false);  // 未能取到输出样本 ⇒ 用例必须红（不得空转绿）
    }
}

// ------------------------------------------------------------------------------
// DX12/HLSL 侧：与用例 A 同形（[1,4,6,6] × 2、dim=1、prefix=1）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_dx12_fixture, concat_all_gpu_dim1_prefix1_matches_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用（无法验证 HLSL 分支，如实声明 SKIP）" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in0 = make_ramp({1, 4, 6, 6}, 0.0f);
    auto in1 = make_ramp({1, 4, 6, 6}, 1000.0f);

    auto r = run_concat_all_gpu(ctx, 1, {in0, in1});
    CONCAT_ALL_GPU_PRINT("[DX12-A] concat_all_gpu [1,4,6,6]x2 dim=1 (HLSL)", r, 288);
}

// ------------------------------------------------------------------------------
// DX12/HLSL 侧：与用例 B1 同形（[2,4,6,6] × 2、dim=1、prefix=2 ⇒ 钉住写侧）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_dx12_fixture, concat_all_gpu_prefix_gt_1_dim1_matches_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用（无法验证 HLSL 分支，如实声明 SKIP）" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in0 = make_ramp({2, 4, 6, 6}, 0.0f);
    auto in1 = make_ramp({2, 4, 6, 6}, 1000.0f);

    auto r = run_concat_all_gpu(ctx, 1, {in0, in1});
    CONCAT_ALL_GPU_PRINT("[DX12-B1] concat_all_gpu [2,4,6,6]x2 dim=1 (HLSL, prefix=2)", r, 576);
}

// ------------------------------------------------------------------------------
// DX12/HLSL 侧（P1 修复轮 I2）：与用例 B4 同形的 **3 输入** 全 GPU 拼接
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_dx12_fixture, concat_all_gpu_3inputs_prefix_gt_1_dim1_matches_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用（无法验证 HLSL 分支，如实声明 SKIP）" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in0 = make_ramp({2, 2, 3, 3}, 0.0f);
    auto in1 = make_ramp({2, 3, 3, 3}, 1000.0f);
    auto in2 = make_ramp({2, 4, 3, 3}, 2000.0f);

    auto r = run_concat_all_gpu(ctx, 1, {in0, in1, in2});
    CONCAT_ALL_GPU_PRINT("[DX12-B4] concat_all_gpu 3 输入 dim=1 (HLSL, prefix=2)", r, 162);
}

// ------------------------------------------------------------------------------
// M3（P1 修复轮）：输入缺 shape/host 元数据时**不得静默丢弃**
//
// 复现形态（无需改被测代码即可构造，全部走公开 API）：
//   输入 0 = 正常 GPU 张量（有 buffer + shape）
//   输入 1 = 「裸」GPU 张量：只 `set_buffer(buf, count)`（缓冲里确有数据），
//            但 **既无 shape 也无 host 镜像** —— 即上游只 set_buffer 包装既有缓冲的形态
//            （`GpuTensor::has_shape() == false`、`has_host() == false`）。
// 旧实现（`concat_operator.cpp` 的 `all_gpu = false; break;`，该赋值此后无读取）在 i≥1
// 遇到该形态时只 break：
//   dim_sizes 短一截 ⇒ 缺失槽位在 push constant 打包处补 0 ⇒ 该输入的整段数据被
//   **静默丢弃**（算子仍返回 success、输出仍在 GPU、total_dim/total_elems/输出 shape
//   三者自洽 ⇒ 既不回退也不报错）。
// 现契约：能反推维长（元素数 = prefix*dim*suffix 整除）⇒ 正确拼接并**保持 GPU 路径**；
//   元素数不可用/不自洽 ⇒ 与「非全 GPU」同归口走 CPU 回退（那里会被 CPU 前向的形状
//   校验响亮拒绝）。**任何情况下都不得返回「丢了输入却看起来成功」的结果。**
//
// 阶段 a：元素数与模型自洽（144 = 36*4）⇒ 期望「完整长度 + 数值正确」的前后翻转证据
// 阶段 b：元素数与模型不自洽（145 非 36 的整数倍）⇒ 期望响亮失败（或完整正确结果）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(gpu_concat_layout_fixture, concat_all_gpu_missing_metadata_not_silently_dropped) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in0 = make_ramp({1, 4, 6, 6}, 0.0f);      // 0..143
    auto in1 = make_ramp({1, 4, 6, 6}, 1000.0f);   // 1000..1143

    operators::ConcatOperator op(1);
    auto cpu_r = op.forward_multi({in0, in1});
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    const size_t n_ref = cpu_r.value().size();     // 288

    // 输入 0：正常张量（有 shape，数据上传到 GPU）
    gpu::GpuTensor g0;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(g0, in0.size(), LayoutKind::image));
    g0.set_host(in0.values(), LayoutKind::image);
    g0.set_shape(in0.shape());
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(g0));

    // 把 in1 的数据上传进缓冲后，再用「裸视图」包一层：只带缓冲 + 元素计数
    auto make_bare = [&](size_t element_count) -> gpu::GpuTensor {
        gpu::GpuTensor full;
        if (!ctx.allocate_gpu_tensor(full, in1.size(), LayoutKind::image)) return gpu::GpuTensor{};
        full.set_host(in1.values(), LayoutKind::image);
        full.set_shape(in1.shape());
        if (!ctx.upload_to_gpu(full)) return gpu::GpuTensor{};
        gpu::GpuTensor bare;
        bare.set_buffer(full.buffer(), element_count, LayoutKind::image);  // 刻意不设 shape/host
        return bare;
    };

    // ── 阶段 a：自洽元素数（144） ──
    auto bare_a = make_bare(in1.size());
    DEBUG_EXPECT_TRUE(bare_a.has_gpu_buffer());
    DEBUG_EXPECT_TRUE(!bare_a.has_shape());          // 形态前提：无 shape
    DEBUG_EXPECT_TRUE(!bare_a.has_host());           // 形态前提：无 host 镜像
    DEBUG_EXPECT_EQ(in1.size(), bare_a.element_count());

    auto r_a = measure_concat_gpu(ctx, op,
        {gpu::ComputeInput::from_gpu(g0, LayoutKind::image),
         gpu::ComputeInput::from_gpu(bare_a, LayoutKind::image)},
        cpu_r.value());
    std::cout << "[M3a] bare(自洽 count=" << in1.size() << ")"
              << ": ok=" << r_a.gpu_ok << " took_shader=" << r_a.took_shader_path
              << " n_gpu=" << r_a.n_gpu << " n_ref=" << n_ref
              << " max_diff=" << r_a.max_diff << " msg=[" << r_a.message << "]" << std::endl;
    // 修前签名：success + took_shader=1 + n_gpu = 144（= in0 的元素数，in1 被整段丢弃）
    // ⇒ 下面的长度断言在修前**必红**（反例取证）；修后应完整（288）且 max_diff≈0
    DEBUG_EXPECT_EQ(n_ref, r_a.n_gpu);
    DEBUG_EXPECT_TRUE(r_a.max_diff < k_diff_threshold);

    // ── 阶段 b：不自洽元素数（145，非 prefix*suffix=36 的整数倍） ──
    auto bare_b = make_bare(in1.size() + 1);
    DEBUG_EXPECT_TRUE(bare_b.has_gpu_buffer());
    DEBUG_EXPECT_TRUE(!bare_b.has_shape());

    auto r_b = measure_concat_gpu(ctx, op,
        {gpu::ComputeInput::from_gpu(g0, LayoutKind::image),
         gpu::ComputeInput::from_gpu(bare_b, LayoutKind::image)},
        cpu_r.value());
    std::cout << "[M3b] bare(不自洽 count=" << (in1.size() + 1) << ")"
              << ": ok=" << r_b.gpu_ok << " took_shader=" << r_b.took_shader_path
              << " n_gpu=" << r_b.n_gpu << " n_ref=" << n_ref
              << " max_diff=" << r_b.max_diff << " msg=[" << r_b.message << "]" << std::endl;
    // 不得静默丢弃：要么响亮失败（带明确原因），要么产出完整且正确的结果
    DEBUG_EXPECT_TRUE(!r_b.gpu_ok || (r_b.n_gpu == n_ref && r_b.max_diff < k_diff_threshold));
    DEBUG_EXPECT_TRUE(r_b.gpu_ok || !r_b.message.empty());   // 失败必须带原因（不得无声）
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
