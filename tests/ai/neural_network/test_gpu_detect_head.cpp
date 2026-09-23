// test_gpu_detect_head.cpp - Detect 头 GPU 半头路径（N2 阶段 1）数值对拍测试
//
// 验证：
// - supports_gpu() == true 且可 dynamic_cast 到 GpuOperator
// - 全 GPU 三输入 forward_multi_device：输出驻留 GPU，与 CPU forward_multi 对拍
// - 非全 GPU 输入：纯 CPU 回退（C1），结果与 CPU 一致
// - device=CPU：不走 GPU 组装，纯 CPU 回退
// - sync 后 CPU backward_multi 可用（阶段 1：反向关批 CPU）
// - 反例语义：GPU 路径失败时 note_gpu_fallback 记账（可观测）
//
// 编译：cmake --build build --config Release --target test_gpu_detect_head

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"

#include <iostream>
#include <vector>
#include <random>
#include <cmath>
#include <memory>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-4f;

// 随机填充
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = static_cast<float>(rng() % 2000) / 1000.0f - 1.0f;
    }
    return t;
}

static void compare_tensors(const Tensor& a, const Tensor& b,
                            float& max_diff, int& nonfinite) {
    max_diff = 0.0f;
    nonfinite = 0;
    const size_t n = std::min(a.size(), b.size());
    if (a.size() != b.size()) max_diff = 1e30f;
    for (size_t i = 0; i < n; ++i) {
        const float va = a.data()[i];
        const float vb = b.data()[i];
        if (!std::isfinite(va) || !std::isfinite(vb)) { ++nonfinite; continue; }
        max_diff = std::max(max_diff, std::fabs(va - vb));
    }
}

// 构建已 init 的 Detect 头
static std::unique_ptr<operators::DetectHeadOperator> make_head(
    const std::vector<int>& channels, int nc, int reg_max, unsigned seed = 42) {
    auto head = std::make_unique<operators::DetectHeadOperator>();
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = channels;
    cfg.params["num_classes"] = nc;
    cfg.params["reg_max"] = reg_max;
    auto r = head->setup(cfg);
    if (!r.ok()) return nullptr;
    std::mt19937 rng(seed);
    auto ir = head->init_params(rng);
    if (!ir.ok()) return nullptr;
    return head;
}

// 三尺度输入（默认 YOLO 风格 8/4/2）
static std::vector<Tensor> make_scales(const std::vector<int>& channels, unsigned seed = 42) {
    std::vector<Tensor> inputs;
    const int spatial[3] = {8, 4, 2};
    for (size_t i = 0; i < channels.size(); ++i) {
        const size_t hw = spatial[i < 3 ? i : 2];
        inputs.push_back(make_input({1, static_cast<size_t>(channels[i]), hw, hw},
                                    seed + static_cast<unsigned>(i)));
    }
    return inputs;
}

static bool upload_gpus(const std::vector<Tensor>& cpu_in,
                        std::vector<gpu::GpuTensor>& gpus) {
    auto& ctx = compute::compute_context::instance();
    gpus.clear();
    for (auto& t : cpu_in) {
        gpu::GpuTensor g;
        if (!ctx.allocate_gpu_tensor(g, t.size(), LayoutKind::image)) return false;
        g.set_host(t.values(), LayoutKind::image);
        g.set_shape({t.dim(0), t.dim(1), t.dim(2), t.dim(3)});
        if (!ctx.upload_to_gpu(g)) return false;
        gpus.push_back(std::move(g));
    }
    return true;
}

// ==============================================================================
// 测试夹具
// ==============================================================================
class gpu_detect_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

class gpu_detect_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// 全 GPU 前向对拍
// ==============================================================================
static void run_full_gpu_forward(const char* tag,
                                 const std::vector<int>& channels,
                                 int nc = 4, int reg_max = 8) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[" << tag << "] [跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto cpu_in = make_scales(channels);
    auto head_cpu = make_head(channels, nc, reg_max);
    DEBUG_EXPECT_TRUE(head_cpu != nullptr);
    if (!head_cpu) return;
    auto cpu_r = head_cpu->forward_multi(cpu_in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    std::vector<gpu::GpuTensor> gpus;
    DEBUG_EXPECT_TRUE(upload_gpus(cpu_in, gpus));
    if (gpus.size() != cpu_in.size()) return;

    auto head_gpu = make_head(channels, nc, reg_max);
    DEBUG_EXPECT_TRUE(head_gpu != nullptr);
    if (!head_gpu) return;
    // 同 seed ⇒ 权重与 CPU 一致
    head_gpu->set_compute_device(compute::compute_device::RHI);

    std::vector<gpu::ComputeInput> cis;
    for (auto& g : gpus) {
        cis.push_back(gpu::ComputeInput::from_gpu(g, LayoutKind::image));
    }

    diagnostics::reset_gpu_telemetry();
    auto gpu_r = head_gpu->forward_multi_device(cis);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) {
        std::cout << "[" << tag << "] forward_multi_device 失败: "
                  << gpu_r.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    DEBUG_EXPECT_FALSE(gpu_r.value().has_cpu());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    Tensor gpu_t(cpu_r.value().shape(),
                 std::vector<float>(gt.host_data().begin(), gt.host_data().end()));

    float max_diff = 0.0f;
    int nonfinite = 0;
    compare_tensors(cpu_r.value(), gpu_t, max_diff, nonfinite);
    std::cout << "[" << tag << "] max_diff=" << max_diff
              << " nonfinite=" << nonfinite
              << " out_size=" << cpu_r.value().size() << std::endl;
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);

    // multi_dl 不应在全 GPU 成功路径增加（批外终端读另计）
    //（前向本函数无 get_as_cpu_multi；此处仅断言未误走合并读回）
    const auto snap = diagnostics::gpu_observation_snapshot();
    std::cout << "[" << tag << "] multi_dl=" << snap.multi_download_count
              << " fallback_detect="
              << diagnostics::gpu_fallback_count_for_op("detect_head")
              << std::endl;
    DEBUG_EXPECT_EQ(snap.multi_download_count, 0ull);
}

// ==============================================================================
// 非全 GPU / CPU 设备回退
// ==============================================================================
static void run_mixed_fallback(const char* tag) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[" << tag << "] [跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    const std::vector<int> channels{32, 64, 128};
    auto cpu_in = make_scales(channels);
    auto head = make_head(channels, 3, 4);
    DEBUG_EXPECT_TRUE(head != nullptr);
    if (!head) return;
    head->set_compute_device(compute::compute_device::RHI);

    auto cpu_r = head->forward_multi(cpu_in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    // 只有 scale0 在 GPU，其余 CPU ⇒ 非全 GPU ⇒ 纯 CPU 回退
    std::vector<gpu::GpuTensor> gpus;
    DEBUG_EXPECT_TRUE(upload_gpus(cpu_in, gpus));

    diagnostics::reset_gpu_telemetry();
    std::vector<gpu::ComputeInput> cis;
    cis.push_back(gpu::ComputeInput::from_gpu(gpus[0], LayoutKind::image));
    cis.push_back(gpu::ComputeInput::from_cpu(cpu_in[1], LayoutKind::image));
    cis.push_back(gpu::ComputeInput::from_cpu(cpu_in[2], LayoutKind::image));

    auto r = head->forward_multi_device(cis);
    DEBUG_EXPECT_TRUE(r.ok());
    if (!r.ok()) return;
    DEBUG_EXPECT_TRUE(r.value().has_cpu());
    DEBUG_EXPECT_FALSE(r.value().has_gpu());

    float max_diff = 0.0f;
    int nonfinite = 0;
    compare_tensors(cpu_r.value(), r.value().cpu, max_diff, nonfinite);
    std::cout << "[" << tag << "] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    DEBUG_EXPECT_TRUE(diagnostics::gpu_fallback_count_for_op("detect_head") > 0);
}

// ==============================================================================
// sync + CPU backward（阶段 1 反向链）
// ==============================================================================
static void run_sync_then_backward(const char* tag) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[" << tag << "] [跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    const std::vector<int> channels{16, 32, 64};
    auto cpu_in = make_scales(channels, 7);

    // CPU 参考：前向 + 任意梯度反向
    auto head_cpu = make_head(channels, 2, 4, 7);
    DEBUG_EXPECT_TRUE(head_cpu != nullptr);
    if (!head_cpu) return;
    auto fwd_cpu = head_cpu->forward_multi(cpu_in);
    DEBUG_EXPECT_TRUE(fwd_cpu.ok());
    if (!fwd_cpu.ok()) return;
    Tensor grad = make_input({fwd_cpu.value().size()}, 99);
    auto bwd_cpu = head_cpu->backward_multi(grad);
    DEBUG_EXPECT_TRUE(bwd_cpu.ok());
    if (!bwd_cpu.ok()) return;

    // GPU 前向 → sync → CPU 反向
    std::vector<gpu::GpuTensor> gpus;
    DEBUG_EXPECT_TRUE(upload_gpus(cpu_in, gpus));
    auto head_gpu = make_head(channels, 2, 4, 7);
    DEBUG_EXPECT_TRUE(head_gpu != nullptr);
    if (!head_gpu) return;
    head_gpu->set_compute_device(compute::compute_device::RHI);
    std::vector<gpu::ComputeInput> cis;
    for (auto& g : gpus) cis.push_back(gpu::ComputeInput::from_gpu(g, LayoutKind::image));
    auto fwd_gpu = head_gpu->forward_multi_device(cis);
    DEBUG_EXPECT_TRUE(fwd_gpu.ok());
    if (!fwd_gpu.ok()) return;

    auto* gop = dynamic_cast<gpu::GpuOperator*>(head_gpu.get());
    DEBUG_EXPECT_TRUE(gop != nullptr);
    if (!gop) return;
    DEBUG_EXPECT_TRUE(gop->sync_cpu_backward_cache_from_gpu());

    auto bwd_gpu = head_gpu->backward_multi(grad);
    DEBUG_EXPECT_TRUE(bwd_gpu.ok());
    if (!bwd_gpu.ok()) return;
    DEBUG_EXPECT_EQ(bwd_gpu.value().size(), bwd_cpu.value().size());

    float max_diff = 0.0f;
    int nonfinite = 0;
    // 逐尺度对比上游梯度
    for (size_t s = 0; s < bwd_cpu.value().size(); ++s) {
        compare_tensors(bwd_cpu.value()[s], bwd_gpu.value()[s], max_diff, nonfinite);
        if (nonfinite != 0 || max_diff >= k_diff_threshold) {
            std::cout << "[" << tag << "] scale=" << s
                      << " max_diff=" << max_diff
                      << " nonfinite=" << nonfinite << std::endl;
        }
        DEBUG_EXPECT_TRUE(nonfinite == 0);
        DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    }
    std::cout << "[" << tag << "] backward_multi OK scales="
              << bwd_cpu.value().size() << std::endl;
}

// ==============================================================================
// 用例（GL）
// ==============================================================================
DEBUG_TEST_F(gpu_detect_fixture, supports_gpu_true) {
    auto head = make_head({32, 64, 128}, 4, 8);
    DEBUG_EXPECT_TRUE(head != nullptr);
    if (!head) return;
    DEBUG_EXPECT_TRUE(head->supports_gpu());
    auto* gop = dynamic_cast<gpu::GpuOperator*>(head.get());
    DEBUG_EXPECT_TRUE(gop != nullptr);
}

DEBUG_TEST_F(gpu_detect_fixture, full_gpu_forward_matches_cpu) {
    run_full_gpu_forward("GL full_gpu", {32, 64, 128}, 4, 8);
}

DEBUG_TEST_F(gpu_detect_fixture, full_gpu_forward_batch1_yolo_like) {
    // 更接近生产：nc=1, reg_max=16, 三尺度
    run_full_gpu_forward("GL yolo-like", {64, 128, 256}, 1, 16);
}

DEBUG_TEST_F(gpu_detect_fixture, mixed_inputs_cpu_fallback) {
    run_mixed_fallback("GL mixed");
}

DEBUG_TEST_F(gpu_detect_fixture, cpu_device_no_gpu_result) {
    const std::vector<int> channels{32, 64};
    auto cpu_in = make_scales(channels);
    auto head = make_head(channels, 3, 4);
    DEBUG_EXPECT_TRUE(head != nullptr);
    if (!head) return;
    head->set_compute_device(compute::compute_device::CPU);

    std::vector<gpu::GpuTensor> gpus;
    if (compute::compute_context::instance().available()) {
        DEBUG_EXPECT_TRUE(upload_gpus(cpu_in, gpus));
        std::vector<gpu::ComputeInput> cis;
        for (auto& g : gpus) cis.push_back(gpu::ComputeInput::from_gpu(g, LayoutKind::image));
        auto r = head->forward_multi_device(cis);
        DEBUG_EXPECT_TRUE(r.ok());
        if (r.ok()) {
            // device=CPU：want_gpu=false ⇒ 纯 CPU 回退（可能先下载）
            DEBUG_EXPECT_TRUE(r.value().has_cpu());
            DEBUG_EXPECT_FALSE(r.value().has_gpu());
        }
    } else {
        DEBUG_EXPECT_TRUE(true);
    }
}

DEBUG_TEST_F(gpu_detect_fixture, sync_then_cpu_backward) {
    run_sync_then_backward("GL sync+bwd");
}

// reg_first 块序对拍（组装 shader 必须跟 CPU 拼序一致）
DEBUG_TEST_F(gpu_detect_fixture, full_gpu_reg_first_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) { DEBUG_EXPECT_TRUE(true); return; }

    const std::vector<int> channels{32, 64, 128};
    auto cpu_in = make_scales(channels);

    auto head_cpu = make_head(channels, 4, 8);
    DEBUG_EXPECT_TRUE(head_cpu != nullptr);
    if (!head_cpu) return;
    OperatorConfig cfg;
    cfg.type = "detect_head";
    cfg.params["in_channels_list"] = channels;
    cfg.params["num_classes"] = 4;
    cfg.params["reg_max"] = 8;
    cfg.params["block_order"] = std::string("reg_first");
    DEBUG_EXPECT_TRUE(head_cpu->setup(cfg).ok());
    std::mt19937 rng(42);
    DEBUG_EXPECT_TRUE(head_cpu->init_params(rng).ok());
    auto cpu_r = head_cpu->forward_multi(cpu_in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    std::vector<gpu::GpuTensor> gpus;
    DEBUG_EXPECT_TRUE(upload_gpus(cpu_in, gpus));
    auto head_gpu = make_head(channels, 4, 8);
    DEBUG_EXPECT_TRUE(head_gpu != nullptr);
    if (!head_gpu) return;
    // 重配 block_order=reg_first（setup 覆盖）
    DEBUG_EXPECT_TRUE(head_gpu->setup(cfg).ok());
    std::mt19937 rng2(42);
    DEBUG_EXPECT_TRUE(head_gpu->init_params(rng2).ok());
    head_gpu->set_compute_device(compute::compute_device::RHI);
    std::vector<gpu::ComputeInput> cis;
    for (auto& g : gpus) cis.push_back(gpu::ComputeInput::from_gpu(g, LayoutKind::image));
    auto gpu_r = head_gpu->forward_multi_device(cis);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    Tensor gpu_t(cpu_r.value().shape(),
                 std::vector<float>(gt.host_data().begin(), gt.host_data().end()));
    float max_diff = 0.0f;
    int nonfinite = 0;
    compare_tensors(cpu_r.value(), gpu_t, max_diff, nonfinite);
    std::cout << "[GL reg_first] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(nonfinite == 0);
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ==============================================================================
// 用例（DX12 / HLSL）
// ==============================================================================
DEBUG_TEST_F(gpu_detect_dx12_fixture, dx12_full_gpu_forward_matches_cpu) {
    run_full_gpu_forward("DX12 full_gpu", {32, 64, 128}, 4, 8);
}

DEBUG_TEST_F(gpu_detect_dx12_fixture, dx12_sync_then_cpu_backward) {
    run_sync_then_backward("DX12 sync+bwd");
}

DEBUG_TEST_F(gpu_detect_dx12_fixture, dx12_mixed_inputs_cpu_fallback) {
    run_mixed_fallback("DX12 mixed");
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
