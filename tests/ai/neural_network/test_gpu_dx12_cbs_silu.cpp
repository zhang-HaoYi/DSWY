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

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}