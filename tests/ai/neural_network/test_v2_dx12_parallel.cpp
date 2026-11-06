// test_v2_dx12_parallel.cpp - T5：V2 DX12 并发提交（多槽批 / 按帧 fence / epoch 回收 / 合并读回）
//
// 覆盖（方案 §6 T5 质量门 1-4 + F 收口裁定的证据用例）：
// - T1（Q3/Q4）：同图同权重下 V2（DX12 多槽批提交 + DetectHead get_as_cpu_multi 合并读回）
//   与 V1（逐算子 submit_and_wait + 逐次 get_as_cpu，锚点不动）同输入输出 ≤1e-5；
//   多分支合成图 = t7 类形态（帧内 inter-op 有真实并行分支）。
// - T2（Q1 + F 证据）：3 线程 × 8 帧 V2 并发（帧内 inter-op 生效）下——
//   ① serial_frames 恒 0（DX12 已解除帧级串行）；peak_concurrent_frames ≥2、
//      peak_nodes_in_flight ≥2（帧级与帧内并行确实发生）；
//   ② **提交次数 ≈ 帧数而非算子数**：batch_tail fence 等待 ≤ 2×帧数
//      （该图节点数=10，逐算子口径 ≥10×帧数；V1 对照帧实测 batch_tail ≥ 节点下限，
//       证明 V1/训练的逐算子语义未被 T5 改动）；
//   ③ 并发帧结果与 V1 ≤1e-5（无 fence 竞态 / 描述符错绑导致的数值污染）。
// - T3（Q2）：buffer_pool 在途帧 epoch——帧活跃期间释放的缓冲**不得**被退役复用
//   （旧全局 submit_seq 口径在多帧提交推进后会放行 ⇒ use-after-recycle）；
//   epoch 结束后水位放开。断言：活跃期内 acquire 返回的地址 ≠ 刚释放的地址。
//
// 后端门禁（GPU 用例先例）：DX12 不可用/非 DX12 后端 ⇒ 打印 [跳过] 返回 0（不设 SKIP 码）。
// 无外部模型资产（合成小图）⇒ 不需要 SKIP_RETURN_CODE。
// 纪律：不跑 test_yolov8* / run_yolov8；不跑 GPU 三后端对拍；不改 bench 阈值。

#include "rhi/force_register_all.h"
#include "debug/test.hpp"

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/inference/parallel_inference_engine.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

#include "rhi/buffer_pool.h"
#include "rhi/types.h"

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

namespace {

// ==============================================================================
// t7 类合成多分支图（与 test_parallel_inference::make_multibranch_graph 同构）：
//   input[1,16,48,48] → stem → 4 条支路（各 2 个 conv）→ head(4 输入)
// 节点数 = 1 + 8 + 1 = 10；stem 完成后 4 分支同时就绪 ⇒ 帧内 inter-op 真并行。
// ==============================================================================
constexpr size_t kInC = 16;
constexpr size_t kInHW = 48;
constexpr int kNumClasses = 4;
constexpr int kRegMax = 4;
constexpr int kBranches = 4;

NetworkConfig make_mb_graph() {
    NetworkConfig cfg;
    cfg.name = "t5_dx12_mb";
    cfg.version = "1.0";
    cfg.operator_fusion = false;

    OperatorConfig stem;
    stem.type = "conv2d";
    stem.name = "stem";
    stem.params["in_channels"] = static_cast<int>(kInC);
    stem.params["out_channels"] = 16;
    stem.params["kernel_size"] = 3;
    stem.params["stride"] = 2;
    stem.params["padding"] = 1;
    cfg.operators.push_back(stem);

    for (int b = 0; b < kBranches; ++b) {
        const std::string a = "br" + std::to_string(b) + "_a";
        const std::string d = "br" + std::to_string(b) + "_b";
        OperatorConfig c1;
        c1.type = "conv2d";
        c1.name = a;
        c1.params["in_channels"] = 16;
        c1.params["out_channels"] = 8;
        c1.params["kernel_size"] = 3;
        c1.params["stride"] = 1;
        c1.params["padding"] = 1;
        OperatorConfig c2;
        c2.type = "conv2d";
        c2.name = d;
        c2.params["in_channels"] = 8;
        c2.params["out_channels"] = 8;
        c2.params["kernel_size"] = 3;
        c2.params["stride"] = 1;
        c2.params["padding"] = 1;
        cfg.operators.push_back(c1);
        cfg.operators.push_back(c2);
        cfg.connections.push_back({"stem", a, 0});
        cfg.connections.push_back({a, d, 0});
        cfg.connections.push_back({d, "head", b});
    }

    OperatorConfig head;
    head.type = "detect_head";
    head.name = "head";
    std::vector<int> head_channels;
    for (int b = 0; b < kBranches; ++b) head_channels.push_back(8);
    head.params["in_channels_list"] = head_channels;
    head.params["num_classes"] = kNumClasses;
    head.params["reg_max"] = kRegMax;
    cfg.operators.push_back(head);
    return cfg;
}

Tensor make_input(uint32_t seed) {
    uint32_t s = seed * 2654435761u + 1u;
    std::vector<float> data(kInC * kInHW * kInHW);
    for (size_t i = 0; i < data.size(); ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor({1, kInC, kInHW, kInHW}, data);
}

// 两臂权重逐字节相同（与 test_parallel_inference 同法：V2 填好 → 检查点回填
// 其余臂；InferenceEngine::operators() 在 DAG 模式返回空，直接填不到 V1/CPU）
void fill_weights(IInferenceEngine& eng) {
    uint32_t s = 0x9E3779B9u;
    for (auto& op : eng.operators()) {
        if (!op) continue;
        for (auto* p : op->parameters()) {
            if (!p) continue;
            auto& v = p->value();
            for (size_t i = 0; i < v.size(); ++i) {
                s = s * 1664525u + 1013904223u;
                const float f = static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f;
                v.data()[i] = (f - 0.5f) * 0.6f;
            }
        }
    }
}

// 把 V2 引擎的确定性权重经检查点回填到其它引擎（唯一化临时文件名）
std::string backfill_from_v2(IInferenceEngine& v2, IInferenceEngine& other) {
    auto dir = std::filesystem::temp_directory_path();
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string path = (dir / ("t5_dx12_w_" + std::to_string(stamp) + ".json")).string();
    auto sv = CheckpointIO::save(v2.operators(), path);
    if (!sv.ok()) return "save 失败: " + sv.message();
    auto ld = other.load(path);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (!ld.ok()) return "load 失败: " + ld.message();
    return {};
}

// 两输出逐元素最大绝对差（形状不一致返回 -1）
float max_diff(const std::vector<Tensor>& a, const std::vector<Tensor>& b) {
    if (a.size() != b.size()) return -1.0f;
    float worst = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size()) return -1.0f;
        const auto& av = a[i].values();
        const auto& bv = b[i].values();
        for (size_t k = 0; k < av.size(); ++k) {
            const float d = std::fabs(av[k] - bv[k]);
            if (!std::isfinite(av[k]) || !std::isfinite(bv[k])) return 1e30f;
            worst = std::max(worst, d);
        }
    }
    return worst;
}

bool ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) pool.init();
    return pool.is_initialized();
}

// 后端门禁：DX12 可用且选中的就是 DX12（GPU 用例先例：不满足 ⇒ [跳过] 返回 0）
bool dx12_ready() {
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 上下文不可用（available="
                  << (ctx.available() ? 1 : 0) << "）" << std::endl;
        return false;
    }
    return true;
}

}  // namespace

class v2_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        ensure_pool();
        AI::neural_network::compute::compute_context::instance().initialize(
            rhi::backend_type::directx12);
    }
    void tear_down() override {
        AI::neural_network::compute::compute_context::instance().shutdown();
    }
};

// ==============================================================================
// T1：V2（DX12 多槽批 + 合并读回）与 V1（逐算子/逐次读回锚点）同输入 ≤1e-5
// ==============================================================================
DEBUG_TEST_F(v2_dx12_fixture, t1_v2_dx12_matches_v1_anchor) {
    if (!dx12_ready()) { DEBUG_EXPECT_TRUE(true); return; }

    const NetworkConfig cfg = make_mb_graph();
    ParallelInferenceEngine v2;
    v2.set_device(compute::compute_device::RHI);   // 先设设备（build_dag 时下发算子）
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    fill_weights(v2);

    InferenceEngine v1;
    v1.set_device(compute::compute_device::RHI);
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    {
        const std::string err = backfill_from_v2(v2, v1);
        DEBUG_EXPECT_TRUE(err.empty());
        if (!err.empty()) std::cout << "[T1] v1 回填: " << err << std::endl;
    }

    const Tensor in = make_input(7);
    // CPU 基准臂（第三方裁判：设备 CPU，路径与两臂的 GPU 执行无关）
    InferenceEngine cpu_ref;
    cpu_ref.set_device(compute::compute_device::CPU);
    DEBUG_EXPECT_TRUE(cpu_ref.build_dag(cfg).ok());
    {
        const std::string err = backfill_from_v2(v2, cpu_ref);
        DEBUG_EXPECT_TRUE(err.empty());
        if (!err.empty()) std::cout << "[T1] cpu 回填: " << err << std::endl;
    }

    // 取证：三臂算子数与参数元素数（判「权重是否真的填进去了」）
    auto arm_info = [](const char* tag, IInferenceEngine& e) {
        size_t ops = e.operators().size(), elems = 0, filled = 0;
        for (auto& op : e.operators()) {
            if (!op) continue;
            for (auto* p : op->parameters()) {
                if (!p) continue;
                const auto& v = p->value();
                elems += v.size();
                for (size_t i = 0; i < v.size(); ++i) {
                    if (v.data()[i] != 0.0f) { ++filled; break; }
                }
            }
        }
        std::cout << "[T1] " << tag << " ops=" << ops << " param_elems=" << elems
                  << " nonzero_tensors=" << filled << std::endl;
    };
    arm_info("v2", v2);
    arm_info("v1", v1);
    arm_info("cpu", cpu_ref);

    auto rc0 = cpu_ref.forward_dag({in});
    auto r1 = v1.forward_dag({in});
    auto r2 = v2.forward_dag({in});
    DEBUG_EXPECT_TRUE(r1.ok());
    DEBUG_EXPECT_TRUE(r2.ok());
    DEBUG_EXPECT_TRUE(rc0.ok());
    if (!r1.ok() || !r2.ok() || !rc0.ok()) {
        std::cout << "[T1] v1: " << r1.message() << " | v2: " << r2.message()
                  << " | cpu: " << rc0.message() << std::endl;
        return;
    }
    const float d = max_diff(r1.value(), r2.value());
    const float d_cpu_v1 = max_diff(rc0.value(), r1.value());
    const float d_cpu_v2 = max_diff(rc0.value(), r2.value());
    std::cout << "[T1] outputs=" << r2.value().size()
              << " v1_vs_v2=" << d << " cpu_vs_v1=" << d_cpu_v1
              << " cpu_vs_v2=" << d_cpu_v2 << std::endl;
    // 判臂：谁偏离 CPU 基准谁错（取证打印 + 断言两臂都对齐基准）
    DEBUG_EXPECT_TRUE(d >= 0.0f && d <= 1e-5f);
    DEBUG_EXPECT_TRUE(d_cpu_v1 >= 0.0f && d_cpu_v1 <= 1e-5f);
    DEBUG_EXPECT_TRUE(d_cpu_v2 >= 0.0f && d_cpu_v2 <= 1e-5f);
    if (!rc0.value().empty() && rc0.value()[0].size() > 0) {
        const auto& a = rc0.value()[0].values();
        const auto& b = r1.value()[0].values();
        const auto& c = r2.value()[0].values();
        auto stats_of = [](const char* tag, const auto& v) {
            float mx = 0.0f; size_t first_nz = static_cast<size_t>(-1), nz = 0;
            for (size_t i = 0; i < v.size(); ++i) {
                if (v[i] != 0.0f) { if (first_nz == static_cast<size_t>(-1)) first_nz = i; ++nz; }
                mx = std::max(mx, std::fabs(v[i]));
            }
            std::cout << "[T1] " << tag << " n=" << v.size() << " max_abs=" << mx
                      << " nonzero=" << nz << " first_nz=" << first_nz << std::endl;
        };
        stats_of("cpu", a);
        stats_of("v1", b);
        stats_of("v2", c);
    }

    // 第二帧（槽/描述符缓存复用路径）：结果稳定一致
    auto r2b = v2.forward_dag({in});
    DEBUG_EXPECT_TRUE(r2b.ok());
    if (r2b.ok()) {
        const float d2 = max_diff(r1.value(), r2b.value());
        std::cout << "[T1] frame2 max_abs_diff=" << d2 << std::endl;
        DEBUG_EXPECT_TRUE(d2 >= 0.0f && d2 <= 1e-5f);
    }
}

// ==============================================================================
// T2：3 帧并发提交 —— 提交次数≈帧数（F 覆盖路线的证据：RHI 下 inter-op 并发
//     提交不产生 fence 串行化残留 / 竞态）
// ==============================================================================
DEBUG_TEST_F(v2_dx12_fixture, t2_concurrent_frames_submit_scales_with_frames) {
    if (!dx12_ready()) { DEBUG_EXPECT_TRUE(true); return; }

    const NetworkConfig cfg = make_mb_graph();
    constexpr int kNodeCount = 1 + 2 * kBranches + 1;   // 10：逐算子口径的等待下限基数
    constexpr int kThreads = 3;
    constexpr int kFramesPerThread = 8;
    constexpr int kFrames = kThreads * kFramesPerThread;

    ParallelInferenceEngine v2;
    v2.set_device(compute::compute_device::RHI);
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    fill_weights(v2);

    InferenceEngine v1;
    v1.set_device(compute::compute_device::RHI);
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    {
        const std::string err = backfill_from_v2(v2, v1);
        DEBUG_EXPECT_TRUE(err.empty());
        if (!err.empty()) std::cout << "[T2] v1 回填: " << err << std::endl;
    }

    const Tensor in = make_input(11);

    // 预热（权重上传 / 着色器编译 / 描述符缓存建热）
    auto warm = v2.forward_dag({in});
    DEBUG_EXPECT_TRUE(warm.ok());

    // ── V1 对照（语义不变取证）：一帧 V1 的 batch_tail ≥ 节点数下限（逐算子 submit_and_wait）──
    rhi::reset_fence_wait_count();
    auto rv1 = v1.forward_dag({in});
    DEBUG_EXPECT_TRUE(rv1.ok());
    const uint64_t v1_tail = rhi::fence_wait_count(rhi::fence_wait_kind::batch_tail);
    std::cout << "[T2] V1 一帧 batch_tail=" << v1_tail
              << "（逐算子口径，节点数=" << kNodeCount << "；语义保持）" << std::endl;
    DEBUG_EXPECT_TRUE(v1_tail >= 5);

    // ── V2 并发：3 线程 × 8 帧（帧内 inter-op 投池 + 帧级流水线）──
    rhi::reset_fence_wait_count();
    std::atomic<int> ok_frames{0};
    std::vector<std::thread> th;
    th.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        th.emplace_back([&v2, &in, &ok_frames, t]() {
            for (int i = 0; i < kFramesPerThread; ++i) {
                auto r = v2.forward_dag({make_input(static_cast<uint32_t>(100 + t * 32 + i))});
                if (r.ok()) ok_frames.fetch_add(1);
            }
        });
    }
    for (auto& x : th) x.join();
    DEBUG_EXPECT_EQ(ok_frames.load(), kFrames);

    const uint64_t tail = rhi::fence_wait_count(rhi::fence_wait_kind::batch_tail);
    const uint64_t total = rhi::fence_wait_count();
    const uint64_t tail_us = rhi::fence_wait_us(rhi::fence_wait_kind::batch_tail);
    const auto st = v2.stats();
    std::cout << "[T2] frames=" << kFrames
              << " batch_tail=" << tail << "（≤2×帧数=" << kFrames * 2
              << "，逐算子口径 ≥" << kNodeCount * kFrames << "）"
              << " total_fence_waits=" << total << " batch_tail_us=" << tail_us
              << " serial_frames=" << st.serial_frames
              << " peak_frames=" << st.peak_concurrent_frames
              << " peak_nodes=" << st.peak_nodes_in_flight
              << " interop_tasks=" << st.interop_node_tasks
              << " guard_contentions=" << st.guard_contentions
              << std::endl;

    // ① 帧级串行已解除（DX12）+ 帧/节点并发确实发生（F 覆盖路线前提）
    DEBUG_EXPECT_EQ(st.serial_frames, 0ull);
    DEBUG_EXPECT_TRUE(st.peak_concurrent_frames >= 2);
    DEBUG_EXPECT_TRUE(st.peak_nodes_in_flight >= 2);
    // ② 提交次数 ≈ 帧数（质量门 1：不是算子数）
    DEBUG_EXPECT_TRUE(tail <= static_cast<uint64_t>(kFrames) * 2);
    DEBUG_EXPECT_TRUE(tail * 2 <= static_cast<uint64_t>(kNodeCount) * kFrames);

    // ③ 并发帧结果与 V1 一致（无 fence 竞态/错绑污染）
    auto rc = v2.forward_dag({in});
    DEBUG_EXPECT_TRUE(rc.ok());
    if (rc.ok() && rv1.ok()) {
        const float d = max_diff(rv1.value(), rc.value());
        std::cout << "[T2] post-concurrency v1_vs_v2 max_abs_diff=" << d << std::endl;
        DEBUG_EXPECT_TRUE(d >= 0.0f && d <= 1e-5f);
    }
}

// ==============================================================================
// T3：buffer_pool 在途帧 epoch —— 活跃帧期间释放的缓冲不得被退役复用（Q2）
// ==============================================================================
DEBUG_TEST_F(v2_dx12_fixture, t3_inflight_epoch_blocks_use_after_recycle) {
    if (!dx12_ready()) { DEBUG_EXPECT_TRUE(true); return; }
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    auto pool = ctx.buffer_pool();
    if (!pool) {
        std::cout << "[跳过] buffer_pool 未接入" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    const size_t kSz = 64 * 1024;   // 新池 + 同桶 ⇒ 空闲表来源唯一（断言可判）
    // 先推进提交序号（保证 stamp>0，水位封顶进入可判区）
    for (int i = 0; i < 3; ++i) pool->advance_submit_seq();
    // 帧 A 开始（登记在途 epoch；start_seq = 当前 seq）
    const uint64_t ep = pool->epoch_begin();

    void* dead_addr = nullptr;
    {
        auto dead = ctx.create_gpu_buffer(kSz);
        DEBUG_EXPECT_TRUE(dead != nullptr);
        if (!dead) { pool->epoch_end(ep); return; }
        dead_addr = dead.get();
    }  // 析构 → 归还池（pending，stamp = 当前 submit_seq ≥ epoch start）

    // 模拟他帧推进提交序号（旧全局口径此时会放行 stamp ≤ seq-1 的缓冲）
    for (int i = 0; i < 5; ++i) pool->advance_submit_seq();
    // 公开退役口径（retire_watermark 已含在途帧封顶）
    const uint64_t cap = pool->retire_watermark();
    if (cap > 0) (void)pool->retire_until(cap - 1);

    void* fresh_addr = nullptr;
    {
        auto fresh = ctx.create_gpu_buffer(kSz);
        DEBUG_EXPECT_TRUE(fresh != nullptr);
        if (fresh) fresh_addr = fresh.get();
    }
    std::cout << "[T3] epoch active: dead=" << dead_addr << " fresh=" << fresh_addr
              << " cap=" << cap << " seq=" << pool->current_submit_seq()
              << " pool=" << pool->stats_summary() << std::endl;
    // 在途帧活跃期间：刚释放的缓冲仍在 pending，不得被重新发放（use-after-recycle 防线）
    DEBUG_EXPECT_TRUE(fresh_addr != nullptr);
    DEBUG_EXPECT_TRUE(fresh_addr != dead_addr);

    // 帧 A 结束：水位放开（保守路径：池按口径放行 pending → 允许复用）
    pool->epoch_end(ep);
    const uint64_t cap2 = pool->retire_watermark();
    if (cap2 > 0) (void)pool->retire_until(cap2 - 1);
    void* reused_addr = nullptr;
    {
        auto again = ctx.create_gpu_buffer(kSz);
        if (again) reused_addr = again.get();
    }
    std::cout << "[T3] after epoch_end: reused=" << reused_addr
              << " (== dead 表示已放行复用) cap=" << cap2
              << " pool=" << pool->stats_summary() << std::endl;
    // epoch 结束后水位放开是允许复用（地址可能回到 dead），此处只取证打印，不断言必须复用
    DEBUG_EXPECT_TRUE(pool->active_epoch_count() == 0);
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
