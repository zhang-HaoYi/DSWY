// test_gpu_dx12_cbs_silu.cpp - SiLU 与 CBS 跨后端（OpenGL / DX12）GPU/CPU 数值对拍
//
// 目的：
// - 验证 CBS（ConvBnSiLU 融合算子推理态，k_conv_bn_silu_forward_glsl/_hlsl，16x16 本地组 +
//   4 SSBO + push_constant 索引跳跃 9/10/11）与 SiLU（前向/反向）在 DX12 后端（native HLSL，
//   dx12 派发链路：反射 → 根签名 → WARP/物理GPU dispatch → 读回）能否正确运行，数值与
//   CPU 参考一致。
// - 经算子 forward_device / run_gpu_backward 驱动（生产路径），后端按 compute_context.backend()
//   自动选择 GLSL(OpenGL) / HLSL(DX12)。同时跑 OpenGL 确认既有 GL 路径不被影响。
//
// 编译：cmake --build build --target test_gpu_dx12_cbs_silu

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/conv_bn_silu_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <iostream>
#include <string>
#include <random>
#include <cmath>
#include <cstring>
#include <cstdlib>

using namespace AI::neural_network;
using compute::compute_context;

namespace {

constexpr float k_threshold = 2e-3f;

// 生成随机输入张量
Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i)
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;   // [-1,1]
    return t;
}

// 从 GPU 结果读回 host 并返回
bool readback_gpu(compute_context& ctx, const gpu::ComputeOutput& out,
                  std::vector<float>& host) {
    auto gt = out.gpu.share_buffer();
    if (!ctx.download_from_gpu(gt)) return false;
    host = gt.host_data();
    return true;
}

float max_abs_diff(const std::vector<float>& a, const Tensor& ref) {
    float m = 0.0f;
    size_t n = a.size() < ref.size() ? a.size() : ref.size();
    for (size_t i = 0; i < n; ++i) m = std::max(m, std::fabs(a[i] - ref.data()[i]));
    return m;
}

// 构造小型 conv2d→bn→silu 融合算子配置（out=8）
OperatorConfig make_conv_cfg() {
    OperatorConfig cfg;
    cfg.type = "conv2d";
    cfg.params["in_channels"] = 3;
    cfg.params["out_channels"] = 8;
    cfg.params["kernel_size"] = 3;
    cfg.params["stride"] = 1;
    cfg.params["padding"] = 1;
    return cfg;
}

} // namespace

class gpu_dx12_cbs_silu_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { ensure_built_in_registered(); }
    void tear_down() override {}
};

DEBUG_TEST_F(gpu_dx12_cbs_silu_fixture, silu_and_cbs_cross_backend) {
    const rhi::backend_type backends[] = { rhi::backend_type::opengl, rhi::backend_type::directx12 };
    const char* backend_name[] = { "OpenGL", "DX12" };

    for (int bi = 0; bi < 2; ++bi) {
        auto& ctx = compute::compute_context::instance();
        const bool inited = ctx.initialize(backends[bi]);
        std::cout << "\n===== 后端: " << backend_name[bi]
                  << (inited ? " (已初始化)" : " (初始化失败)") << " =====" << std::endl;
        if (!inited || !ctx.available()) {
            std::cout << "[跳过] " << backend_name[bi] << " GPU 上下文不可用: "
                      << ctx.last_error() << std::endl;
            ctx.shutdown();
            continue;
        }

        // ── 1) SiLU 前向 ──
        {
            auto in = make_input({2, 3, 32, 32}, 7);
            operators::SiluOperator op;
            auto cpu_ref = op.forward(in);                     // CPU 参考（填充缓存）
            DEBUG_EXPECT_TRUE(cpu_ref.ok());

            op.set_compute_device(compute::compute_device::RHI);
            gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
            auto res = op.forward_device(ci);
            if (!res.ok() || !res.value().has_gpu()) {
                std::cout << "[SiLU 前向] 运行失败: " << res.message() << std::endl;
                DEBUG_EXPECT_TRUE(false);
            } else {
                std::vector<float> out;
                DEBUG_EXPECT_TRUE(readback_gpu(ctx, res.value(), out));
                float md = max_abs_diff(out, cpu_ref.value());
                std::cout << "[SiLU 前向] max_diff=" << md << std::endl;
                DEBUG_EXPECT_TRUE(md < k_threshold);
            }
        }

        // ── 2) SiLU 反向 ──
        {
            auto in = make_input({3, 8, 16, 16}, 11);
            Tensor grad(make_input({3, 8, 16, 16}, 12));
            operators::SiluOperator op_c, op_g;
            DEBUG_EXPECT_TRUE(op_c.forward(in).ok());
            DEBUG_EXPECT_TRUE(op_g.forward(in).ok());
            auto ref = op_c.backward(grad);                     // CPU 参考
            DEBUG_EXPECT_TRUE(ref.ok());

            op_g.set_compute_device(compute::compute_device::RHI);
            auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
            DEBUG_EXPECT_TRUE(gop != nullptr);
            auto got = gop->run_gpu_backward(grad);
            if (!got.ok()) {
                std::cout << "[SiLU 反向] 运行失败: " << got.message() << std::endl;
                DEBUG_EXPECT_TRUE(false);
            } else {
                float md = 0.0f;
                size_t n = got.value().size() < ref.value().size() ? got.value().size() : ref.value().size();
                for (size_t i = 0; i < n; ++i)
                    md = std::max(md, std::fabs(got.value().data()[i] - ref.value().data()[i]));
                std::cout << "[SiLU 反向] max_diff=" << md << std::endl;
                DEBUG_EXPECT_TRUE(md < k_threshold);
            }
        }

        // ── 3) CBS 推理态前向 ──
        {
            auto base = registry::OperatorRegistry::create("conv_bn_silu");
            DEBUG_EXPECT_TRUE(base.ok());
            auto* fused = dynamic_cast<operators::ConvBnSiLUOperator*>(base.value().get());
            DEBUG_EXPECT_TRUE(fused != nullptr);
            if (!fused) continue;
            DEBUG_EXPECT_TRUE(fused->setup(make_conv_cfg()).ok());

            std::mt19937 rng(12345);
            DEBUG_EXPECT_TRUE(fused->init_params(rng).ok());
            fused->set_training(false);                          // 推理态：融合单 pass

            // 设非默认 running 统计（OC=8），验证融合路径真实读取 running/eps
            std::mt19937 rrng(7);
            core::aligned_vector<float> mean(8), var(8);
            for (int c = 0; c < 8; ++c) { mean[c] = (float)(rrng() % 1000) / 1000.0f - 0.5f; var[c] = 0.5f + (float)(rrng() % 1000) / 1000.0f; }
            auto* bn = dynamic_cast<operators::BatchNormOperator*>(fused->sub_operators()[1].get());
            DEBUG_EXPECT_TRUE(bn != nullptr);
            if (!bn) continue;
            DEBUG_EXPECT_TRUE(bn->set_running(mean, var).ok());

            auto in = make_input({1, 3, 16, 16}, 21);
            auto cpu_ref = fused->forward(in);                   // CPU 参考（fuse_forward）
            DEBUG_EXPECT_TRUE(cpu_ref.ok());
            if (!cpu_ref.ok()) continue;

            fused->set_compute_device(compute::compute_device::RHI);
            gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);
            auto res = fused->forward_device(ci);
            if (!res.ok() || !res.value().has_gpu()) {
                std::cout << "[CBS 前向] 运行失败: " << res.message() << std::endl;
                DEBUG_EXPECT_TRUE(false);
            } else {
                std::vector<float> out;
                DEBUG_EXPECT_TRUE(readback_gpu(ctx, res.value(), out));
                float md = max_abs_diff(out, cpu_ref.value());
                std::cout << "[CBS 前向] max_diff=" << md << std::endl;
                DEBUG_EXPECT_TRUE(md < k_threshold);
            }
        }

        ctx.shutdown();
    }
}

// ── T6：CBS 折权缓存复用对拍 ──
// 目的：证明「第二次 forward 命中缓存」且缓存复用不改变数值——
//   ① 同参数连续两次 forward：GPU 输出 memcmp==0，且 hits=1 / misses=1；
//   ② MYLIB_CBS_FOLD_CACHE=0 关闭缓存重折：结果仍与缓存命中逐位一致；
//   ③ 改 BN running 统计 ⇒ 版本键变 ⇒ 重折（miss+1）且输出随之变化（不误用旧缓存）。
namespace {

void set_fold_cache_env(const char* v) {
#ifdef _WIN32
    _putenv_s("MYLIB_CBS_FOLD_CACHE", v);
#else
    if (v[0] == '\0') unsetenv("MYLIB_CBS_FOLD_CACHE");
    else setenv("MYLIB_CBS_FOLD_CACHE", v, 1);
#endif
}

} // namespace

DEBUG_TEST_F(gpu_dx12_cbs_silu_fixture, cbs_fold_cache_reuse) {
    auto& ctx = compute::compute_context::instance();
    bool inited = ctx.initialize(rhi::backend_type::directx12);
    if (!inited || !ctx.available()) {
        ctx.shutdown();
        inited = ctx.initialize(rhi::backend_type::opengl);
    }
    if (!inited || !ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用（DX12/OpenGL 均失败）: " << ctx.last_error()
                  << std::endl;
        ctx.shutdown();
        return;
    }
    std::cout << "\n===== 折权缓存复用（后端: "
              << (ctx.backend() == rhi::backend_type::directx12 ? "DX12" : "OpenGL")
              << "） =====" << std::endl;
    set_fold_cache_env("");   // 缺省启用

    auto base = registry::OperatorRegistry::create("conv_bn_silu");
    DEBUG_EXPECT_TRUE(base.ok());
    auto* fused = dynamic_cast<operators::ConvBnSiLUOperator*>(base.value().get());
    DEBUG_EXPECT_TRUE(fused != nullptr);
    if (!fused) { ctx.shutdown(); return; }
    DEBUG_EXPECT_TRUE(fused->setup(make_conv_cfg()).ok());
    std::mt19937 rng(2024);
    DEBUG_EXPECT_TRUE(fused->init_params(rng).ok());
    fused->set_training(false);   // 推理态：CBS 单 pass + 折权缓存

    auto* bn = dynamic_cast<operators::BatchNormOperator*>(fused->sub_operators()[1].get());
    DEBUG_EXPECT_TRUE(bn != nullptr);
    if (!bn) { ctx.shutdown(); return; }
    std::mt19937 rrng(31);
    core::aligned_vector<float> mean(8), var(8);
    for (int c = 0; c < 8; ++c) {
        mean[c] = static_cast<float>(rrng() % 1000) / 1000.0f - 0.5f;
        var[c] = 0.5f + static_cast<float>(rrng() % 1000) / 1000.0f;
    }
    DEBUG_EXPECT_TRUE(bn->set_running(mean, var).ok());

    fused->set_compute_device(compute::compute_device::RHI);
    auto in = make_input({1, 3, 16, 16}, 77);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);

    std::vector<float> out1, out2, out3;
    bool ok = true;
    auto run = [&](std::vector<float>& dst) {
        auto res = fused->forward_device(ci);
        if (!res.ok() || !res.value().has_gpu()) {
            std::cout << "[折权缓存] 运行失败: " << res.message() << std::endl;
            ok = false;
            return;
        }
        ok = ok && readback_gpu(ctx, res.value(), dst);
    };

    run(out1);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(fused->fold_cache_misses() == 1);
    DEBUG_EXPECT_TRUE(fused->fold_cache_hits() == 0);

    run(out2);
    DEBUG_EXPECT_TRUE(fused->fold_cache_hits() == 1);
    DEBUG_EXPECT_TRUE(out1.size() == out2.size() &&
                      std::memcmp(out1.data(), out2.data(), out1.size() * sizeof(float)) == 0);
    std::cout << "[折权缓存] 复用对拍 memcmp=0 size=" << out1.size()
              << " hits=" << fused->fold_cache_hits()
              << " misses=" << fused->fold_cache_misses() << std::endl;

    // 关缓存重折：同一折法/同一上传路径 ⇒ 应逐位一致
    set_fold_cache_env("0");
    run(out3);
    DEBUG_EXPECT_TRUE(out2.size() == out3.size() &&
                      std::memcmp(out2.data(), out3.data(), out2.size() * sizeof(float)) == 0);
    std::cout << "[折权缓存] 关闭缓存重折对拍 memcmp=0" << std::endl;
    set_fold_cache_env("");

    // 改 running 统计 ⇒ 键变 ⇒ 重折且不误用旧缓存
    core::aligned_vector<float> mean2 = mean, var2 = var;
    for (int c = 0; c < 8; ++c) { mean2[c] += 0.25f; var2[c] *= 2.0f; }
    DEBUG_EXPECT_TRUE(bn->set_running(mean2, var2).ok());
    std::vector<float> out4;
    run(out4);
    DEBUG_EXPECT_TRUE(fused->fold_cache_misses() == 2);
    DEBUG_EXPECT_TRUE(out4.size() == out3.size() &&
                      std::memcmp(out3.data(), out4.data(), out3.size() * sizeof(float)) != 0);
    std::cout << "[折权缓存] 统计变更后重折 misses=" << fused->fold_cache_misses()
              << "（输出已变）" << std::endl;

    ctx.shutdown();
}

// ── T7-fusion-evidence：折权缓存世代失效（阻塞2 补证据，用例 (d)）──
// 缺口（第 4 棒质量轮）：(c) 只断言「输出已变」，缺「shutdown→initialize 后缓存必
// 失效，且失效后输出 == 关缓存重新 fold 的值」这条硬断言。
// 机制：compute_context::generation() 在 shutdown() 与成功 initialize() 各 +1；
// fold_cache_ 键以世代最先混入 ⇒ 世代变更 ⇒ 键必变 ⇒ 必 miss ⇒ 重折 + 新设备上传。
// 判据：
//   ① 同世代第二次 forward 命中且 memcmp==0（命中语义不回归）；
//   ② 真实 shutdown→initialize 后 generation == 前 +2（世代递增点自证，与
//      「手动推进等价构造」相比这里用真实生命周期边界，无需等效性论证）；
//   ③ 重建后第一次 forward 必 miss（重折发生，不命中上一世代驻留 buffer）；
//   ④ 重折输出与「关缓存（MYLIB_CBS_FOLD_CACHE=0）逐帧重折」的输出 memcmp==0
//      ——失效的正确性断言（质量轮明确指出的缺失断言）。
DEBUG_TEST_F(gpu_dx12_cbs_silu_fixture, cbs_fold_cache_generation_invalidate) {
    auto& ctx = compute::compute_context::instance();
    const rhi::backend_type preferred = rhi::backend_type::directx12;
    bool inited = ctx.initialize(preferred);
    if (!inited || !ctx.available()) {
        ctx.shutdown();
        inited = ctx.initialize(rhi::backend_type::opengl);
    }
    if (!inited || !ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用（DX12/OpenGL 均失败）: " << ctx.last_error()
                  << std::endl;
        ctx.shutdown();
        return;
    }
    std::cout << "\n===== 折权缓存世代失效（后端: "
              << (ctx.backend() == rhi::backend_type::directx12 ? "DX12" : "OpenGL")
              << "） =====" << std::endl;
    set_fold_cache_env("");   // 缺省启用

    auto base = registry::OperatorRegistry::create("conv_bn_silu");
    DEBUG_EXPECT_TRUE(base.ok());
    auto* fused = dynamic_cast<operators::ConvBnSiLUOperator*>(base.value().get());
    DEBUG_EXPECT_TRUE(fused != nullptr);
    if (!fused) { ctx.shutdown(); return; }
    DEBUG_EXPECT_TRUE(fused->setup(make_conv_cfg()).ok());
    std::mt19937 rng(2024);
    DEBUG_EXPECT_TRUE(fused->init_params(rng).ok());
    fused->set_training(false);

    auto* bn = dynamic_cast<operators::BatchNormOperator*>(fused->sub_operators()[1].get());
    DEBUG_EXPECT_TRUE(bn != nullptr);
    if (!bn) { ctx.shutdown(); return; }
    std::mt19937 rrng(31);
    core::aligned_vector<float> mean(8), var(8);
    for (int c = 0; c < 8; ++c) {
        mean[c] = static_cast<float>(rrng() % 1000) / 1000.0f - 0.5f;
        var[c] = 0.5f + static_cast<float>(rrng() % 1000) / 1000.0f;
    }
    DEBUG_EXPECT_TRUE(bn->set_running(mean, var).ok());

    fused->set_compute_device(compute::compute_device::RHI);
    auto in = make_input({1, 3, 16, 16}, 88);
    gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(in, LayoutKind::image);

    std::vector<float> out_a, out_b, out_c, out_ref;
    bool ok = true;
    auto run = [&](std::vector<float>& dst) {
        auto res = fused->forward_device(ci);
        if (!res.ok() || !res.value().has_gpu()) {
            std::cout << "[世代失效] 运行失败: " << res.message() << std::endl;
            ok = false;
            return;
        }
        ok = ok && readback_gpu(ctx, res.value(), dst);
    };
    auto memcmp_eq = [](const std::vector<float>& a, const std::vector<float>& b) {
        return a.size() == b.size() && a.size() > 0 &&
               std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
    };

    // ① 同世代：首次 miss、第二次 hit 且逐位一致（命中语义不回归）
    const std::uint64_t gen0 = ctx.generation();
    const std::uint64_t misses0 = fused->fold_cache_misses();
    run(out_a);
    DEBUG_EXPECT_TRUE(ok);
    run(out_b);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(fused->fold_cache_hits() >= 1);
    DEBUG_EXPECT_TRUE(memcmp_eq(out_a, out_b));
    std::cout << "[世代失效] ① 同世代命中: hits=" << fused->fold_cache_hits()
              << " misses=" << fused->fold_cache_misses()
              << " memcmp=0 gen=" << gen0 << std::endl;

    // ②③ 真实 shutdown→initialize：世代 +2；重建后首帧必 miss（重折）
    ctx.shutdown();
    inited = ctx.initialize(preferred);
    if (!inited || !ctx.available()) {
        // 重建失败（罕见）：回退 GL 再试一次，仍失败则如实跳过（不冒充证据）
        ctx.shutdown();
        inited = ctx.initialize(rhi::backend_type::opengl);
    }
    if (!inited || !ctx.available()) {
        std::cout << "[世代失效] 重建失败，跳过余下断言: " << ctx.last_error() << std::endl;
        DEBUG_EXPECT_TRUE(false);
        ctx.shutdown();
        return;
    }
    const std::uint64_t gen2 = ctx.generation();
    std::cout << "[世代失效] ② generation: " << gen0 << " -> " << gen2
              << "（shutdown +1、重建 +1，增量=" << (gen2 - gen0) << "）" << std::endl;
    DEBUG_EXPECT_TRUE(gen2 == gen0 + 2);

    // ③④ 重建后：缓存开 → 必 miss 重折；缓存关 → 逐帧重折；两者必须逐位一致
    fused->set_compute_device(compute::compute_device::RHI);
    const std::uint64_t hits_before = fused->fold_cache_hits();
    run(out_c);
    DEBUG_EXPECT_TRUE(ok);
    // misses0（世代①前）→ run(out_a) miss +1 → 世代② run(out_c) miss +1 ⇒ misses0+2
    DEBUG_EXPECT_TRUE(fused->fold_cache_misses() == misses0 + 2);   // 两次重折
    DEBUG_EXPECT_TRUE(fused->fold_cache_hits() == hits_before);     // 重建后零命中
    set_fold_cache_env("0");
    run(out_ref);
    DEBUG_EXPECT_TRUE(ok);
    set_fold_cache_env("");
    const bool gen_invalidate_ok = memcmp_eq(out_c, out_ref);
    std::cout << "[世代失效] ④ 失效后重折 vs 关缓存重折: memcmp="
              << (gen_invalidate_ok ? "0" : "NONZERO")
              << " hits=" << fused->fold_cache_hits()
              << " misses=" << fused->fold_cache_misses() << std::endl;
    DEBUG_EXPECT_TRUE(gen_invalidate_ok);
    std::cout << "[世代失效] 结论: PASS（shutdown→initialize 后上一世代驻留缓存必失效，"
                 "重折输出与关缓存逐位一致）" << std::endl;

    ctx.shutdown();
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}