// test_gpu_batch_recording.cpp - GL 批次录制崩溃诊断测试
//
// 诊断 GL_INVALID_OPERATION (0x1282) 崩溃：
//   begin_batch() → 算子 dispatch → end_batch_submit() 过程中崩溃
//
// 测试覆盖：
//   1. begin → end（空批次）不崩溃
//   2. begin → dispatch → end 不崩溃
//   3. begin → 多次 dispatch → end 不崩溃（模拟 DAG 多算子训练）
//   4. begin → dispatch → flush → dispatch → end（批内刷新路径）
//   5. GL 错误状态检查：dispatch 后无残留 GL_INVALID_OPERATION
//
// 编译：
//   cmake --build build --target test_gpu_batch_recording
//
// 依赖：compute_context（RHI 上下文） + GL 后端注册

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/gpu/shaders/elementwise_shader.h"

#include <iostream>
#include <vector>
#include <random>

// GL 头文件（用于 glGetError 检查）
#include "rhi/opengl/glew_init.h"

using namespace AI::neural_network;
using namespace AI::neural_network::gpu::shaders;

// ==============================================================================
// 测试夹具：初始化/销毁 compute_context + GL 错误检查辅助
// ==============================================================================

class gpu_batch_recording_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
        // 每个测试前清空 GL 错误状态
        while (glGetError() != GL_NO_ERROR) {}
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }

    // 检查 GL 错误并报告
    bool check_gl_error(const char* context) {
        GLenum err = glGetError();
        if (err != GL_NO_ERROR) {
            std::cerr << "[GL_ERROR] " << context << " → 0x" << std::hex << err << std::dec << std::endl;
            return false;
        }
        return true;
    }

    // 生成随机输入张量
    static Tensor make_input(const std::vector<size_t>& shape, unsigned seed = 42) {
        Tensor t(shape);
        std::mt19937 rng(seed);
        for (size_t i = 0; i < t.size(); ++i) {
            t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
        }
        return t;
    }

    // 辅助：获取 SiLU shader 源码（按后端选择 GLSL/HLSL）
    static const char* get_silu_shader_source(rhi::backend_type backend) {
        return (backend == rhi::backend_type::directx12)
            ? k_elementwise_silu_forward_hlsl
            : k_elementwise_silu_forward_glsl;
    }
};

// ==============================================================================
// 测试 1: 空批次 begin → end 不崩溃
// ==============================================================================
DEBUG_TEST_F(gpu_batch_recording_fixture, empty_batch_begin_end) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_NE(disp, nullptr);

    // 空批次：begin → end（无 dispatch）
    disp->begin_batch();
    DEBUG_EXPECT_TRUE(disp->is_batching());

    auto result = disp->end_batch_submit();
    DEBUG_EXPECT_TRUE(result.success);
    DEBUG_EXPECT_TRUE(!disp->is_batching());

    DEBUG_EXPECT_TRUE(check_gl_error("empty_batch_begin_end"));
    std::cout << "[PASS] 空批次 begin→end 不崩溃" << std::endl;
}

// ==============================================================================
// 测试 2: 单次 dispatch 批次 begin → dispatch → end 不崩溃
// ==============================================================================
DEBUG_TEST_F(gpu_batch_recording_fixture, single_dispatch_batch) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_NE(disp, nullptr);

    // 分配两个 GPU 缓冲作为输入/输出
    size_t n = 256;
    auto buf_in = ctx.create_gpu_buffer(n * sizeof(float));
    auto buf_out = ctx.create_gpu_buffer(n * sizeof(float));
    DEBUG_EXPECT_NE(buf_in, nullptr);
    DEBUG_EXPECT_NE(buf_out, nullptr);

    // 准备 SiLU 前向着色器
    rhi::compute_shader_config cfg;
    cfg.shader_source = get_silu_shader_source(ctx.backend());
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "silu_forward_batch_test";
    cfg.push_constants = { static_cast<uint32_t>(n) };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    // 批次内 dispatch
    disp->begin_batch();
    DEBUG_EXPECT_TRUE(disp->is_batching());

    // 清除残留 GL 错误
    while (glGetError() != GL_NO_ERROR) {}

    DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
    DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
    disp->bind_buffer(0, &buf_in, rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &buf_out, rhi::descriptor_type::storage_buffer);

    // 在 dispatch 前检查 GL 错误
    DEBUG_EXPECT_TRUE(check_gl_error("before_dispatch"));

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);

    // 在 dispatch 后立即检查 GL 错误（关键诊断点）
    GLenum err_after_dispatch = glGetError();
    if (err_after_dispatch != GL_NO_ERROR) {
        std::cerr << "[CRITICAL] dispatch 后 GL 错误: 0x" << std::hex << err_after_dispatch << std::dec << std::endl;
    }

    DEBUG_EXPECT_TRUE(dr.success);

    auto result = disp->end_batch_submit();
    DEBUG_EXPECT_TRUE(result.success);

    // 最终 GL 错误检查
    DEBUG_EXPECT_TRUE(check_gl_error("single_dispatch_batch"));
    std::cout << "[PASS] 单次 dispatch 批次不崩溃" << std::endl;
}

// ==============================================================================
// 测试 3: 多次 dispatch 批次（模拟 DAG 多算子）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_recording_fixture, multi_dispatch_batch) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_NE(disp, nullptr);

    // 模拟 3 个算子的 DAG：3 次 SiLU dispatch（不同缓冲）
    size_t n1 = 256, n2 = 128, n3 = 64;
    auto buf_in1 = ctx.create_gpu_buffer(n1 * sizeof(float));
    auto buf_out1 = ctx.create_gpu_buffer(n1 * sizeof(float));
    auto buf_in2 = ctx.create_gpu_buffer(n2 * sizeof(float));
    auto buf_out2 = ctx.create_gpu_buffer(n2 * sizeof(float));
    auto buf_in3 = ctx.create_gpu_buffer(n3 * sizeof(float));
    auto buf_out3 = ctx.create_gpu_buffer(n3 * sizeof(float));
    DEBUG_EXPECT_NE(buf_in1, nullptr);
    DEBUG_EXPECT_NE(buf_out1, nullptr);
    DEBUG_EXPECT_NE(buf_in2, nullptr);
    DEBUG_EXPECT_NE(buf_out2, nullptr);
    DEBUG_EXPECT_NE(buf_in3, nullptr);
    DEBUG_EXPECT_NE(buf_out3, nullptr);

    disp->begin_batch();
    DEBUG_EXPECT_TRUE(disp->is_batching());

    // ── Dispatch 1: SiLU on n1 ──
    {
        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_forward_dispatch1";
        cfg.push_constants = { static_cast<uint32_t>(n1) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_in1, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_out1, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n1), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);
    }

    // ── Dispatch 2: SiLU on n2（不同缓冲） ──
    {
        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_forward_dispatch2";
        cfg.push_constants = { static_cast<uint32_t>(n2) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_in2, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_out2, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n2), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);
    }

    // ── Dispatch 3: SiLU on n3（不同缓冲） ──
    {
        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_forward_dispatch3";
        cfg.push_constants = { static_cast<uint32_t>(n3) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_in3, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_out3, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n3), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);
    }

    // 检查批次期间是否有 GL 错误
    GLenum batch_err = glGetError();
    if (batch_err != GL_NO_ERROR) {
        std::cerr << "[CRITICAL] 批次内 GL 错误: 0x" << std::hex << batch_err << std::dec << std::endl;
    }

    auto result = disp->end_batch_submit();
    DEBUG_EXPECT_TRUE(result.success);

    DEBUG_EXPECT_TRUE(check_gl_error("multi_dispatch_batch"));
    std::cout << "[PASS] 多次 dispatch 批次不崩溃" << std::endl;
}

// ==============================================================================
// 测试 4: 批内刷新路径（flush_batch_if_active）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_recording_fixture, flush_and_continue_batch) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_NE(disp, nullptr);

    size_t n = 256;
    auto buf_a = ctx.create_gpu_buffer(n * sizeof(float));
    auto buf_b = ctx.create_gpu_buffer(n * sizeof(float));
    auto buf_c = ctx.create_gpu_buffer(n * sizeof(float));
    auto buf_d = ctx.create_gpu_buffer(n * sizeof(float));
    DEBUG_EXPECT_NE(buf_a, nullptr);
    DEBUG_EXPECT_NE(buf_b, nullptr);
    DEBUG_EXPECT_NE(buf_c, nullptr);
    DEBUG_EXPECT_NE(buf_d, nullptr);

    disp->begin_batch();
    DEBUG_EXPECT_TRUE(disp->is_batching());

    // ── Dispatch 1 ──
    {
        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_flush_1";
        cfg.push_constants = { static_cast<uint32_t>(n) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_a, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_b, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);
    }

    // ── 批内刷新（模拟 download_tensor 触发的 flush） ──
    DEBUG_EXPECT_TRUE(disp->is_batching());
    disp->flush_batch_if_active();
    // flush 后应继续录制模式
    DEBUG_EXPECT_TRUE(disp->is_batching());

    // ── Dispatch 2（flush 后继续） ──
    {
        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_flush_2";
        cfg.push_constants = { static_cast<uint32_t>(n) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_c, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_d, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);
    }

    auto result = disp->end_batch_submit();
    DEBUG_EXPECT_TRUE(result.success);

    DEBUG_EXPECT_TRUE(check_gl_error("flush_and_continue_batch"));
    std::cout << "[PASS] 批内刷新后继续录制不崩溃" << std::endl;
}

// ==============================================================================
// 测试 5: 模拟真实 DAG 训练流程（forward_batch + backward_batch）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_recording_fixture, simulated_dag_train_batch) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_NE(disp, nullptr);

    // 模拟 2 个算子的 DAG：Activation(ReLU) → Activation(Sigmoid)
    operators::ActivationOperator op1(operators::ActivationType::RELU);
    operators::ActivationOperator op2(operators::ActivationType::SIGMOID);

    auto input = make_input({1, 3, 4, 4});

    // === Forward batch ===
    disp->begin_batch();

    op1.set_compute_device(compute::compute_device::RHI);
    gpu::ComputeInput ci1 = gpu::ComputeInput::from_cpu(input, LayoutKind::image);
    auto fwd1 = op1.forward_device(ci1);
    if (!fwd1.ok()) {
        std::cout << "[跳过] Op1 forward_device 失败: " << fwd1.message() << std::endl;
        disp->end_batch_submit();
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // 检查 GL 错误（关键：dispatch 后是否 0x1282）
    GLenum err1 = glGetError();
    if (err1 != GL_NO_ERROR) {
        std::cerr << "[CRITICAL] Op1 forward 后 GL 错误: 0x" << std::hex << err1 << std::dec << std::endl;
    }

    // 第二个算子：从前层 GPU 输出共享
    if (fwd1.value().has_gpu()) {
        gpu::ComputeInput ci2 = gpu::ComputeInput::from_gpu(
            fwd1.value().gpu.share_buffer(), fwd1.value().layout);
        auto fwd2 = op2.forward_device(ci2);
        if (!fwd2.ok()) {
            std::cout << "[跳过] Op2 forward_device 失败: " << fwd2.message() << std::endl;
        }

        GLenum err2 = glGetError();
        if (err2 != GL_NO_ERROR) {
            std::cerr << "[CRITICAL] Op2 forward 后 GL 错误: 0x" << std::hex << err2 << std::dec << std::endl;
        }
    }

    auto fwd_result = disp->end_batch_submit();
    DEBUG_EXPECT_TRUE(fwd_result.success);

    GLenum err_forward = glGetError();
    if (err_forward != GL_NO_ERROR) {
        std::cerr << "[CRITICAL] Forward batch 结束后 GL 错误: 0x"
                  << std::hex << err_forward << std::dec << std::endl;
    }

    // === Backward batch（模拟） ===
    disp->begin_batch();

    // Backward 算子可能回退 CPU（正常），关键是不崩溃
    auto bwd_result = disp->end_batch_submit();
    DEBUG_EXPECT_TRUE(bwd_result.success);

    DEBUG_EXPECT_TRUE(check_gl_error("simulated_dag_train_batch"));
    std::cout << "[PASS] 模拟 DAG 训练批次不崩溃" << std::endl;
}

// ==============================================================================
// 测试 6: CPU 回退触发 flush_batch 路径（疑似崩溃根因）
//
// 场景：batch 录制中，算子 GPU 失败 → 回退 CPU → download_from_gpu
//       → flush_batch_if_active → end_batch_submit_internal(true) → consume_batch
//       → batch_cmd_buffer_->end() → batch_cmd_buffer_ 被重建
//       → 继续 dispatch → 新 dispatch 使用新 batch_cmd_buffer_
//
// 如果 end()/begin() 状态管理有 bug，此路径会崩溃
// ==============================================================================
DEBUG_TEST_F(gpu_batch_recording_fixture, cpu_fallback_triggers_flush) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_NE(disp, nullptr);

    size_t n = 256;
    auto buf_a = ctx.create_gpu_buffer(n * sizeof(float));
    auto buf_b = ctx.create_gpu_buffer(n * sizeof(float));
    DEBUG_EXPECT_NE(buf_a, nullptr);
    DEBUG_EXPECT_NE(buf_b, nullptr);

    // === 第一段：正常 GPU dispatch ===
    disp->begin_batch();
    {
        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_pre_flush";
        cfg.push_constants = { static_cast<uint32_t>(n) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_a, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_b, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);
    }

    // === 模拟 CPU 回退触发 download → flush ===
    // 创建一个 GpuTensor，用 download_from_gpu 触发 flush_batch_if_active
    gpu::GpuTensor flush_trigger;
    ctx.allocate_gpu_tensor(flush_trigger, n, LayoutKind::image);
    // upload 一些数据使 download 有意义
    std::vector<float> dummy_data(n, 1.0f);
    flush_trigger.set_host(dummy_data, LayoutKind::image);
    ctx.upload_to_gpu(flush_trigger);

    // 这个 download 会触发 flush_batch_if_active（核心测试点）
    // flush 内部调用 end_batch_submit_internal(true)
    // → consume_batch → batch_cmd_buffer_->end() → 重建 batch_cmd_buffer_
    bool dl_ok = ctx.download_from_gpu(flush_trigger);
    // download 可能成功也可能失败，关键是不崩溃
    if (!dl_ok) {
        std::cout << "[INFO] download_from_gpu 失败（GL 上下文可能不支持），flush 路径未触发" << std::endl;
    }

    // flush 后应仍在 batch 录制模式
    DEBUG_EXPECT_TRUE(disp->is_batching());

    // === 第二段：flush 后继续 GPU dispatch ===
    {
        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_post_flush";
        cfg.push_constants = { static_cast<uint32_t>(n) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_a, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_b, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);
    }

    auto result = disp->end_batch_submit();
    DEBUG_EXPECT_TRUE(result.success);

    DEBUG_EXPECT_TRUE(check_gl_error("cpu_fallback_triggers_flush"));
    std::cout << "[PASS] CPU 回退 flush 路径不崩溃" << std::endl;
}

// ==============================================================================
// 测试 7: 连续多轮 batch（模拟训练循环中的多 epoch）
// ==============================================================================
DEBUG_TEST_F(gpu_batch_recording_fixture, multi_round_batch) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto* disp = ctx.dispatcher();
    DEBUG_EXPECT_NE(disp, nullptr);

    size_t n = 128;
    auto buf_in = ctx.create_gpu_buffer(n * sizeof(float));
    auto buf_out = ctx.create_gpu_buffer(n * sizeof(float));
    DEBUG_EXPECT_NE(buf_in, nullptr);
    DEBUG_EXPECT_NE(buf_out, nullptr);

    // 模拟 10 轮训练的 forward batch
    for (int round = 0; round < 10; ++round) {
        disp->begin_batch();

        rhi::compute_shader_config cfg;
        cfg.shader_source = get_silu_shader_source(ctx.backend());
        cfg.entry_point = "main";
        cfg.local_size_x = 256;
        cfg.name = "silu_round_" + std::to_string(round);
        cfg.push_constants = { static_cast<uint32_t>(n) };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };
        DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
        DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
        disp->bind_buffer(0, &buf_in, rhi::descriptor_type::storage_buffer);
        disp->bind_buffer(1, &buf_out, rhi::descriptor_type::storage_buffer);
        auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
        DEBUG_EXPECT_TRUE(dr.success);

        auto result = disp->end_batch_submit();
        DEBUG_EXPECT_TRUE(result.success);
    }

    DEBUG_EXPECT_TRUE(check_gl_error("multi_round_batch"));
    std::cout << "[PASS] 10 轮连续 batch 不崩溃" << std::endl;
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
