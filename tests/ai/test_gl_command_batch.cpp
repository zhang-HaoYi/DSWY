// test_gl_command_batch.cpp —— RHI 路径 OpenGL 计算命令批处理（command batch）隔离测试
//
// 背景（P0 排查）：GL 训练 loss 恒定（权重不更新），二分实验锁定引入点为 T16
// 命令批处理（compute_shader.h 的 begin_batch/end_batch_submit 路径）。本测试在
// RHI/GL 层隔离验证「批处理」与「单算子立即执行」两条路径的行为是否一致，不涉及
// YOLOv8 网络，以便精确定位批处理引入的行为差异。
//
// 载体：最简 scale 着色器（data_out[i] = data_in[i] * scale），逐元素缩放语义，
// 便于与 CPU 期望值逐元素对比。uniform 遵循 push_constant_1_N 命名约束
// （shader_registry.h 记录），scale 以位模式存于 push_constant_1_1。
//
// 硬约束：只通过 RHI 公共接口（rhi::compute_shader_dispatcher / gpu_device_manager /
// rhi::buffer_pool）操作，绝不直接调用 OpenGL API 或包含 rhi/opengl/ 内部头。
//
// 用例矩阵（每个用例均对比 单算子立即执行 vs 批处理执行 与 CPU 期望值）：
//   a. single_dispatch_baseline ：单算子 dispatch（submit_and_wait）输出正确
//   b. batch_three_dispatches  ：begin_batch → 3 个 dispatch（写 3 个不同 output）→ 全对
//   c. batch_with_dependency   ：A 写 buf1 → B 读 buf1 写 buf2（批内链式依赖）→ 全对
//   d. batch_with_flush_readback：批内 2 dispatch 后读回（flush 临时同步）→ 继续录制第 3 个 → 全对
//   e. batch_reuse_descriptor  ：批内多次复用相同 shader+相同 buffer（T15 缓存命中路径）→ 对
//   f. batch_release_reacquire ：批内释放 buffer 回池 → 再 acquire 同 size 继续 dispatch
//                                （T14 池 + T16 批交互，重点：池化复用与批内快照的交互）→ 对
//
// 用法: test_gl_command_batch [--opengl] [--dx12]
//   --opengl  强制使用 OpenGL 后端（默认，GL 批处理是排查目标）
//   --dx12    强制使用 DirectX12 后端

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "AI/network/gpu/gpu_backend.h"
#include "rhi/buffer_pool.h"
#include "message/print.hpp"
#include <vector>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <memory>
#include <iostream>

// ==================== 公共状态与辅助函数 ====================

static std::string g_backend_name = "none";
static AI::network::gpu::gpu_backend_type g_backend_type =
    AI::network::gpu::gpu_backend_type::opengl;
static AI::network::gpu::gpu_backend_type g_preferred_backend =
    AI::network::gpu::gpu_backend_type::opengl;

// scale 着色器：data_out[i] = data_in[i] * scale
// GLSL：push_constant_1_0 = 元素数；push_constant_1_1 = scale 的 float 位模式
static const char* SCALE_SHADER_GLSL = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer InBuf { float data_in[]; };
layout(std430, binding = 1) buffer OutBuf { float data_out[]; };
uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // scale 位模式（uintBitsToFloat 还原）
void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_0)) return;
    float s = uintBitsToFloat(uint(push_constant_1_1));
    data_out[idx] = data_in[idx] * s;
}
)";

// scale 着色器 HLSL 变体（DX12 后端）：根常量（root index 1 → register b0）2 个 uint
static const char* SCALE_SHADER_HLSL = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer ScaleParams : register(b0) {
    uint element_count;
    uint scale_bits;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx >= element_count) return;
    float s = asfloat(scale_bits);
    data_out[idx] = data_in[idx] * s;
}
)";

// 向量对比：返回是否全一致（tol 内），失败时报告首个不一致元素索引与双方值
static bool expect_close(const std::vector<float>& actual,
                         const std::vector<float>& expected,
                         float tol, const std::string& label) {
    if (actual.size() != expected.size()) {
        print(MES::_err, "[cmd_batch] {} 尺寸不匹配: actual={} expected={}",
              label, actual.size(), expected.size());
        return false;
    }
    for (size_t i = 0; i < actual.size(); ++i) {
        if (std::fabs(actual[i] - expected[i]) > tol) {
            print(MES::_err, "[cmd_batch] {} 首个不一致 @idx={} actual={} expected={} (diff={:.3e})",
                  label, i, actual[i], expected[i], std::fabs(actual[i] - expected[i]));
            return false;
        }
    }
    print(MES::_log, "[cmd_batch] {} PASS ({} 元素全一致)", label, actual.size());
    return true;
}

// 确定性伪随机输入（固定种子，可复现）
static std::vector<float> make_input(size_t n, uint32_t seed) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = 0.5f * (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f);
    }
    return v;
}

// 通过 RHI 公共接口调度一次 scale：set_shader → create_and_bind_descriptor_set →
// bind_buffer → dispatch。当前处于批次录制时仅录制（批内 dispatch 立即返回 success），
// 否则单算子立即执行（submit_and_wait）。
static bool run_scale(rhi::compute_shader_dispatcher& dispatcher,
                      AI::network::gpu::gpu_tensor& in,
                      AI::network::gpu::gpu_tensor& out,
                      uint32_t count, float scale,
                      const std::string& name) {
    rhi::compute_shader_config config;
    // 按后端选择着色器源码：GLSL（GL）/ HLSL（DX12），其余后端无源码则失败
    if (g_backend_type == AI::network::gpu::gpu_backend_type::opengl) {
        config.shader_source = SCALE_SHADER_GLSL;
    } else if (g_backend_type == AI::network::gpu::gpu_backend_type::directx12) {
        config.shader_source = SCALE_SHADER_HLSL;
    } else {
        print(MES::_err, "[cmd_batch] {} 不支持的着色器后端", name);
        return false;
    }
    config.entry_point = "main";
    config.local_size_x = 256;
    config.name = name;
    uint32_t scale_bits = 0;
    std::memcpy(&scale_bits, &scale, sizeof(float));  // scale 的位模式
    config.push_constants = { count, scale_bits };

    if (!dispatcher.set_shader(config)) {
        print(MES::_err, "[cmd_batch] {} set_shader 失败", name);
        return false;
    }
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    if (!dispatcher.create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "[cmd_batch] {} create_and_bind_descriptor_set 失败", name);
        return false;
    }
    dispatcher.bind_buffer(0, &in.buffer);
    dispatcher.bind_buffer(1, &out.buffer);
    dispatcher.set_push_constants(config.push_constants);

    rhi::compute_dispatch_dims dims = rhi::compute_dispatch_dims::from_global(count, 256);
    auto r = dispatcher.dispatch(dims);
    if (!r.is_valid()) {
        print(MES::_err, "[cmd_batch] {} dispatch 失败: {}", name, r.error_message);
        return false;
    }
    return true;
}

// ==================== 测试夹具 ====================

// 夹具：初始化 GPU 设备 + 独立 compute_shader_dispatcher（与显存缓冲池退役联动）。
// 与 gpu_forward_dispatcher::initialize 的 wiring 一致（T16 训练路径的池联动语义），
// 使批处理路径的 advance/retire 真实驱动缓冲池。
class cmd_batch_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto r = device_mgr_.initialize(g_preferred_backend);
        if (!r.ok()) {
            print(MES::_war, "[cmd_batch] GPU 初始化失败，用例将 SKIP: {}", r.error_string());
            gpu_ready_ = false;
            return;
        }
        gpu_ready_ = true;
        g_backend_type = device_mgr_.get_backend_type();
        switch (g_backend_type) {
            case AI::network::gpu::gpu_backend_type::opengl:    g_backend_name = "OpenGL"; break;
            case AI::network::gpu::gpu_backend_type::directx12: g_backend_name = "DirectX12"; break;
            default: g_backend_name = "none"; break;
        }
        print(MES::_inf, "[cmd_batch] 后端 = {}", g_backend_name);

        dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!dispatcher_->initialize(device_mgr_.get_device_shared())) {
            print(MES::_err, "[cmd_batch] dispatcher 初始化失败");
            gpu_ready_ = false;
            return;
        }
        // 与显存缓冲池退役联动（GL 后端有池；DX12 等无池时跳过，池交互用例自动降级）
        pool_ = device_mgr_.get_buffer_pool();
        if (pool_) {
            dispatcher_->set_pool_linkage(
                [pool = pool_]() { pool->advance_submit_seq(); },
                [pool = pool_]() { pool->retire_until(pool->current_submit_seq()); },
                [pool = pool_]() -> size_t {
                    uint64_t seq = pool->current_submit_seq();
                    if (seq > 0) return pool->retire_until(seq - 1);
                    return 0;
                },
                // T7 P1-1：池纪元入描述符缓存完整键（generation 回调接线验证）
                [pool = pool_]() -> uint64_t { return pool->generation(); });
        }
    }

    void tear_down() override {
        dispatcher_.reset();
        device_mgr_.shutdown();
    }

    AI::network::gpu::gpu_device_manager device_mgr_;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    std::shared_ptr<rhi::buffer_pool> pool_;
    bool gpu_ready_ = false;
};

// ==================== a. 单算子基线 ====================

DEBUG_TEST_F(cmd_batch_fixture, single_dispatch_baseline) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr uint32_t N = 4096;
    auto in = device_mgr_.create_buffer(N);
    in.host_data = make_input(N, 1001);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in).ok());
    auto out = device_mgr_.create_buffer(N);
    // 预填充非零哨兵，防止「GPU 未写 → 读回陈旧值」被误判为 PASS
    std::fill(out.host_data.begin(), out.host_data.end(), -777.0f);

    const float scale = 2.0f;
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in, out, N, scale, "scale_a"));
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(out).ok());

    std::vector<float> expected(N);
    for (uint32_t i = 0; i < N; ++i) expected[i] = in.host_data[i] * scale;
    DEBUG_EXPECT_TRUE(expect_close(out.host_data, expected, 1e-5f, "a 单算子立即执行 vs CPU (scale=2)"));
}

// ==================== b. 批内 3 个 dispatch（写 3 个不同 output） ====================

DEBUG_TEST_F(cmd_batch_fixture, batch_three_dispatches) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr uint32_t N = 4096;
    auto in = device_mgr_.create_buffer(N);
    in.host_data = make_input(N, 2001);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in).ok());
    auto o1 = device_mgr_.create_buffer(N);
    auto o2 = device_mgr_.create_buffer(N);
    auto o3 = device_mgr_.create_buffer(N);
    std::fill(o1.host_data.begin(), o1.host_data.end(), -1.0f);
    std::fill(o2.host_data.begin(), o2.host_data.end(), -1.0f);
    std::fill(o3.host_data.begin(), o3.host_data.end(), -1.0f);

    dispatcher_->begin_batch();
    DEBUG_EXPECT_TRUE(dispatcher_->is_batching());
    bool ok = run_scale(*dispatcher_, in, o1, N, 2.0f, "scale_b1")
           && run_scale(*dispatcher_, in, o2, N, 3.0f, "scale_b2")
           && run_scale(*dispatcher_, in, o3, N, 4.0f, "scale_b3");
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    auto end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    DEBUG_EXPECT_TRUE(!dispatcher_->is_batching());
    if (!end_r.is_valid()) return;

    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(o1).ok());
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(o2).ok());
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(o3).ok());
    std::vector<float> e2(N), e3(N), e4(N);
    for (uint32_t i = 0; i < N; ++i) {
        e2[i] = in.host_data[i] * 2.0f;
        e3[i] = in.host_data[i] * 3.0f;
        e4[i] = in.host_data[i] * 4.0f;
    }
    DEBUG_EXPECT_TRUE(expect_close(o1.host_data, e2, 1e-5f, "b 批内第1个 dispatch (scale=2)"));
    DEBUG_EXPECT_TRUE(expect_close(o2.host_data, e3, 1e-5f, "b 批内第2个 dispatch (scale=3)"));
    DEBUG_EXPECT_TRUE(expect_close(o3.host_data, e4, 1e-5f, "b 批内第3个 dispatch (scale=4)"));
}

// ==================== c. 批内链式依赖（uav_barrier 在批内） ====================

DEBUG_TEST_F(cmd_batch_fixture, batch_with_dependency) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr uint32_t N = 4096;
    auto in = device_mgr_.create_buffer(N);
    in.host_data = make_input(N, 3001);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in).ok());
    auto mid = device_mgr_.create_buffer(N);
    auto out = device_mgr_.create_buffer(N);
    std::fill(mid.host_data.begin(), mid.host_data.end(), -1.0f);
    std::fill(out.host_data.begin(), out.host_data.end(), -1.0f);

    dispatcher_->begin_batch();
    // A: in → mid (scale=2)；B: mid → out (scale=3)，B 依赖 A 的写结果，屏障在批内
    bool ok = run_scale(*dispatcher_, in, mid, N, 2.0f, "scale_c1")
           && run_scale(*dispatcher_, mid, out, N, 3.0f, "scale_c2");
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    auto end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    if (!end_r.is_valid()) return;

    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(mid).ok());
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(out).ok());
    std::vector<float> e_mid(N), e_out(N);
    for (uint32_t i = 0; i < N; ++i) {
        e_mid[i] = in.host_data[i] * 2.0f;
        e_out[i] = in.host_data[i] * 6.0f;
    }
    DEBUG_EXPECT_TRUE(expect_close(mid.host_data, e_mid, 1e-5f, "c A 输出 mid (scale=2)"));
    DEBUG_EXPECT_TRUE(expect_close(out.host_data, e_out, 1e-5f, "c B 输出 out=mid*3 (批内链式依赖)"));
}

// ==================== d. 批内 flush 读回后继续录制 ====================

DEBUG_TEST_F(cmd_batch_fixture, batch_with_flush_readback) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr uint32_t N = 4096;
    auto in = device_mgr_.create_buffer(N);
    in.host_data = make_input(N, 4001);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in).ok());
    auto o1 = device_mgr_.create_buffer(N);
    auto o2 = device_mgr_.create_buffer(N);
    auto o3 = device_mgr_.create_buffer(N);
    std::fill(o1.host_data.begin(), o1.host_data.end(), -1.0f);
    std::fill(o2.host_data.begin(), o2.host_data.end(), -1.0f);
    std::fill(o3.host_data.begin(), o3.host_data.end(), -1.0f);

    dispatcher_->begin_batch();
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in, o1, N, 2.0f, "scale_d1"));
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in, o2, N, 3.0f, "scale_d2"));
    // 批内读回：与 gpu_forward_dispatcher::download_tensor 同语义——读回前强制
    // flush_batch_if_active（临时同步：提交并执行已录制命令后继续录制）
    dispatcher_->flush_batch_if_active();
    DEBUG_EXPECT_TRUE(dispatcher_->is_batching());  // flush 后仍在批次模式
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(o1).ok());
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(o2).ok());
    // flush 后继续录制第 3 个 dispatch
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in, o3, N, 4.0f, "scale_d3"));
    auto end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    if (!end_r.is_valid()) return;
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(o3).ok());

    std::vector<float> e2(N), e3(N), e4(N);
    for (uint32_t i = 0; i < N; ++i) {
        e2[i] = in.host_data[i] * 2.0f;
        e3[i] = in.host_data[i] * 3.0f;
        e4[i] = in.host_data[i] * 4.0f;
    }
    DEBUG_EXPECT_TRUE(expect_close(o1.host_data, e2, 1e-5f, "d flush 读回 o1 (scale=2)"));
    DEBUG_EXPECT_TRUE(expect_close(o2.host_data, e3, 1e-5f, "d flush 读回 o2 (scale=3)"));
    DEBUG_EXPECT_TRUE(expect_close(o3.host_data, e4, 1e-5f, "d flush 后继续录制 o3 (scale=4)"));
}

// ==================== e. 复用相同 shader+相同 buffer（T15 缓存命中路径） ====================

DEBUG_TEST_F(cmd_batch_fixture, batch_reuse_descriptor) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr uint32_t N = 4096;
    auto in = device_mgr_.create_buffer(N);
    in.host_data = make_input(N, 5001);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in).ok());
    auto out = device_mgr_.create_buffer(N);
    std::fill(out.host_data.begin(), out.host_data.end(), -1.0f);

    // 1) 单算子立即执行（预热：建立 shader + descriptor set 缓存）
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in, out, N, 2.0f, "scale_e0"));
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(out).ok());
    std::vector<float> e0(N);
    for (uint32_t i = 0; i < N; ++i) e0[i] = in.host_data[i] * 2.0f;
    DEBUG_EXPECT_TRUE(expect_close(out.host_data, e0, 1e-5f, "e 单算子预热 (scale=2)"));

    // 2) 批内 3 次复用相同 shader + 相同 buffer 组合（缓存指纹一致 → 同一 descriptor set）
    dispatcher_->begin_batch();
    bool ok = run_scale(*dispatcher_, in, out, N, 3.0f, "scale_e1")
           && run_scale(*dispatcher_, in, out, N, 4.0f, "scale_e2")
           && run_scale(*dispatcher_, in, out, N, 5.0f, "scale_e3");
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    auto end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    if (!end_r.is_valid()) return;
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(out).ok());
    std::vector<float> e1(N);
    for (uint32_t i = 0; i < N; ++i) e1[i] = in.host_data[i] * 5.0f;  // 末次 scale=5 覆盖
    DEBUG_EXPECT_TRUE(expect_close(out.host_data, e1, 1e-5f, "e 批内复用缓存 set 输出 (末次 scale=5 覆盖)"));

    // 3) 跨批次再次复用同一组合（缓存跨批次保持）
    dispatcher_->begin_batch();
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in, out, N, 6.0f, "scale_e4"));
    end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    if (!end_r.is_valid()) return;
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(out).ok());
    std::vector<float> e2(N);
    for (uint32_t i = 0; i < N; ++i) e2[i] = in.host_data[i] * 6.0f;
    DEBUG_EXPECT_TRUE(expect_close(out.host_data, e2, 1e-5f, "e 跨批次复用缓存 set 输出 (scale=6)"));
}

// ==================== f. 批内释放缓冲回池 → 再 acquire 同 size（T14 池 + T16 批交互） ====================

DEBUG_TEST_F(cmd_batch_fixture, batch_release_reacquire) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP
    if (!pool_) {
        print(MES::_war, "[cmd_batch] f 缓冲池交互用例：当前后端无缓冲池，SKIP");
        return;
    }

    constexpr uint32_t N = 4096;
    auto in = device_mgr_.create_buffer(N);
    in.host_data = make_input(N, 6001);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in).ok());
    auto in2 = device_mgr_.create_buffer(N);
    in2.host_data = make_input(N, 6002);  // dispatch B 的输入
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in2).ok());

    auto out1 = device_mgr_.create_buffer(N);
    std::fill(out1.host_data.begin(), out1.host_data.end(), -1.0f);

    dispatcher_->begin_batch();
    // dispatch A：in → out1 (scale=2)，已录制（快照持有 out1 的 GL 句柄）
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in, out1, N, 2.0f, "scale_f1"));

    // 批内释放 out1 回池（唯一引用析构 → 入 pending 延迟退役队列，标记当前提交序号）。
    // 关键：已录制未执行的 dispatch A 仍引用该缓冲——池在批内不得把它放行复用。
    // T10.2（G3）：buffer_pool::release 现收 rhi::buffer_handle（不再收 AI gpu_tensor）。
    // 注意：release 按值传参，必须把 out1 的 buffer 所有权 move 进句柄（拷贝传参会保留
    // out1 自身引用，缓冲不会真正回池，本用例将退化为空转）
    rhi::buffer* out1_raw = out1.buffer.get();  // 记录底层缓冲指针（诊断/断言用）
    pool_->release(rhi::buffer_handle{std::move(out1.buffer), out1.element_count});

    // 同 size 重新 acquire：正确语义下必须返回「新」缓冲（out1 处于 pending 未确认，
    // 不可复用）。若池把 out1 底层缓冲放行给 out2，dispatch B 将覆盖 A 的输出，
    // 批内快照（descriptor set）与池化复用发生冲突 —— 本断言直接捕获
    auto out2 = device_mgr_.create_buffer(N);
    DEBUG_EXPECT_NE(out2.buffer.get(), out1_raw);
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, in2, out2, N, 3.0f, "scale_f2"));

    auto end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    if (!end_r.is_valid()) return;

    // 批尾退役后重新 acquire：应命中 out1 的底层缓冲（此时 GPU 内容为 dispatch A 的结果）。
    // 若池在批内放行复用导致 out2 与 out1 别名，此处读回的是 B 覆盖后的数据 → 断言失败
    auto out1b = device_mgr_.create_buffer(N);
    DEBUG_EXPECT_EQ(out1b.buffer.get(), out1_raw);
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(out1b).ok());
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(out2).ok());

    std::vector<float> e1(N), e2(N);
    for (uint32_t i = 0; i < N; ++i) {
        e1[i] = in.host_data[i] * 2.0f;   // dispatch A 期望结果
        e2[i] = in2.host_data[i] * 3.0f;  // dispatch B 期望结果
    }
    DEBUG_EXPECT_TRUE(expect_close(out1b.host_data, e1, 1e-5f, "f A 输出（批内释放→批尾复用读回, scale=2）"));
    DEBUG_EXPECT_TRUE(expect_close(out2.host_data, e2, 1e-5f, "f B 输出（批内 re-acquire 新缓冲, scale=3）"));
}

// ==================== g. DX12 批次 UAV 屏障回归测试 ====================
//
// 回归目标：修复 compute_shader.h record_batch_dispatch 中
//   cb->resource_barrier()  // DX12 空操作!
// 改为逐缓冲 cb->uav_barrier(*buf) 的 bug。
//
// 场景：A 全 1.0，B 全 0.0；同一批次内两次 dispatch（同一 shader，B[i]=input[i]*2）：
//   1) B = A * 2   → B 应为 2.0
//   2) B = B * 3   → B 应为 6.0（依赖第 1 次的输出，需要 UAV 屏障）
// 无有效 UAV 屏障时，第 2 次 dispatch 读到 B 的初始值 0.0 → 输出 0.0，断言失败。

DEBUG_TEST_F(cmd_batch_fixture, dx12_batch_uav_barrier) {
    if (!gpu_ready_) return;

    constexpr uint32_t N = 4096;

    // A 全 1.0
    auto A = device_mgr_.create_buffer(N);
    std::fill(A.host_data.begin(), A.host_data.end(), 1.0f);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(A).ok());

    // B 全 0.0（哨兵：预填充 0.0 之外的值，验证 GPU 确实写入了）
    auto B = device_mgr_.create_buffer(N);
    std::fill(B.host_data.begin(), B.host_data.end(), -999.0f);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(B).ok());

    dispatcher_->begin_batch();
    // 第 1 次：B = A * 2.0 → B 应为 2.0
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, A, B, N, 2.0f, "uav_b1"));
    // 第 2 次：B = B * 3.0 → B 应为 6.0（依赖第 1 次的输出，需 UAV 屏障）
    DEBUG_EXPECT_TRUE(run_scale(*dispatcher_, B, B, N, 3.0f, "uav_b2"));
    auto end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    if (!end_r.is_valid()) return;

    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(B).ok());
    std::vector<float> expected(N, 6.0f);
    DEBUG_EXPECT_TRUE(expect_close(B.host_data, expected, 1e-5f,
        "g DX12 批次 UAV 屏障 (A→B*2, B→B*3, 期望 B=6.0)"));
}

// ==================== h. V5 描述符缓存反证探针 ====================
//
// 场景（批内两 dispatch，同一 shader 名、不同输出缓冲 ⇒ 资源键不同）：
//   d1: in → h1 (scale=2)；d2: in → h2 (scale=3)
// 臂由进程级注入决定（rhi::desc_cache_force_hash_collision / rhi::desc_cache_skip_bucket_compare，
// 环境变量 RHI_DESC_CACHE_FORCE_HASH_COLLISION / RHI_DESC_CACHE_NO_BUCKET_COMPARE）：
//   · 默认（双关）与臂A（FORCE 开、SKIP 关）：两次 dispatch 结果都必须正确
//     ——臂A 下全部指纹恒同，正确性只能来自桶内完整键二次比对 ⇒ 证明「错命中被拦下」。
//   · 臂B（FORCE+SKIP 同开，建议 --debug_filter 只跑本用例）：跳过二次比对 ⇒
//     d2 错命中复用 d1 的 set（绑定 h1），d2 写进 h1（覆盖为 in*3）、h2 保持哨兵
//     ⇒ 证明「错命中可复现」，两臂对照即完整反证链。

DEBUG_TEST_F(cmd_batch_fixture, desc_cache_collision_probe) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr uint32_t N = 4096;
    auto in = device_mgr_.create_buffer(N);
    in.host_data = make_input(N, 7001);
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(in).ok());
    auto h1 = device_mgr_.create_buffer(N);
    auto h2 = device_mgr_.create_buffer(N);
    std::fill(h1.host_data.begin(), h1.host_data.end(), -1.0f);
    std::fill(h2.host_data.begin(), h2.host_data.end(), -2.0f);  // 哨兵：未被写则读回原值
    // 哨兵必须真实上机：不上传时 GPU 侧为初始零，「未被写」会读回 0 而非 -2，
    // 反证臂B 的错命中判定（h2 保持哨兵）会失真
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(h1).ok());
    DEBUG_EXPECT_TRUE(device_mgr_.upload_to_gpu(h2).ok());

    const bool force = rhi::desc_cache_force_hash_collision;
    const bool skip = rhi::desc_cache_skip_bucket_compare;
    if (force) {
        print(MES::_inf, "[cmd_batch] h 反证注入生效: FORCE={} SKIP={}",
              force ? 1 : 0, skip ? 1 : 0);
    }

    dispatcher_->begin_batch();
    // 同一 shader 名（"scale_h"）⇒ 同一着色器缓存键/描述符 shader_id，隔离资源维度
    bool ok = run_scale(*dispatcher_, in, h1, N, 2.0f, "scale_h")
           && run_scale(*dispatcher_, in, h2, N, 3.0f, "scale_h");
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    auto end_r = dispatcher_->end_batch_submit();
    DEBUG_EXPECT_TRUE(end_r.is_valid());
    if (!end_r.is_valid()) return;

    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(h1).ok());
    DEBUG_EXPECT_TRUE(device_mgr_.download_from_gpu(h2).ok());

    std::vector<float> e_h1(N), e_h2(N), sentinel_h2(N, -2.0f);
    for (uint32_t i = 0; i < N; ++i) {
        e_h1[i] = in.host_data[i] * 2.0f;
        e_h2[i] = in.host_data[i] * 3.0f;
    }
    if (force && skip) {
        // 反证臂B：跳过桶内二次比对 ⇒ 错命中复现——d2 绑到 d1 的输出缓冲 h1
        DEBUG_EXPECT_TRUE(expect_close(h2.host_data, sentinel_h2, 0.0f,
            "h 臂B(SKIP): h2 保持哨兵——d2 错命中未写 h2"));
        DEBUG_EXPECT_TRUE(expect_close(h1.host_data, e_h2, 1e-5f,
            "h 臂B(SKIP): h1 被 d2 错误覆盖为 in*3（错命中复现）"));
    } else {
        // 默认 / 反证臂A（FORCE+比对）：结果必须全部正确
        DEBUG_EXPECT_TRUE(expect_close(h1.host_data, e_h1, 1e-5f,
            "h 探针 d1 输出 (scale=2)（FORCE 下正确 ⇒ 比对拦下错命中）"));
        DEBUG_EXPECT_TRUE(expect_close(h2.host_data, e_h2, 1e-5f,
            "h 探针 d2 输出 (scale=3)"));
    }
}

// ==================== 主函数 ====================

int main(int argc, char** argv) {
    debug::install_default_assert_handler();
    auto config = debug::test::init(&argc, argv);

    // 解析命令行参数：--opengl（默认）/ --dx12
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--opengl") {
            g_preferred_backend = AI::network::gpu::gpu_backend_type::opengl;
            std::cout << "Force using OpenGL backend" << std::endl;
        } else if (arg == "--dx12") {
            g_preferred_backend = AI::network::gpu::gpu_backend_type::directx12;
            std::cout << "Force using DirectX12 backend" << std::endl;
        }
    }

    // 统一注册所有可用 RHI 后端
    int n = rhi::force_register_all();
    std::cout << "=== GL Command Batch Isolation Test ===" << std::endl;
    std::cout << "Registered " << n << " backend(s)" << std::endl;

    return debug::test::run_all_tests(config);
}
