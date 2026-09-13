// test_gpu_c2f.cpp - C2f 复合算子 GPU 前向（GPU 驻留全链）对拍测试
//
// 验证（spec S4「C2f GPU 前向编排」）：
// - **from_cpu 输入**：`ComputeInput::from_cpu` 时 GPU 路径不得整体回退 —— 输入仍在 CPU
//   也必须是「本层上传一次 → 全链 GPU 驻留」，返回结果 has_gpu() 为真，且与 CPU forward
//   逐元素一致。这是 D1（原计划「测试用 from_cpu 却要求 in.gpu 4D shape」⇒ 恒失败并静默
//   回退，覆盖率为零）修复的正面证据。
// - **from_gpu 输入**：输入已在 GPU 时走共享缓冲（零传输）链路，同样对拍。
// - **DX12 夹具**：原生 HLSL 路线下同一对拍（无 DX12 设备时安全跳过）。
// - **CPU 设备回退**：设备=CPU 时 forward_device 走 CPU 前向并返回 CPU 结果（行为不变）。
// - **sync_cpu_backward_cache_from_gpu**：GPU 前向后回退 CPU backward 前调用，返回 true，
//   且此前必然失败的 `backward()` 转为成功、梯度有限。
//
// 对拍阈值 1e-3f（计划约定）；每个用例都打印实际数值，避免「跳过也绿」的真空绿。
//
// 编译：cmake --build build --config Release --target test_gpu_c2f

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/basic/parameter.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <string>
#include <vector>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-3f;

// 夹具配置（照计划）：in=8, out=8, n=2, shortcut=true，输入 [1,8,8,8]
// → hidden=4，4 个分支各 4 通道，cat 16 通道，cv2 in=16/out=8
static constexpr size_t k_in_ch = 8;
static constexpr size_t k_out_ch = 8;
static constexpr size_t k_n = 2;
static constexpr size_t k_batch = 1;
static constexpr size_t k_h = 8;
static constexpr size_t k_w = 8;

// 两个后端各一套夹具（fixture 决定后端；ctx.initialize 已初始化时为 no-op）
class gpu_c2f_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

class gpu_c2f_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 输入数据：[-1, 1) 伪随机（同 seed 可复现）
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// 构造 C2f（in=8, out=8, n=2, shortcut=true）。
// 注意：DEBUG_EXPECT_* 断言宏只在 DEBUG_TEST_F 用例体内可用，
// 故此处返回 bool，由调用方在用例体内断言。
static bool build_c2f(operators::C2fOperator& op, std::mt19937& rng) {
    OperatorConfig cfg;
    cfg.type = "c2f";
    cfg.params["in_channels"]  = static_cast<int>(k_in_ch);
    cfg.params["out_channels"] = static_cast<int>(k_out_ch);
    cfg.params["n"]            = static_cast<int>(k_n);
    cfg.params["shortcut"]     = true;
    if (!op.setup(cfg).ok()) return false;
    if (!op.init_params(rng).ok()) return false;
    return true;
}

// 对拍结果（断言在用例体内做：helper 里不能用 DEBUG_EXPECT_*）
struct diff_result {
    bool ok = false;              // 下载成功且长度一致（逐元素比较有效）
    float max_diff = 0.0f;
    size_t n_gpu = 0;             // 下载回来的元素数
    size_t n_cpu = 0;             // CPU 参考元素数
};

// 下载 GPU 输出并与 CPU 参考逐元素比较；长度不一致直接判失败
// （长度断言是防空绿的关键：整体输出丢失/为空时若只比前缀会「通过」）
static diff_result download_and_diff(compute::compute_context& ctx,
                                     const gpu::GpuTensor& gpu_out,
                                     const Tensor& cpu_ref) {
    diff_result d;
    d.n_cpu = cpu_ref.size();
    gpu::GpuTensor dl = gpu_out.share_buffer();
    if (!ctx.download_from_gpu(dl)) return d;
    d.n_gpu = dl.host_data().size();
    if (d.n_gpu != d.n_cpu) return d;
    for (size_t i = 0; i < d.n_cpu; ++i) {
        d.max_diff = std::max(d.max_diff, std::fabs(dl.host_data()[i] - cpu_ref.data()[i]));
    }
    d.ok = true;
    return d;
}

// ── 用例 1：GL 后端 + from_cpu 输入（D1 修复的直接证据：输入在 CPU 也走 GPU） ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_from_cpu_input_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 3);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) {
        std::cout << "[C2f CPU] forward 失败: " << cpu_r.message() << std::endl;
        return;
    }

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward GL/from_cpu] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    // D1：输入只有 CPU 数据，GPU 路径必须仍然产出 GPU 结果（而不是整体回退 CPU）
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);   // 长度断言：整体输出丢失必红（防真空绿）
    if (!d.ok) {
        std::cout << "[C2f forward GL/from_cpu] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward GL/from_cpu] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << ")" << std::endl;
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

// ── 用例 2：GL 后端 + from_gpu 输入（GPU→GPU 零传输共享链路） ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_from_gpu_input_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 5);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    // 输入自行上传到 GPU：前层产物已在 GPU 的等价形态（零传输共享）
    gpu::GpuTensor gpu_in;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gpu_in, in.size(), LayoutKind::image));
    if (!gpu_in.has_gpu_buffer()) return;
    gpu_in.set_host(in.values(), LayoutKind::image);
    gpu_in.set_shape({k_batch, k_in_ch, k_h, k_w});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(gpu_in));

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_gpu(gpu_in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward GL/from_gpu] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);
    if (!d.ok) {
        std::cout << "[C2f forward GL/from_gpu] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward GL/from_gpu] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << ")" << std::endl;
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

// ── 用例 3：CPU 设备回退（设备=CPU：不误用 GPU，行为与既有 CPU 路径一致） ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_device_falls_back_to_cpu) {
    operators::C2fOperator op_a;
    operators::C2fOperator op_b;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_a, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_b, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 9);

    auto cpu_r = op_a.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    op_b.set_compute_device(compute::compute_device::CPU);
    auto res = op_b.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(res.ok());
    if (!res.ok()) {
        std::cout << "[C2f forward CPU 回退] 失败: " << res.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());
    DEBUG_EXPECT_EQ(res.value().cpu.size(), cpu_r.value().size());
    if (res.value().cpu.size() != cpu_r.value().size()) return;
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_r.value().size(); ++i) {
        max_diff = std::max(max_diff,
                            std::fabs(res.value().cpu.data()[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[C2f forward CPU 回退] max_diff=" << max_diff
              << " (n=" << res.value().cpu.size() << ", has_gpu="
              << (res.value().has_gpu() ? 1 : 0) << ")" << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ── 用例 4：GPU 前向后 sync_cpu_backward_cache_from_gpu → CPU backward 可用 ──
// 判别对：GPU 前向后**未 sync** 直接 backward 必失败（cached_flows_ 为空）；
// sync 返回 true 后同一 backward 必须成功且梯度有限 —— 这就是本任务 sync 实现的证据。
DEBUG_TEST_F(gpu_c2f_fixture, sync_cpu_backward_cache_enables_cpu_backward) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::C2fOperator op_g;
    std::mt19937 r(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 11);
    auto grad = make_input({k_batch, k_out_ch, k_h, k_w}, 13);   // 上游梯度（4D）

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) {
        std::cout << "[C2f sync] GPU 前向失败: " << gpu_r.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    // ① 未 sync：CPU backward 必须显式失败（前向缓存未建立）—— 反例锚定 sync 的必要性
    auto bwd_before = op_g.backward(grad);
    DEBUG_EXPECT_FALSE(bwd_before.ok());
    std::cout << "[C2f sync/未 sync] CPU backward: "
              << (bwd_before.ok() ? "成功（异常）" : "按预期失败: " + bwd_before.message())
              << std::endl;

    // ② sync：下载驻留分支缓冲 + 遍历子算子重建 CPU 反向缓存
    const bool synced = op_g.sync_cpu_backward_cache_from_gpu();
    DEBUG_EXPECT_TRUE(synced);
    if (!synced) {
        std::cout << "[C2f sync] sync_cpu_backward_cache_from_gpu 返回 false" << std::endl;
        return;
    }

    // ③ sync 后 CPU backward 必须成功且数值有限
    auto bwd = op_g.backward(grad);
    DEBUG_EXPECT_TRUE(bwd.ok());
    if (!bwd.ok()) {
        std::cout << "[C2f sync/已 sync] CPU backward 失败: " << bwd.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(bwd.value().ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(bwd.value().shape()[1], k_in_ch);
    size_t n_nan = 0;
    float max_abs = 0.0f;
    for (size_t i = 0; i < bwd.value().size(); ++i) {
        const float v = bwd.value().data()[i];
        if (!std::isfinite(v)) ++n_nan;
        max_abs = std::max(max_abs, std::fabs(v));
    }
    std::cout << "[C2f sync/已 sync] CPU backward 成功: grad_input n=" << bwd.value().size()
              << " max_abs=" << max_abs << " 非有限元素=" << n_nan << std::endl;
    DEBUG_EXPECT_EQ(n_nan, static_cast<size_t>(0));
}

// ── 用例 5：DX12 后端（原生 HLSL 全链编译并真实执行；无 DX12 设备时安全跳过） ──
DEBUG_TEST_F(gpu_c2f_dx12_fixture, forward_from_cpu_input_matches_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 3);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward DX12/from_cpu] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);
    if (!d.ok) {
        std::cout << "[C2f forward DX12/from_cpu] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward DX12/from_cpu] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << ")" << std::endl;
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
