// test_rhi_deferred_submit.cpp —— T2-A 批尾延迟等待 API（end_batch_submit_deferred / wait_deferred）
//
// 背景：批尾旧路径 end_batch_submit → consume_batch → submit_and_wait（GL=glFinish /
// DX12=wait_for_gpu 全量 fence 等待）没有「提交不等待」入口。T2-A 落地延迟等待基建 API：
// end_batch_submit_deferred（提交批但不阻塞 GPU）+ wait_deferred（阻塞至该提交完成，
// 并补齐推迟的批尾退役/描述符缓存账本），为 T5（批尾同步收窄）与 T13（亚批流水）铺路。
// 本轮不接线训练路径——验收只看 API 正确性与零回归，不看墙钟收益。
//
// 硬约束：只经 RHI 公共接口（compute_shader_dispatcher / context_factory / device）操作；
// 不 include rhi/opengl、rhi/directx12 内部头。
//
// 用例矩阵（GL/DX12 双后端各跑，见 main 参数 --opengl / --dx12）：
//   1. sync_vs_deferred_byte_identical：同一 3-dispatch 批负载分别走旧同步 end_batch_submit
//      与 deferred+wait 路径，输出缓冲逐字节一致（memcmp）+ CPU 期望值核对；
//      pending 状态在 deferred 提交后为真、wait 后为假。
//   2. deferred_submit_returns_before_wait：重负载批（burn 着色器），计时粗证
//      deferred 提交段耗时 < 同步端到端批尾耗时（提交不阻塞、wait 才等待）；
//      两路径输出逐字节一致。
//   3. edge_behaviors：错误/边界行为表——
//      a. 无批时新旧入口结果对齐（success=false）；
//      b. wait(0) / 伪造 token / 消费后重 wait → 明确失败不静默；
//      c. wait(已完成哨兵) 无待等项 → 成功（无事可等）；
//      d. 待等期间 begin_batch 被拒绝；wait 后恢复可开批。
//
// 用法: test_rhi_deferred_submit [--opengl | --dx12]   （默认 --opengl）

#include <debug/test.hpp>
#include "rhi/force_register_all.h"
#include "rhi/context.h"
#include "rhi/compute_shader.h"
#include "message/print.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// ==================== 全局状态 ====================

static rhi::backend_type g_preferred_backend = rhi::backend_type::opengl;

// scale 着色器（与 test_gl_command_batch 同构）：data_out[i] = data_in[i] * scale
static const char* SCALE_SHADER_GLSL = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer InBuf { float data_in[]; };
layout(std430, binding = 1) buffer OutBuf { float data_out[]; };
uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // scale 位模式
void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_0)) return;
    float s = uintBitsToFloat(uint(push_constant_1_1));
    data_out[idx] = data_in[idx] * s;
}
)";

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

// burn 着色器（计时负载）：每元素串行烧 iters 次乘加 —— 制造可测的 GPU 占用时间，
// 使「同步批尾等待」与「延迟提交立即返回」在计时上可区分
static const char* BURN_SHADER_GLSL = R"(
#version 430
layout(local_size_x = 256) in;
layout(std430, binding = 0) buffer InBuf { float data_in[]; };
layout(std430, binding = 1) buffer OutBuf { float data_out[]; };
uniform int push_constant_1_0; // element_count
uniform int push_constant_1_1; // burn iterations
void main() {
    uint idx = gl_GlobalInvocationID.x;
    if (idx >= uint(push_constant_1_0)) return;
    float v = data_in[idx];
    int it = push_constant_1_1;
    for (int i = 0; i < it; ++i) {
        v = v * 1.000001f + 0.000001f;
    }
    data_out[idx] = v;
}
)";

static const char* BURN_SHADER_HLSL = R"(
RWStructuredBuffer<float> data_in : register(u0);
RWStructuredBuffer<float> data_out : register(u1);

cbuffer BurnParams : register(b0) {
    uint element_count;
    uint burn_iters;
};

[numthreads(256, 1, 1)]
void main(uint3 DTid : SV_DispatchThreadID) {
    uint idx = DTid.x;
    if (idx >= element_count) return;
    float v = data_in[idx];
    for (uint i = 0; i < burn_iters; ++i) {
        v = v * 1.000001f + 0.000001f;
    }
    data_out[idx] = v;
}
)";

// 按后端选源码：DX12 直接喂 HLSL；其余（GL）走原生 GLSL（push_constant_1_N 命名约束）
static const char* pick_shader(const char* glsl, const char* hlsl) {
    if (g_preferred_backend == rhi::backend_type::directx12) return hlsl;
    return glsl;
}

// ==================== 辅助函数 ====================

// 调度一次 kernel：set_shader → create_and_bind_descriptor_set → bind ×2 → push → dispatch。
// 处于批次录制时仅录制（立即返回 success），与 test_gl_command_batch::run_scale 同构。
static bool run_kernel(rhi::compute_shader_dispatcher& d,
                       std::unique_ptr<rhi::buffer>& in,
                       std::unique_ptr<rhi::buffer>& out,
                       uint32_t count,
                       const std::vector<uint32_t>& push_constants,
                       const char* glsl, const char* hlsl,
                       uint32_t local_size,
                       const std::string& name) {
    rhi::compute_shader_config config;
    config.shader_source = pick_shader(glsl, hlsl);
    config.entry_point = "main";
    config.local_size_x = local_size;
    config.name = name;
    config.push_constants = push_constants;
    if (!d.set_shader(config)) {
        print(MES::_err, "[deferred] {} set_shader 失败", name);
        return false;
    }
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
        {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
    };
    if (!d.create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "[deferred] {} create_and_bind_descriptor_set 失败", name);
        return false;
    }
    d.bind_buffer(0, &in);
    d.bind_buffer(1, &out);
    d.set_push_constants(config.push_constants);
    auto dims = rhi::compute_dispatch_dims::from_global(count, local_size);
    auto r = d.dispatch(dims);
    if (!r.is_valid()) {
        print(MES::_err, "[deferred] {} dispatch 失败: {}", name, r.error_message);
        return false;
    }
    return true;
}

// scale 便捷封装（位模式与 test_gl_command_batch 一致）
static bool run_scale(rhi::compute_shader_dispatcher& d,
                      std::unique_ptr<rhi::buffer>& in,
                      std::unique_ptr<rhi::buffer>& out,
                      uint32_t count, float scale, const std::string& name) {
    uint32_t scale_bits = 0;
    std::memcpy(&scale_bits, &scale, sizeof(float));
    return run_kernel(d, in, out, count, {count, scale_bits},
                      SCALE_SHADER_GLSL, SCALE_SHADER_HLSL, 256, name);
}

static std::vector<float> make_input(size_t n, uint32_t seed) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = 0.5f * (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f);
    }
    return v;
}

static double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
}

// 逐字节比较两个 float 向量（题面要求「逐字节一致」，以 memcmp 判定；不一致时打印首差）
static bool byte_identical(const std::vector<float>& a, const std::vector<float>& b,
                           const std::string& label) {
    if (a.size() != b.size()) {
        print(MES::_err, "[deferred] {} 尺寸不匹配: {} vs {}", label, a.size(), b.size());
        return false;
    }
    if (std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0) return true;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) {
            print(MES::_err, "[deferred] {} 首个不一致 @idx={} a={} b={}",
                  label, i, a[i], b[i]);
            break;
        }
    }
    return false;
}

// ==================== 测试夹具 ====================

class deferred_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        gpu_ready_ = false;
        context_ = rhi::context_factory::create(g_preferred_backend);
        if (!context_) {
            print(MES::_war, "[deferred] 上下文创建失败（后端未注册？），用例将 SKIP");
            return;
        }
        if (!context_->initialize()) {
            print(MES::_war, "[deferred] 上下文初始化失败（无可用设备/GL 上下文），用例将 SKIP");
            context_.reset();
            return;
        }
        device_ = context_->get_device();
        if (!device_) {
            print(MES::_war, "[deferred] 获取 device 失败，用例将 SKIP");
            context_.reset();
            return;
        }
        dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!dispatcher_->initialize(device_)) {
            print(MES::_err, "[deferred] dispatcher 初始化失败");
            dispatcher_.reset();
            device_.reset();
            context_.reset();
            return;
        }
        gpu_ready_ = true;
    }

    void tear_down() override {
        // dispatcher 析构含 shutdown 兜底：未 wait 的延迟提交会先补等 GPU 再释放
        dispatcher_.reset();
        device_.reset();
        context_.reset();
    }

    std::shared_ptr<rhi::context> context_;
    std::shared_ptr<rhi::device> device_;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    bool gpu_ready_ = false;
};

// ==================== 1. 同步 vs 延迟：输出逐字节一致 ====================

DEBUG_TEST_F(deferred_fixture, sync_vs_deferred_byte_identical) {
    if (!gpu_ready_) return;  // 无 GPU 时 SKIP

    constexpr uint32_t N = 4096;
    auto in = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                             rhi::staging_direction::bidirectional);
    auto o1 = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                             rhi::staging_direction::bidirectional);
    auto o2 = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                             rhi::staging_direction::bidirectional);
    auto o3 = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                             rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(in && o1 && o2 && o3);
    if (!in || !o1 || !o2 || !o3) return;

    auto input = make_input(N, 1001);
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(in.get(), input.data(),
                                                    input.size() * sizeof(float)));
    // 输出预填哨兵（真实上机），防止「GPU 未写 → 陈旧值」被上一轮结果掩护成假绿
    const float sentinel = -777.0f;
    std::vector<float> sent(N, sentinel);
    for (auto* o : {o1.get(), o2.get(), o3.get()}) {
        DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(o, sent.data(),
                                                        sent.size() * sizeof(float)));
    }

    // ---- 路径 A：旧同步入口（基线）----
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(dispatcher_->is_batching());
    bool ok = run_scale(*dispatcher_, in, o1, N, 2.0f, "scale_a1")
           && run_scale(*dispatcher_, in, o2, N, 3.0f, "scale_a2")
           && run_scale(*dispatcher_, in, o3, N, 4.0f, "scale_a3");
    DEBUG_ASSERT_TRUE(ok);
    if (!ok) return;
    auto sync_r = dispatcher_->end_batch_submit();
    DEBUG_ASSERT_TRUE(sync_r.is_valid());
    DEBUG_ASSERT_TRUE(!dispatcher_->is_batching());
    if (!sync_r.is_valid()) return;

    std::vector<float> sync1(N), sync2(N), sync3(N);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(o1.get(), sync1.data(),
                                                        sync1.size() * sizeof(float)));
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(o2.get(), sync2.data(),
                                                        sync2.size() * sizeof(float)));
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(o3.get(), sync3.data(),
                                                        sync3.size() * sizeof(float)));
    // CPU 期望核对（防两路径一起错）
    std::vector<float> e1(N), e2(N), e3(N);
    for (uint32_t i = 0; i < N; ++i) {
        e1[i] = input[i] * 2.0f;
        e2[i] = input[i] * 3.0f;
        e3[i] = input[i] * 4.0f;
    }
    auto expect_close = [](const std::vector<float>& got, const std::vector<float>& exp,
                           const char* tag) {
        for (size_t i = 0; i < got.size(); ++i) {
            if (std::fabs(got[i] - exp[i]) > 1e-5f) {
                print(MES::_err, "[deferred] {} CPU 期望不匹配 @idx={} got={} exp={}",
                      tag, i, got[i], exp[i]);
                return false;
            }
        }
        return true;
    };
    DEBUG_ASSERT_TRUE(expect_close(sync1, e1, "sync o1"));
    DEBUG_ASSERT_TRUE(expect_close(sync2, e2, "sync o2"));
    DEBUG_ASSERT_TRUE(expect_close(sync3, e3, "sync o3"));

    // ---- 路径 B：deferred + wait（输出重置哨兵后重跑同一负载）----
    for (auto* o : {o1.get(), o2.get(), o3.get()}) {
        DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(o, sent.data(),
                                                        sent.size() * sizeof(float)));
    }
    dispatcher_->begin_batch();
    ok = run_scale(*dispatcher_, in, o1, N, 2.0f, "scale_b1")
      && run_scale(*dispatcher_, in, o2, N, 3.0f, "scale_b2")
      && run_scale(*dispatcher_, in, o3, N, 4.0f, "scale_b3");
    DEBUG_ASSERT_TRUE(ok);
    if (!ok) return;

    auto def_r = dispatcher_->end_batch_submit_deferred();
    DEBUG_ASSERT_TRUE(def_r.result.is_valid());
    // token 契约：成功批必须给出非 0 句柄（真 fence/GLsync 或 completed 兜底哨兵）
    DEBUG_ASSERT_TRUE(def_r.token != rhi::k_deferred_invalid_token);
    DEBUG_ASSERT_TRUE(!dispatcher_->is_batching());
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());  // 提交后、wait 前：待等项在册
    if (!def_r.result.is_valid()) return;

    auto wait_r = dispatcher_->wait_deferred(def_r.token);
    DEBUG_ASSERT_TRUE(wait_r.is_valid());
    DEBUG_ASSERT_TRUE(!dispatcher_->is_deferred_pending());  // wait 后：待等项消费
    if (!wait_r.is_valid()) return;

    std::vector<float> def1(N), def2(N), def3(N);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(o1.get(), def1.data(),
                                                        def1.size() * sizeof(float)));
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(o2.get(), def2.data(),
                                                        def2.size() * sizeof(float)));
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(o3.get(), def3.data(),
                                                        def3.size() * sizeof(float)));

    DEBUG_ASSERT_TRUE(byte_identical(sync1, def1, "o1 sync vs deferred"));
    DEBUG_ASSERT_TRUE(byte_identical(sync2, def2, "o2 sync vs deferred"));
    DEBUG_ASSERT_TRUE(byte_identical(sync3, def3, "o3 sync vs deferred"));
    DEBUG_ASSERT_TRUE(expect_close(def1, e1, "deferred o1"));
    DEBUG_ASSERT_TRUE(expect_close(def2, e2, "deferred o2"));
    DEBUG_ASSERT_TRUE(expect_close(def3, e3, "deferred o3"));
}

// ==================== 2. 计时粗证：提交段不阻塞，wait 才阻塞 ====================
//
// 负载：N=2,000,000 × 每元素 50,000 次串行乘加 ≈ 2×10^11 FLOP —— 在任意在役 GPU 上
// 都远超一次函数调用耗时（同步批尾须等完，延迟提交只付入队成本），同时为弱卡留足
// 5s fence/ClientWait 超时余量。先跑一次小 burn 预热（着色器编译/描述符缓存不进
// 计时），再分别计时同步与延迟两轮。

DEBUG_TEST_F(deferred_fixture, deferred_submit_returns_before_wait) {
    if (!gpu_ready_) return;

    constexpr uint32_t N = 2000000u;
    constexpr uint32_t ITERS = 50000u;
    auto in = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                             rhi::staging_direction::bidirectional);
    auto out_sync = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                                   rhi::staging_direction::bidirectional);
    auto out_def = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                                  rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(in && out_sync && out_def);
    if (!in || !out_sync || !out_def) return;

    auto input = make_input(N, 4001);
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(in.get(), input.data(),
                                                    input.size() * sizeof(float)));
    std::vector<float> sent(N, -888.0f);
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(out_sync.get(), sent.data(),
                                                    sent.size() * sizeof(float)));
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(out_def.get(), sent.data(),
                                                    sent.size() * sizeof(float)));

    auto run_burn = [&](std::unique_ptr<rhi::buffer>& out, const std::string& name) {
        return run_kernel(*dispatcher_, in, out, N, {N, ITERS},
                          BURN_SHADER_GLSL, BURN_SHADER_HLSL, 256, name);
    };

    // 预热：小批量同名 shader（编译 + 缓存建立，不计入同步基线）
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(run_kernel(*dispatcher_, in, out_sync, 4096, {4096u, 8u},
                                 BURN_SHADER_GLSL, BURN_SHADER_HLSL, 256, "burn_warm"));
    auto warm_r = dispatcher_->end_batch_submit();
    DEBUG_ASSERT_TRUE(warm_r.is_valid());
    if (!warm_r.is_valid()) return;

    // ---- 同步基线计时（端到端批尾：consume + submit_and_wait）----
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(run_burn(out_sync, "burn_sync"));
    auto t0 = std::chrono::steady_clock::now();
    auto sync_r = dispatcher_->end_batch_submit();
    const double sync_ms = ms_since(t0);
    DEBUG_ASSERT_TRUE(sync_r.is_valid());
    if (!sync_r.is_valid()) return;
    std::vector<float> sync_out(N);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(out_sync.get(), sync_out.data(),
                                                        sync_out.size() * sizeof(float)));

    // ---- 延迟路径计时：t_submit = end_batch_submit_deferred 段；t_wait = wait 段 ----
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(run_burn(out_def, "burn_deferred"));
    auto t1 = std::chrono::steady_clock::now();
    auto def_r = dispatcher_->end_batch_submit_deferred();
    const double submit_ms = ms_since(t1);
    DEBUG_ASSERT_TRUE(def_r.result.is_valid());
    DEBUG_ASSERT_TRUE(def_r.token != rhi::k_deferred_invalid_token);
    // 结构证据：提交返回后待等项在册（GPU 工作未被等待即已登记）
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());
    if (!def_r.result.is_valid()) return;

    auto t2 = std::chrono::steady_clock::now();
    auto wait_r = dispatcher_->wait_deferred(def_r.token);
    const double wait_ms = ms_since(t2);
    DEBUG_ASSERT_TRUE(wait_r.is_valid());
    DEBUG_ASSERT_TRUE(!dispatcher_->is_deferred_pending());
    if (!wait_r.is_valid()) return;

    std::vector<float> def_out(N);
    DEBUG_ASSERT_TRUE(device_->download_buffer_from_gpu(out_def.get(), def_out.data(),
                                                        def_out.size() * sizeof(float)));

    // 计时粗证：延迟提交段必须明显短于同步端到端批尾（提交不阻塞；负载保证 sync 段
    // ≫ 入队成本，期望比值 10×+，这里只要求严格小于）
    print(MES::_inf, "[deferred] 计时: sync_batch={:.3f}ms, deferred_submit={:.3f}ms, wait={:.3f}ms",
          sync_ms, submit_ms, wait_ms);
    DEBUG_ASSERT_TRUE(submit_ms < sync_ms);
    // wait 段应承担主要 GPU 时间：不作硬断言（GPU 在提交与 wait 之间可能已跑完），
    // 仅打印供人工核对；输出一致性才是硬断言
    DEBUG_ASSERT_TRUE(byte_identical(sync_out, def_out, "burn sync vs deferred"));
}

// ==================== 3. 错误 / 边界行为表 ====================

DEBUG_TEST_F(deferred_fixture, edge_behaviors) {
    if (!gpu_ready_) return;

    // a. 无激活批：新旧入口结果对齐（均为 success=false、不产生可 wait 的真句柄）
    auto old_r = dispatcher_->end_batch_submit();
    DEBUG_ASSERT_TRUE(!old_r.is_valid());
    auto def_r = dispatcher_->end_batch_submit_deferred();
    DEBUG_ASSERT_TRUE(!def_r.result.is_valid());
    DEBUG_ASSERT_TRUE(def_r.token == rhi::k_deferred_invalid_token);
    // wait(0) → 明确失败（不静默）
    auto w0 = dispatcher_->wait_deferred(rhi::k_deferred_invalid_token);
    DEBUG_ASSERT_TRUE(!w0.is_valid());
    DEBUG_ASSERT_TRUE(!w0.error_message.empty());

    // 准备一个真实延迟提交（覆盖 b/c/d 三条）
    constexpr uint32_t N = 1024;
    auto in = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                             rhi::staging_direction::bidirectional);
    auto out = device_->create_staging_buffer(N * sizeof(float), rhi::buffer_type::storage,
                                              rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(in && out);
    if (!in || !out) return;
    auto input = make_input(N, 9001);
    DEBUG_ASSERT_TRUE(device_->upload_buffer_to_gpu(in.get(), input.data(),
                                                    input.size() * sizeof(float)));

    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(run_scale(*dispatcher_, in, out, N, 2.0f, "scale_edge"));
    auto d2 = dispatcher_->end_batch_submit_deferred();
    DEBUG_ASSERT_TRUE(d2.result.is_valid());
    DEBUG_ASSERT_TRUE(d2.token != rhi::k_deferred_invalid_token);
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());
    if (!d2.result.is_valid()) return;

    // d. 待等期间 begin_batch 被拒绝（批模式安全规则：先 wait 再开新批）
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(!dispatcher_->is_batching());

    // b. 伪造 token（与待等项不匹配）→ 明确失败
    auto wfake = dispatcher_->wait_deferred(d2.token ^ 0x5A5A5A5Aull);
    DEBUG_ASSERT_TRUE(!wfake.is_valid());
    DEBUG_ASSERT_TRUE(!wfake.error_message.empty());
    DEBUG_ASSERT_TRUE(dispatcher_->is_deferred_pending());  // 伪 wait 不影响在册待等项

    // 正常 wait 消费待等项
    auto wok = dispatcher_->wait_deferred(d2.token);
    DEBUG_ASSERT_TRUE(wok.is_valid());
    DEBUG_ASSERT_TRUE(!dispatcher_->is_deferred_pending());

    // b.（续）消费后重 wait 同一 token → 一次性句柄，明确失败
    auto wagain = dispatcher_->wait_deferred(d2.token);
    DEBUG_ASSERT_TRUE(!wagain.is_valid());
    DEBUG_ASSERT_TRUE(!wagain.error_message.empty());

    // c. 已完成哨兵、无待等项 → 成功（无事可等；覆盖空批/同步兜底路径的 wait 契约）
    auto wdone = dispatcher_->wait_deferred(rhi::k_deferred_completed_token);
    DEBUG_ASSERT_TRUE(wdone.is_valid());

    // d.（续）wait 之后恢复可开批 + 空批正常结束（状态机复位）
    dispatcher_->begin_batch();
    DEBUG_ASSERT_TRUE(dispatcher_->is_batching());
    auto end_empty = dispatcher_->end_batch_submit();
    DEBUG_ASSERT_TRUE(end_empty.is_valid());
    DEBUG_ASSERT_TRUE(!dispatcher_->is_batching());
}

// ==================== 主函数 ====================

int main(int argc, char** argv) {
    debug::install_default_assert_handler();
    auto config = debug::test::init(&argc, argv);

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--opengl") {
            g_preferred_backend = rhi::backend_type::opengl;
            std::cout << "Force using OpenGL backend" << std::endl;
        } else if (arg == "--dx12") {
            g_preferred_backend = rhi::backend_type::directx12;
            std::cout << "Force using DirectX12 backend" << std::endl;
        }
    }

    // 统一注册所有可用 RHI 后端（符号面补链口径：本目标已链全部已构建后端）
    int n = rhi::force_register_all();
    std::cout << "=== RHI Deferred Submit Test (T2-A) ===" << std::endl;
    std::cout << "Registered " << n << " backend(s)" << std::endl;

    return debug::test::run_all_tests(config);
}
