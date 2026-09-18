// test_gpu_sppf.cpp - SPPF 复合算子 GPU 前向（分支驻留子链委托）+ 回退 sync 测试
//
// 验证（与 test_gpu_c2f.cpp 同型：双后端夹具 / 长度断言 / 数值门禁 / 跳过守卫）：
// - **sppf_forward_gpu_vs_cpu（GL）**：`ComputeInput::from_cpu` 下 forward_device 必须走
//   GPU 驻留子链（cv1 → mp1..3 → cat → cv2），结果 has_gpu() 为真且与 CPU forward 逐元素
//   一致；含**长度断言**（整体输出丢失/为空时不能真空通过）。
// - **sppf_two_rounds_sync_keeps_backward_valid（GL）**：连续两轮
//   `forward_device → sync_cpu_backward_cache_from_gpu() → backward(cpu_grad)`。
//   本用例钉的是「同型一次性闩锁」：sppf_operator.cpp 的 sync 以
//   `if (cached_x0_.size() > 0) return true;` 早退，而 cached_x0_..x3_ 只在 CPU forward
//   与 sync 末尾赋值、**从不清理**；叶子算子（conv2d/silu）的 GPU 前向在「前层 GPU 共享、
//   无 host 镜像」时会主动清空自身 CPU 反向缓存，故若第 2 轮 sync 早退，回退 CPU backward
//   会读到空叶子缓存（SiluOperator::backward 缺少前向缓存）。
// - **DX12 同型用例**：原生 HLSL 路线下同一两轮路径（无 DX12 设备时安全跳过；数值行仍打印，
//   以区分「真跑过」与「跳过」）。
// - **sppf_forward_non_gpu_behavior**：设备=CPU（或 ctx 不可用）时 SPPF::forward_device
//   **返回 failure(unavailable)**（注意：与 C2f 不同，SPPF 没有 CPU 回退分支），
//   而 CPU forward/backward 行为不变。
//
// 对拍阈值 1e-3f（计划约定）；每个用例都打印实际数值，避免「跳过也绿」的真空绿。
//
// ⚠️ 现状（2026-09-13 实测，先行记录，供后续修复对齐）：用例 1/2/3 目前**恒红**，且**不是**
// 闩锁判据导致的 —— 它们在第 1 轮 GPU 前向就失败于 mp1：
//   `SPPF GPU: mp1 失败: MaxPool GPU 回退缺少 CPU 输入`
// 根因（已用隔离探针实测，非推测）：
//   ① SPPF 内部 MaxPool 固定构造为 (kernel_size, stride=1, padding=kernel_size/2)
//      （sppf_operator.cpp:156/160/164），而 `MaxPoolOperator::gpu_kernel_supported()`
//      仅在 (k=2, s=2, p=0) 时为真（pooling_operator.cpp:540-542）→ SPPF 的池化配置
//      **任何 kernel_size 都拿不到 GPU 核**；
//   ② 即便放宽 ①，`MaxPoolOperator::forward_device` 的 H/W 只能来自 CPU 输入或自身
//      `gpu_input_cache_`（pooling_operator.cpp:551-564），而 SPPF 传的是 from_gpu（无 CPU
//      镜像）→ 冷实例首次调用 H/W=0 → 2x2 池化核也失败（实测：冷实例 from_gpu 失败；
//      先用 from_cpu 预热一次后同一实例 from_gpu 成功 has_gpu=1）。
//   ③ 于是 SPPF::forward_device 永不可能成功 → `gpu_forward_valid_` 永不为真 →
//      `sync_cpu_backward_cache_from_gpu` 的 `if (cached_x0_.size() > 0) return true;`
//      早退闩锁（sppf_operator.cpp:423）在当前代码状态下**不可达**（生产链 dag_trainer
//      在 forward_device 失败后回退 CPU forward，会把 cached_x0_..x3_ 与叶子缓存一起重填）。
//   即：闩锁是同型隐患（latent），需先补齐 SPPF 的池化 GPU 段/C 的 H/W 供源，本文件的
//   两轮用例才能真正钉住它。详见本轮报告「阻塞」一节。
//
// 编译：cmake --build build --config Release --target test_gpu_sppf

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/operators/sppf_operator.h"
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

// 夹具配置：in=8, out=8, kernel_size=5（生产同型，SPPF 内 MaxPool 为 k=5/stride=1/pad=2），
// 输入 [1,8,8,8] → Same padding 下空间维度不变，cat 通道 32，cv2 in=32/out=8。
static constexpr size_t k_in_ch = 8;
static constexpr size_t k_out_ch = 8;
static constexpr size_t k_kernel = 5;
static constexpr size_t k_batch = 1;
static constexpr size_t k_h = 8;
static constexpr size_t k_w = 8;

// 两个后端各一套夹具（fixture 决定后端；ctx.initialize 已初始化时为 no-op）
class gpu_sppf_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

class gpu_sppf_dx12_fixture : public debug::test::test_fixture {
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

// 构造 SPPF（in=8, out=8, kernel_size=5）。
// 注意：DEBUG_EXPECT_* 断言宏只在 DEBUG_TEST_F 用例体内可用，故此处返回 bool。
static bool build_sppf(operators::SPPFOperator& op, std::mt19937& rng,
                       size_t kernel_size = k_kernel) {
    OperatorConfig cfg;
    cfg.type = "sppf";
    cfg.params["in_channels"]  = static_cast<int>(k_in_ch);
    cfg.params["out_channels"] = static_cast<int>(k_out_ch);
    cfg.params["kernel_size"]  = static_cast<int>(kernel_size);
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

// 两个 CPU Tensor 的逐元素比较（同尺寸才有效）；helper 内不用断言宏
struct tensor_diff {
    bool ok = false;        // 尺寸一致且非空（比较有效）
    float max_diff = 0.0f;  // max|a - b|
    float max_abs_a = 0.0f; // max|a|（防全零假绿）
    size_t n = 0;
};

static tensor_diff diff_tensors(const Tensor& a, const Tensor& b) {
    tensor_diff d;
    if (a.size() == 0 || a.size() != b.size()) return d;
    d.n = a.size();
    for (size_t i = 0; i < a.size(); ++i) {
        d.max_diff = std::max(d.max_diff, std::fabs(a.data()[i] - b.data()[i]));
        d.max_abs_a = std::max(d.max_abs_a, std::fabs(a.data()[i]));
    }
    d.ok = true;
    return d;
}

// 一行的 forward_device → sync → CPU backward 结果（两轮用例与 DX12 用例共用）
struct round_result {
    bool fwd_ok = false;
    bool fwd_has_gpu = false;
    bool sync_ok = false;
    bool bwd_ok = false;
    size_t bwd_n = 0;
    size_t bwd_ndim = 0;
    size_t bwd_ch = 0;
    size_t n_nonfinite = 0;
    float max_abs = 0.0f;
    tensor_diff vs_ref;         // 与同 seed CPU 参考组对拍
    std::string fwd_message;    // 前向失败时的原始消息（供报告取证）
    std::string sync_message;
    std::string bwd_message;
};

// 执行「一轮：GPU 前向 → sync → CPU backward」，返回值由用例体断言（helper 内不能用断言宏）
static round_result run_one_round(operators::SPPFOperator& op,
                                  const Tensor& in,
                                  const Tensor& grad,
                                  const Tensor& ref_bwd) {
    round_result r;
    auto fwd = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    r.fwd_ok = fwd.ok();
    if (!fwd.ok()) {
        r.fwd_message = fwd.message();
        return r;
    }
    r.fwd_has_gpu = fwd.value().has_gpu();

    r.sync_ok = op.sync_cpu_backward_cache_from_gpu();
    if (!r.sync_ok) {
        r.sync_message = "sync_cpu_backward_cache_from_gpu 返回 false";
        return r;
    }

    auto bwd = op.backward(grad);
    r.bwd_ok = bwd.ok();
    if (!bwd.ok()) {
        r.bwd_message = bwd.message();
        return r;
    }
    r.bwd_n = bwd.value().size();
    r.bwd_ndim = bwd.value().ndim();
    r.bwd_ch = (bwd.value().ndim() >= 2) ? bwd.value().shape()[1] : 0;
    for (size_t i = 0; i < bwd.value().size(); ++i) {
        const float v = bwd.value().data()[i];
        if (!std::isfinite(v)) ++r.n_nonfinite;
        r.max_abs = std::max(r.max_abs, std::fabs(v));
    }
    r.vs_ref = diff_tensors(bwd.value(), ref_bwd);
    return r;
}

// ── 用例 1：GL 后端 + from_cpu 输入 —— GPU 前向必须与 CPU forward 逐元素一致 ──
DEBUG_TEST_F(gpu_sppf_fixture, sppf_forward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // 后端身份断言：本夹具必须真的跑在 OpenGL 上（initialize 对已初始化上下文是 no-op）
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    operators::SPPFOperator op_c;
    operators::SPPFOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_sppf(op_c, r1));
    DEBUG_EXPECT_TRUE(build_sppf(op_g, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 3);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) {
        std::cout << "[SPPF CPU] forward 失败: " << cpu_r.message() << std::endl;
        return;
    }

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[SPPF forward GL/from_cpu] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);   // 长度断言：整体输出丢失必红（防真空绿）
    if (!d.ok) {
        std::cout << "[SPPF forward GL/from_cpu] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[SPPF forward GL/from_cpu] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << ")" << std::endl;
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

// ── 用例 2：两轮 forward_device → sync → CPU backward（钉「同型一次性闩锁」） ──
// 第 1 轮：GPU 前向成功 → sync 下载 x0..x3 并重建本层 + 叶子 CPU 反向缓存 → backward 成功。
// 第 2 轮：GPU 前向再次清空叶子 CPU 缓存（conv2d_operator.cpp:657-661 /
//         silu_operator.cpp:164-168），此时 sync 必须**真正重建**；
//         若 sync 用 cached_x0_ 非空做一次性闩锁，第 2 轮会读到空叶子缓存 → backward 失败。
DEBUG_TEST_F(gpu_sppf_fixture, sppf_two_rounds_sync_keeps_backward_valid) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // 后端身份断言（同上）
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 11);
    auto grad = make_input({k_batch, k_out_ch, k_h, k_w}, 13);   // 上游梯度（4D）

    // CPU 参考组（同 seed 77 ⇒ 权重逐位一致）：forward + backward 全程 CPU
    operators::SPPFOperator op_c;
    std::mt19937 rc(77);
    DEBUG_EXPECT_TRUE(build_sppf(op_c, rc));
    auto ref_fwd = op_c.forward(in);
    DEBUG_EXPECT_TRUE(ref_fwd.ok());
    if (!ref_fwd.ok()) return;
    auto ref_bwd = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(ref_bwd.ok());
    if (!ref_bwd.ok()) {
        std::cout << "[SPPF 两轮/参考] CPU backward 失败: " << ref_bwd.message() << std::endl;
        return;
    }

    operators::SPPFOperator op_g;
    std::mt19937 r(77);
    DEBUG_EXPECT_TRUE(build_sppf(op_g, r));
    op_g.set_compute_device(compute::compute_device::RHI);

    // 两轮（逐轮：前向 → sync → CPU backward），模拟连续两个 batch
    for (size_t round = 1; round <= 2; ++round) {
        auto rr = run_one_round(op_g, in, grad, ref_bwd.value());
        DEBUG_EXPECT_TRUE(rr.fwd_ok);
        if (!rr.fwd_ok) {
            std::cout << "[SPPF 两轮] 第" << round << "轮 GPU 前向失败: " << rr.fwd_message
                      << std::endl;
            return;
        }
        DEBUG_EXPECT_TRUE(rr.fwd_has_gpu);
        DEBUG_EXPECT_TRUE(rr.sync_ok);
        if (!rr.sync_ok) {
            std::cout << "[SPPF 两轮] 第" << round << "轮 " << rr.sync_message << std::endl;
            return;
        }
        DEBUG_EXPECT_TRUE(rr.bwd_ok);
        if (!rr.bwd_ok) {
            std::cout << "[SPPF 两轮] 第" << round << "轮 CPU backward 失败: "
                      << rr.bwd_message << std::endl;
            return;
        }
        DEBUG_EXPECT_EQ(rr.bwd_ndim, static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(rr.bwd_ch, k_in_ch);
        DEBUG_EXPECT_TRUE(rr.vs_ref.ok);
        if (!rr.vs_ref.ok) return;
        std::cout << "[SPPF 两轮] 第" << round << "轮 CPU backward 成功: grad_input n="
                  << rr.bwd_n << " max_abs=" << rr.max_abs << " 非有限元素=" << rr.n_nonfinite
                  << " 与 CPU 参考 max_diff=" << rr.vs_ref.max_diff << std::endl;
        DEBUG_EXPECT_EQ(rr.n_nonfinite, static_cast<size_t>(0));
        DEBUG_EXPECT_TRUE(rr.max_abs > 0.0f);                     // 防全零假绿（P4：改用布尔断言，禁用盲断言宏）
        DEBUG_EXPECT_TRUE(rr.vs_ref.max_diff < k_diff_threshold);  // 每轮都必须数值达标
    }
}

// ── 用例 3：DX12 后端同型两轮用例（无 DX12 设备时安全跳过；数值行照常打印） ──
DEBUG_TEST_F(gpu_sppf_dx12_fixture, sppf_dx12_two_rounds_sync_keeps_backward_valid) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[SPPF 两轮/DX12] [跳过] DX12 后端不可用（ctx.available="
                  << (ctx.available() ? 1 : 0) << "）" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 11);
    auto grad = make_input({k_batch, k_out_ch, k_h, k_w}, 13);

    operators::SPPFOperator op_c;
    std::mt19937 rc(77);
    DEBUG_EXPECT_TRUE(build_sppf(op_c, rc));
    auto ref_fwd = op_c.forward(in);
    DEBUG_EXPECT_TRUE(ref_fwd.ok());
    if (!ref_fwd.ok()) return;
    auto ref_bwd = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(ref_bwd.ok());
    if (!ref_bwd.ok()) return;

    operators::SPPFOperator op_g;
    std::mt19937 r(77);
    DEBUG_EXPECT_TRUE(build_sppf(op_g, r));
    op_g.set_compute_device(compute::compute_device::RHI);

    for (size_t round = 1; round <= 2; ++round) {
        auto rr = run_one_round(op_g, in, grad, ref_bwd.value());
        DEBUG_EXPECT_TRUE(rr.fwd_ok);
        if (!rr.fwd_ok) {
            std::cout << "[SPPF 两轮/DX12] 第" << round << "轮 GPU 前向失败: " << rr.fwd_message
                      << std::endl;
            return;
        }
        // 布尔签名（A5 补）：必须确认是**真 GPU 驻留前向**，而不是「帧内某个子算子静默降级」。
        // 与 GL 用例同型；本用例此前只断言 fwd_ok（若哪天 SPPF 长出 CPU 回退分支，fwd_ok 仍为真
        // ⇒ 该用例会变成「CPU 对 CPU」的真空绿）。
        DEBUG_EXPECT_TRUE(rr.fwd_has_gpu);
        if (!rr.fwd_has_gpu) return;
        DEBUG_EXPECT_TRUE(rr.sync_ok);
        if (!rr.sync_ok) {
            std::cout << "[SPPF 两轮/DX12] 第" << round << "轮 " << rr.sync_message << std::endl;
            return;
        }
        DEBUG_EXPECT_TRUE(rr.bwd_ok);
        if (!rr.bwd_ok) {
            std::cout << "[SPPF 两轮/DX12] 第" << round << "轮 CPU backward 失败: "
                      << rr.bwd_message << std::endl;
            return;
        }
        DEBUG_EXPECT_TRUE(rr.vs_ref.ok);
        if (!rr.vs_ref.ok) return;
        std::cout << "[SPPF 两轮/DX12] 第" << round << "轮 CPU backward 成功: grad_input n="
                  << rr.bwd_n << " max_abs=" << rr.max_abs
                  << " 与 CPU 参考 max_diff=" << rr.vs_ref.max_diff << std::endl;
        DEBUG_EXPECT_TRUE(rr.max_abs > 0.0f);
        DEBUG_EXPECT_TRUE(rr.vs_ref.max_diff < k_diff_threshold);
    }
}

// ── 用例 4：非 GPU 设备行为（设备=CPU / ctx 不可用） ──
// 注意：SPPF 与 C2f 不同 —— forward_device 在 !want_gpu 时**直接 failure(unavailable)**，
// 没有「回退 CPU forward」分支（sppf_operator.cpp:351-354），故此处断言失败而非 CPU 结果。
DEBUG_TEST_F(gpu_sppf_fixture, sppf_forward_non_gpu_behavior) {
    operators::SPPFOperator op_a;
    operators::SPPFOperator op_b;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_sppf(op_a, r1));
    DEBUG_EXPECT_TRUE(build_sppf(op_b, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 9);

    // ① CPU 路径行为不变：forward + backward 均成功（与设备标志无关）
    auto cpu_r = op_a.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) {
        std::cout << "[SPPF 非 GPU] CPU forward 失败: " << cpu_r.message() << std::endl;
        return;
    }
    auto cpu_b = op_a.backward(make_input(cpu_r.value().shape(), 13));
    DEBUG_EXPECT_TRUE(cpu_b.ok());

    // ② 设备=CPU：forward_device 显式失败（无 CPU 回退分支，行为与 C2f 不同）
    op_b.set_compute_device(compute::compute_device::CPU);
    auto res_cpu_dev = op_b.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    std::cout << "[SPPF 非 GPU/设备=CPU] forward_device ok=" << (res_cpu_dev.ok() ? 1 : 0)
              << " 消息=" << (res_cpu_dev.ok() ? std::string("(无)") : res_cpu_dev.message())
              << std::endl;
    DEBUG_EXPECT_FALSE(res_cpu_dev.ok());
    DEBUG_EXPECT_TRUE(res_cpu_dev.error() == mylib::error_code::unavailable);

    // ③ ctx 不可用（关闭上下文后设备=RHI）：同样显式失败（不得误用 GPU/误报成功）
    auto& ctx = compute::compute_context::instance();
    ctx.shutdown();
    DEBUG_EXPECT_FALSE(ctx.available());
    op_b.set_compute_device(compute::compute_device::RHI);
    auto res_no_ctx = op_b.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    std::cout << "[SPPF 非 GPU/ctx 不可用] ctx.available=" << (ctx.available() ? 1 : 0)
              << " forward_device ok=" << (res_no_ctx.ok() ? 1 : 0) << " 消息="
              << (res_no_ctx.ok() ? std::string("(无)") : res_no_ctx.message()) << std::endl;
    DEBUG_EXPECT_FALSE(res_no_ctx.ok());
    DEBUG_EXPECT_TRUE(res_no_ctx.error() == mylib::error_code::unavailable);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}