// test_parallel_inference.cpp - V2 并行推理引擎（ParallelInferenceEngine）对拍与结构测试
//
// 覆盖内容（方案 C3 / C5 + T4a 第 2 子轮）：
// - **C3 对拍**：同一份 NetworkConfig + 同一份权重，V1 与 V2 同输入下
//   原始输出逐元素差 ≤1e-5、检测框集合（类别 + 框数 + 坐标）一致；
//   覆盖多个随机种子 × 多帧连续 predict × 多次重复。
// - **C5 结构断言**：单引擎内只有**一套**算子对象、参数张量总数与元素总数恒定，
//   并发多帧前后算子指针集合不变（无按帧复制算子/权重）。
//   （峰值内存增量无法在进程内可靠测量——分配器缓存/工作集噪声远大于 12MB 权重，
//     故这里改用可判定且不会被噪声误判的结构断言，口径见手册 §6。）
// - **帧内 inter-op**：并发多帧时引擎内节点重叠执行（peak_nodes_in_flight ≥ 2），
//   V2 的 supports_concurrent_predict()==true 时 AsyncParallelEngine 不再把并发压到 1
//   （V1 同路径的 peak_concurrent 恒 1，作对照）。
// - **显式退化**：关掉 inter-op 时逐帧计入 interop_degraded_frames，且驱动线程内联执行
//   使算子内 GEMM 并行真正生效（core::intraop_gemm_stats().parallel_calls > 0）。
// - **intra-op 接线算术一致性**：core::gemm() 在提示生效时走行块并行，输出与单线程
//   **逐位一致**（这是 C3 ≤1e-5 能成立的实现依据）。
// - **多分支 DAG 并发压力**（修复轮 v2-core-race-fix）：同一帧内多个节点并行 + 多帧
//   同时在飞，断言不出错、不死锁、结果与单线程基线一致（覆盖「帧内并发写同一帧
//   TensorRouter」这条此前无锁的数据竞争路径）。
//
// 设计约束：全部用合成确定性小图（无外部模型资产、不碰 GPU、无相机），
// 图内自带 fan-out 分支以产生真实 inter-op；权重通过检查点从 V2 回填 V1，
// 保证两臂权重逐字节相同。

#include "debug/test.hpp"

#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/inference/parallel_inference_engine.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/inference/async_parallel_engine.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/gemm.h"
// T4c：决策器（feed_work_sample / feed_speedup_sample / reset_intraop_sched_stats）
// 与块执行器观测面（get_intraop_op_stats）
#include "AI/neural_network/core/intraop_parallel.h"
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/versioning/checkpoint_io.h"

#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

// ==============================================================================
// 合成确定性小图（无外部资产）
//
//   input[1,16,48,48]
//     └─ conv_a(16→16, k3 s2 p1) → [1,16,24,24]
//          ├─ conv_b(16→32, k3 s1 p1) → [1,32,24,24]  ─┐  （fan-out：conv_b/conv_c
//          └─ conv_c(16→64, k3 s2 p1) → [1,64,12,12]  ─┤   两个节点同时就绪 ⇒ 帧内
//                                     detect_head ←────┘   inter-op 有真实并行分支）
//
// 两尺度 detect_head：in_channels_list={32,64}、num_classes=4、reg_max=4；
// 扁平输出 = (4+16)*24*24 + (4+16)*12*12 = 14400 个 float。
// ==============================================================================

namespace {

constexpr size_t kInputChannels = 16;
constexpr size_t kInputH = 48;
constexpr size_t kInputW = 48;
constexpr int kNumClasses = 4;
constexpr int kRegMax = 4;

NetworkConfig make_detect_graph() {
    NetworkConfig cfg;
    cfg.name = "v2_parity_graph";
    cfg.version = "1.0";
    // 关闭自动融合：本图无 bn/silu，保持算子集合与配置一一对应（结构断言更直观）
    cfg.operator_fusion = false;

    OperatorConfig a;
    a.type = "conv2d";
    a.name = "conv_a";
    a.params["in_channels"] = static_cast<int>(kInputChannels);
    a.params["out_channels"] = 16;
    a.params["kernel_size"] = 3;
    a.params["stride"] = 2;
    a.params["padding"] = 1;

    OperatorConfig b;
    b.type = "conv2d";
    b.name = "conv_b";
    b.params["in_channels"] = 16;
    b.params["out_channels"] = 32;
    b.params["kernel_size"] = 3;
    b.params["stride"] = 1;
    b.params["padding"] = 1;

    OperatorConfig c;
    c.type = "conv2d";
    c.name = "conv_c";
    c.params["in_channels"] = 16;
    c.params["out_channels"] = 64;
    c.params["kernel_size"] = 3;
    c.params["stride"] = 2;
    c.params["padding"] = 1;

    OperatorConfig head;
    head.type = "detect_head";
    head.name = "head";
    head.params["in_channels_list"] = std::vector<int>{32, 64};
    head.params["num_classes"] = kNumClasses;
    head.params["reg_max"] = kRegMax;

    cfg.operators = {a, b, c, head};
    cfg.connections = {
        {"conv_a", "conv_b", 0},
        {"conv_a", "conv_c", 0},
        {"conv_b", "head", 0},
        {"conv_c", "head", 1},
    };
    return cfg;
}

// ==============================================================================
// 多分支合成图（修复轮 v2-core-race-fix 的压力用例专用）
//
//   input[1,16,48,48]
//     └─ stem(16→16, k3 s2 p1) → [1,16,24,24]
//          ├─ br0_a(16→8) → br0_b(8→8) ─┐
//          ├─ br1_a(16→8) → br1_b(8→8) ─┤
//          ├─ br2_a(16→8) → br2_b(8→8) ─┼─ head（4 尺度输入，走 forward_multi）
//          └─ br3_a(16→8) → br3_b(8→8) ─┘
//
// 4 条支路在 stem 完成后**同时就绪** ⇒ 同一帧内 4 个节点在驱动线程 + 池任务上并发执行，
// 该帧 router 会出现「多线程并发 insert / find」——这正是无锁 router 的数据竞争形态。
// 节点数 = 1 + 8 + 1 = 10。
//
// 为什么不让 head 只有 1 个输入：`DetectHeadOperator::forward()` 恒失败（只支持
// forward_multi），V1 与 V2 都在「单前置」时走 forward()（两者成对同构，
// `inference_engine.cpp:341` 与 `parallel_inference_engine.cpp` 的「② 单输入算子」分支），
// 故单输入 detect_head 在两臂都不成立——本图按 4 输入形态构造。
// ==============================================================================
constexpr int kStressBranches = 4;

NetworkConfig make_multibranch_graph() {
    NetworkConfig cfg;
    cfg.name = "v2_stress_graph";
    cfg.version = "1.0";
    cfg.operator_fusion = false;   // 无 bn/silu：算子集合与配置一一对应

    OperatorConfig stem;
    stem.type = "conv2d";
    stem.name = "stem";
    stem.params["in_channels"] = static_cast<int>(kInputChannels);
    stem.params["out_channels"] = 16;
    stem.params["kernel_size"] = 3;
    stem.params["stride"] = 2;     // 48 → 24
    stem.params["padding"] = 1;
    cfg.operators.push_back(stem);

    for (int b = 0; b < kStressBranches; ++b) {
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
    for (int b = 0; b < kStressBranches; ++b) head_channels.push_back(8);
    head.params["in_channels_list"] = head_channels;
    head.params["num_classes"] = kNumClasses;
    head.params["reg_max"] = kRegMax;

    cfg.operators.push_back(head);
    return cfg;
}

// 检测后处理配置（显式给全元数据，与图结构一致；解码仍在调用线程）
PostProcessConfig make_detect_post_config() {
    PostProcessConfig pc;
    pc.decoder = "detect_dfl_nms";
    pc.conf_threshold = 0.25f;
    pc.iou_threshold = 0.45f;
    pc.max_detections = 100;
    pc.num_classes = kNumClasses;
    pc.reg_max = kRegMax;
    pc.feat_h_list = {24, 12};
    pc.feat_w_list = {24, 12};
    pc.input_h = kInputH;
    pc.input_w = kInputW;
    pc.block_order = "cls_first";
    pc.batch_size = 1;
    return pc;
}

// 确定性伪随机输入（LCG；同一 seed 两次调用完全一致）
Tensor make_input(uint32_t seed) {
    uint32_t s = seed * 2654435761u + 1u;
    std::vector<float> data(kInputChannels * kInputH * kInputW);
    for (size_t i = 0; i < data.size(); ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor({1, kInputChannels, kInputH, kInputW}, data);
}

// 确定性权重填充（V2 侧填好后经检查点回填 V1，两臂权重逐字节相同）
void fill_deterministic_weights(IInferenceEngine& eng) {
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

// 参数张量元素总数（C5 结构断言：不随并发度增长）
size_t total_param_elements(const IInferenceEngine& eng) {
    size_t total = 0;
    for (const auto& op : eng.operators()) {
        if (!op) continue;
        for (const auto* p : op->parameters()) {
            if (p) total += p->value().size();
        }
    }
    return total;
}

std::vector<const OperatorBase*> operator_ptrs(const IInferenceEngine& eng) {
    std::vector<const OperatorBase*> out;
    for (const auto& op : eng.operators()) out.push_back(op.get());
    return out;
}

// 最大绝对差 + 形状一致性检查
bool max_abs_diff(const Tensor& a, const Tensor& b, float& diff_out) {
    if (a.size() != b.size()) return false;
    float d = 0.0f;
    const auto& av = a.values();
    const auto& bv = b.values();
    for (size_t i = 0; i < av.size(); ++i) {
        const float cur = std::fabs(av[i] - bv[i]);
        if (!(cur == cur)) return false;  // NaN
        if (cur > d) d = cur;
    }
    diff_out = d;
    return true;
}

// 检测框集合比较（类别 + 框数 + 坐标，坐标容差 1e-5）
bool detections_equal(const std::vector<std::vector<Detection>>& a,
                      const std::vector<std::vector<Detection>>& b,
                      float tol, float& worst_out) {
    if (a.size() != b.size()) return false;
    float worst = 0.0f;
    for (size_t s = 0; s < a.size(); ++s) {
        if (a[s].size() != b[s].size()) return false;
        for (size_t i = 0; i < a[s].size(); ++i) {
            if (a[s][i].class_id != b[s][i].class_id) return false;
            worst = std::max({worst, std::fabs(a[s][i].l - b[s][i].l),
                              std::fabs(a[s][i].t - b[s][i].t),
                              std::fabs(a[s][i].r - b[s][i].r),
                              std::fabs(a[s][i].b - b[s][i].b),
                              std::fabs(a[s][i].confidence - b[s][i].confidence)});
        }
    }
    worst_out = worst;
    return worst <= tol;
}

// 检查点回填用临时文件路径（唯一化，避免并发重跑互相覆盖）
std::string temp_checkpoint_path() {
    auto dir = std::filesystem::temp_directory_path();
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return (dir / ("mylib_v2_parity_" + std::to_string(stamp) + ".json")).string();
}

// 确保线程池以无参 init()（本机硬件并发数）就绪（测试 1 的幂等兜底；绝不重复 init）
bool ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init();
    }
    return pool.is_initialized();
}

} // namespace

// ==============================================================================
// 夹具
// ==============================================================================

class parallel_inference_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        ensure_pool();
    }
    void tear_down() override {}
};

// ==============================================================================
// T1（C3）：V1 / V2 同输入 —— 输出 ≤1e-5、检测框集合一致
//   多随机种子 × 多帧连续 predict；两臂权重由同一检查点回填（逐字节相同）。
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, c3_v1_v2_outputs_and_boxes_match) {
    const NetworkConfig cfg = make_detect_graph();
    const PostProcessConfig post = make_detect_post_config();

    // ── V2：构建 + 填确定性权重 + 落检查点 ──
    ParallelInferenceEngine v2;
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    DEBUG_EXPECT_TRUE(v2.operators().size() == 4);
    v2.set_postprocess_config(post);
    fill_deterministic_weights(v2);
    DEBUG_EXPECT_TRUE(total_param_elements(v2) > 0);

    const std::string ckpt = temp_checkpoint_path();
    DEBUG_EXPECT_TRUE(CheckpointIO::save(v2.operators(), ckpt).ok());

    // ── V1：同配置构建 + 同一份权重回填 ──
    InferenceEngine v1;
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    v1.set_postprocess_config(post);
    DEBUG_EXPECT_TRUE(v1.load(ckpt).ok());

    // ── 对拍：3 个种子 × 3 次重复（V2 多帧连续 predict）──
    float worst_output_diff = 0.0f;
    float worst_box_diff = 0.0f;
    size_t compared_frames = 0;
    size_t total_boxes = 0;

    for (uint32_t seed = 1; seed <= 3; ++seed) {
        const Tensor input = make_input(seed);

        auto r1 = v1.predict(input);
        DEBUG_EXPECT_TRUE(r1.ok());
        if (!r1.ok()) continue;

        for (int rep = 0; rep < 3; ++rep) {
            auto r2 = v2.predict(input);
            DEBUG_EXPECT_TRUE(r2.ok());
            if (!r2.ok()) continue;

            // 原始输出：逐元素差 ≤1e-5
            DEBUG_EXPECT_TRUE(r1.value().outputs.size() == r2.value().outputs.size());
            for (size_t o = 0; o < r1.value().outputs.size() &&
                               o < r2.value().outputs.size(); ++o) {
                float diff = 0.0f;
                DEBUG_EXPECT_TRUE(max_abs_diff(r1.value().outputs[o],
                                              r2.value().outputs[o], diff));
                worst_output_diff = std::max(worst_output_diff, diff);
            }

            // 检测框集合：类别 + 框数 + 坐标 ≤1e-5
            float box_diff = 0.0f;
            const bool eq = detections_equal(r1.value().detections,
                                             r2.value().detections, 1e-5f, box_diff);
            DEBUG_EXPECT_TRUE(eq);
            worst_box_diff = std::max(worst_box_diff, box_diff);

            for (const auto& sample : r2.value().detections) total_boxes += sample.size();
            ++compared_frames;
        }
    }

    DEBUG_EXPECT_EQ(compared_frames, static_cast<size_t>(9));
    DEBUG_EXPECT_TRUE(worst_output_diff <= 1e-5f);
    DEBUG_EXPECT_TRUE(worst_box_diff <= 1e-5f);
    // 断言对拍不是「全零输出」的空跑：检测框必须真的产出了
    DEBUG_EXPECT_TRUE(total_boxes > 0);

    // 报告实测最大值（机器判读用）
    print(MES::_inf,
          "<test_parallel_inference> C3 对拍：帧={}，输出最大绝对差={:.3e}，"
          "检测框最大坐标差={:.3e}，累计框数={}",
          compared_frames, worst_output_diff, worst_box_diff, total_boxes);

    std::error_code ec;
    std::filesystem::remove(ckpt, ec);  // 临时检查点清理（失败不影响断言）
}

// ==============================================================================
// T2（C5）：单引擎 + 单套算子 + 单份权重（结构断言）
//   - 只有一套算子对象，参数张量总数与元素总数恒定
//   - 并发多帧（3 线程 × 多轮）前后算子指针集合不变
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, c5_single_engine_single_opset_single_weights) {
    const NetworkConfig cfg = make_detect_graph();

    ParallelInferenceEngine v2(ParallelInferenceEngine::Options{4, 4, true});
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    v2.set_postprocess_config(make_detect_post_config());

    const size_t op_count = v2.operators().size();
    const auto ptrs_before = operator_ptrs(v2);
    const size_t elems_before = total_param_elements(v2);
    DEBUG_EXPECT_EQ(op_count, static_cast<size_t>(4));
    DEBUG_EXPECT_TRUE(elems_before > 0);

    // 3 线程并发 predict × 4 轮（同一引擎、同一份算子与权重）
    constexpr int kThreads = 3;
    constexpr int kRounds = 4;
    std::atomic<int> ok_count{0};
    std::atomic<int> fail_count{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&v2, t, &ok_count, &fail_count]() {
            for (int r = 0; r < kRounds; ++r) {
                auto res = v2.predict(make_input(static_cast<uint32_t>(100 + t * 10 + r)));
                if (res.ok() && res.value().ok) {
                    ok_count.fetch_add(1, std::memory_order_relaxed);
                } else {
                    fail_count.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& th : threads) th.join();

    DEBUG_EXPECT_EQ(ok_count.load(), kThreads * kRounds);
    DEBUG_EXPECT_EQ(fail_count.load(), 0);

    // 结构断言：算子指针集合、参数元素总数与并发前完全一致 ⇒ 没有按帧复制算子/权重
    const auto ptrs_after = operator_ptrs(v2);
    DEBUG_EXPECT_EQ(ptrs_after.size(), ptrs_before.size());
    if (ptrs_after.size() == ptrs_before.size()) {
        for (size_t i = 0; i < ptrs_after.size(); ++i) {
            DEBUG_EXPECT_TRUE(ptrs_after[i] == ptrs_before[i]);
        }
    }
    DEBUG_EXPECT_EQ(total_param_elements(v2), elems_before);

    const auto st = v2.stats();
    DEBUG_EXPECT_EQ(st.frames, static_cast<uint64_t>(kThreads * kRounds));
    DEBUG_EXPECT_TRUE(st.peak_concurrent_frames >= 2);  // 帧确实重叠推进过
    DEBUG_EXPECT_TRUE(st.peak_nodes_in_flight >= 2);    // 帧内 inter-op 真的生效过
    print(MES::_inf,
          "<test_parallel_inference> C5：算子对象={}（指针稳定），参数元素={}，"
          "帧并发峰值={}，节点在飞峰值={}，算子守卫争用={}",
          op_count, elems_before, st.peak_concurrent_frames, st.peak_nodes_in_flight,
          st.guard_contentions);
}

// ==============================================================================
// T3：帧内 inter-op 显式退化 + intra-op 生效（关 inter-op ⇒ 驱动线程内联）
//   关掉 inter-op 后：每帧计入 interop_degraded_frames；
//   驱动线程内联执行节点 ⇒ 算子内 GEMM 并行真正生效（parallel_calls > 0）。
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, t3_interop_degradation_and_intraop_effective) {
    const NetworkConfig cfg = make_detect_graph();

    ParallelInferenceEngine::Options opts;
    opts.max_concurrent_frames = 2;
    opts.intraop_subtasks = 4;      // 显式宽度，避免依赖硬件并发推导
    opts.enable_interop = false;    // 关闭帧内 inter-op（整帧串行）

    ParallelInferenceEngine v2(opts);
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    v2.set_postprocess_config(make_detect_post_config());
    DEBUG_EXPECT_EQ(v2.intraop_subtasks(), static_cast<size_t>(4));

    // T4c：切块数改由 core::decide_intraop 决策（静态阈值已删），且「不并行」时整节点
    // 走真单线程（连 gemm_mt 也关，见 conv2d_operator.cpp 拒绝分支）。本用例要的是
    // 「intra-op 接线真的生效」⇒ 喂单位成本 + 实测加速比样本让它稳定走决策并行路径，
    // 观测面相应改用 intraop_op_stats（块执行器）而不是 intraop_gemm_stats
    // （gemm_mt 只在 blocks==1 的旧语义下才会出现，T4c 已不再走那条路）。
    AI::neural_network::core::reset_intraop_gemm_stats();
    AI::neural_network::core::reset_intraop_sched_stats();
    AI::neural_network::core::reset_intraop_op_stats();
    AI::neural_network::core::feed_work_sample(
        AI::neural_network::core::intraop_op_kind::conv2d, 1000, 100000);
    AI::neural_network::core::feed_speedup_sample(
        AI::neural_network::core::intraop_op_kind::conv2d, 3.0);

    auto res = v2.predict(make_input(7));
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_TRUE(res.value().ok);

    const auto st = v2.stats();
    // 显式退化：关掉开关的每一帧都必须计入（不静默）
    DEBUG_EXPECT_EQ(st.interop_degraded_frames, static_cast<uint64_t>(1));
    DEBUG_EXPECT_EQ(st.interop_node_tasks, static_cast<uint64_t>(0));  // 未投池
    DEBUG_EXPECT_EQ(st.inline_node_executions, static_cast<uint64_t>(4));
    DEBUG_EXPECT_EQ(st.intraop_subtasks, static_cast<size_t>(4));

    // intra-op 接线生效：驱动线程上的卷积走了算子内并行（决策器 → 块执行器）
    const auto os = AI::neural_network::core::get_intraop_op_stats(
        AI::neural_network::core::intraop_op_kind::conv2d);
    DEBUG_EXPECT_TRUE(os.parallel_calls > 0);
    DEBUG_EXPECT_TRUE(os.peak_blocks >= 2);
    print(MES::_inf,
          "<test_parallel_inference> intra-op：并行调用={}，回退={}，块数峰值={}",
          os.parallel_calls, os.fallback_calls, os.peak_blocks);
}

// ==============================================================================
// T4：AsyncParallelEngine 不再把 V2 压成串行（对照：V1 仍恒 1）
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, t4_async_parallel_keeps_v2_concurrent) {
    const NetworkConfig cfg = make_detect_graph();
    const PostProcessConfig post = make_detect_post_config();

    // ── V2 臂：3 帧在途，peak_concurrent 应 ≥2（并发不被压到 1）──
    auto v2 = std::make_unique<ParallelInferenceEngine>(
        ParallelInferenceEngine::Options{4, 4, true});
    auto* v2_raw = v2.get();
    DEBUG_EXPECT_TRUE(v2->build_dag(cfg).ok());
    v2->set_postprocess_config(post);

    {
        AsyncParallelEngine async(std::move(v2), AsyncParallelEngine::Options{3});
        DEBUG_EXPECT_TRUE(async.valid());
        // 一次只投 max_inflight（3）帧：在途满时 AsyncParallelEngine 会丢最旧，
        // 故这里按波次提交（每波 3 帧、取完结果再投下一波），只观测并发峰值。
        int delivered = 0;
        for (int wave = 0; wave < 2; ++wave) {
            for (uint64_t k = 0; k < 3; ++k) {
                const uint64_t id = static_cast<uint64_t>(wave) * 3 + k;
                DEBUG_EXPECT_EQ(async.submit(make_input(static_cast<uint32_t>(200 + id)), id),
                                static_cast<size_t>(0));
            }
            for (int i = 0; i < 3; ++i) {
                auto got = async.wait_take_result(std::chrono::milliseconds(20000));
                DEBUG_EXPECT_TRUE(got.has_value());
                if (!got.has_value()) break;
                DEBUG_EXPECT_TRUE(got->result.ok);
                ++delivered;
            }
        }
        DEBUG_EXPECT_EQ(delivered, 6);
        const auto ast = async.stats();
        DEBUG_EXPECT_TRUE(ast.peak_concurrent >= 2);  // 未被压成串行
        DEBUG_EXPECT_LE(ast.peak_concurrent, static_cast<size_t>(3));
        const auto vst = v2_raw->stats();
        DEBUG_EXPECT_TRUE(vst.peak_concurrent_frames >= 2);
        print(MES::_inf,
              "<test_parallel_inference> AsyncParallelEngine×V2：peak_concurrent={}，"
              "引擎帧并发峰值={}，节点在飞峰值={}",
              ast.peak_concurrent, vst.peak_concurrent_frames, vst.peak_nodes_in_flight);
    }

    // ── V1 臂（对照）：V1 不声明并发能力 ⇒ AsyncParallelEngine 压到 1 ──
    auto v1 = std::make_unique<InferenceEngine>();
    DEBUG_EXPECT_TRUE(v1->build_dag(cfg).ok());
    v1->set_postprocess_config(post);
    {
        AsyncParallelEngine async(std::move(v1), AsyncParallelEngine::Options{3});
        for (uint64_t id = 0; id < 3; ++id) {
            DEBUG_EXPECT_EQ(async.submit(make_input(static_cast<uint32_t>(300 + id)), id),
                            static_cast<size_t>(0));
        }
        size_t got = 0;
        for (int i = 0; i < 3; ++i) {
            auto r = async.wait_take_result(std::chrono::milliseconds(20000));
            DEBUG_EXPECT_TRUE(r.has_value());
            if (!r.has_value()) break;
            ++got;
        }
        DEBUG_EXPECT_EQ(got, static_cast<size_t>(3));
        DEBUG_EXPECT_EQ(async.stats().peak_concurrent, static_cast<size_t>(1));
    }
}

// ==============================================================================
// T5：intra-op 接线的算术一致性（行块并行 vs 单线程逐位一致）
//   这是 C3 ≤1e-5 能成立的实现依据（不是「误差够小」而是「位级相同」）。
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, t5_gemm_intraop_hint_bit_exact) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    // 规模过 64³ 阈值（默认回退判据），M 足够切出 ≥2 个行块
    constexpr int M = 64;
    constexpr int N = 256;
    constexpr int K = 288;

    std::vector<float> A(static_cast<size_t>(M) * K);
    std::vector<float> B(static_cast<size_t>(K) * N);
    uint32_t s = 12345u;
    auto next = [&s]() {
        s = s * 1664525u + 1013904223u;
        return (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f);
    };
    for (auto& v : A) v = next();
    for (auto& v : B) v = next();

    std::vector<float> C_single(static_cast<size_t>(M) * N, 0.0f);
    std::vector<float> C_hint(static_cast<size_t>(M) * N, 0.0f);

    // 基准：无提示（单线程）
    DEBUG_EXPECT_EQ(AI::neural_network::core::intraop_subtasks(), 0);
    auto r0 = AI::neural_network::core::gemm(M, N, K, A.data(), K, B.data(), N,
                                             C_single.data(), N);
    DEBUG_EXPECT_TRUE(r0.success);

    // 提示生效：走行块并行
    AI::neural_network::core::reset_intraop_gemm_stats();
    {
        AI::neural_network::core::intraop_subtask_scope scope(4);
        DEBUG_EXPECT_EQ(AI::neural_network::core::intraop_subtasks(), 4);
        auto r1 = AI::neural_network::core::gemm(M, N, K, A.data(), K, B.data(), N,
                                                 C_hint.data(), N);
        DEBUG_EXPECT_TRUE(r1.success);
    }
    DEBUG_EXPECT_EQ(AI::neural_network::core::intraop_subtasks(), 0);  // 作用域已恢复

    // 逐位一致
    bool bit_equal = true;
    for (size_t i = 0; i < C_single.size(); ++i) {
        if (C_single[i] != C_hint[i]) {
            bit_equal = false;
            break;
        }
    }
    DEBUG_EXPECT_TRUE(bit_equal);

    const auto gs = AI::neural_network::core::get_intraop_gemm_stats();
    DEBUG_EXPECT_TRUE(gs.parallel_calls > 0);
    DEBUG_EXPECT_TRUE(gs.peak_blocks >= 2);
}

// ==============================================================================
// T6：帧隔离——并发 predict 的结果与串行 predict 完全一致
//   （每帧独立 router / 执行状态；否则会读到别的帧的中间张量）
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, t6_frame_isolation_concurrent_equals_serial) {
    const NetworkConfig cfg = make_detect_graph();
    const PostProcessConfig post = make_detect_post_config();

    ParallelInferenceEngine v2(ParallelInferenceEngine::Options{4, 4, true});
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    v2.set_postprocess_config(post);

    constexpr int kFrames = 6;
    std::vector<Tensor> inputs;
    for (int i = 0; i < kFrames; ++i) {
        inputs.push_back(make_input(static_cast<uint32_t>(500 + i)));
    }

    // 串行基线（同一引擎、逐帧）
    std::vector<std::vector<std::vector<Detection>>> serial_dets(kFrames);
    std::vector<float> serial_raw(kFrames, 0.0f);
    for (int i = 0; i < kFrames; ++i) {
        auto r = v2.predict(inputs[static_cast<size_t>(i)]);
        DEBUG_EXPECT_TRUE(r.ok());
        if (!r.ok()) continue;
        serial_dets[static_cast<size_t>(i)] = r.value().detections;
        if (!r.value().outputs.empty()) {
            float sum = 0.0f;
            for (float v : r.value().outputs[0].values()) sum += v;
            serial_raw[static_cast<size_t>(i)] = sum;
        }
    }

    // 并发：3 线程各跑 2 帧（线程间竞争同一套算子与守卫）
    std::vector<std::thread> threads;
    std::vector<std::vector<std::vector<Detection>>> conc_dets(kFrames);
    std::vector<float> conc_raw(kFrames, 0.0f);
    std::vector<std::string> errors(kFrames);
    std::mutex err_m;
    for (int t = 0; t < 3; ++t) {
        threads.emplace_back([&, t]() {
            for (int k = 0; k < 2; ++k) {
                const int idx = t * 2 + k;
                auto r = v2.predict(inputs[static_cast<size_t>(idx)]);
                if (!r.ok()) {
                    std::lock_guard<std::mutex> lk(err_m);
                    errors[static_cast<size_t>(idx)] = r.message();
                    continue;
                }
                conc_dets[static_cast<size_t>(idx)] = r.value().detections;
                if (!r.value().outputs.empty()) {
                    float sum = 0.0f;
                    for (float v : r.value().outputs[0].values()) sum += v;
                    conc_raw[static_cast<size_t>(idx)] = sum;
                }
            }
        });
    }
    for (auto& th : threads) th.join();

    for (int i = 0; i < kFrames; ++i) {
        DEBUG_EXPECT_TRUE(errors[static_cast<size_t>(i)].empty());
        float worst = 0.0f;
        DEBUG_EXPECT_TRUE(detections_equal(serial_dets[static_cast<size_t>(i)],
                                          conc_dets[static_cast<size_t>(i)],
                                          1e-5f, worst));
        DEBUG_EXPECT_TRUE(std::fabs(serial_raw[static_cast<size_t>(i)] -
                                    conc_raw[static_cast<size_t>(i)]) <= 1e-3f);
    }
}

// ==============================================================================
// T7（修复轮 v2-core-race-fix）：多分支 DAG 帧内并发压力
//   同一帧内 4 个就绪节点并行 + 4 帧同时在飞；断言：
//   ① 不出错（每帧 predict ok 且无失败）；② 不死锁（看门狗超时即判失败，不挂住 CI）；
//   ③ 结果与单线程（同引擎串行）基线逐元素一致（≤1e-5，expect 实测为 0）。
//   规模：4 线程 × 6 帧/轮 × 3 轮 = 72 帧并发 + 24 帧串行基线（合成小图，数秒级）。
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, t7_multibranch_concurrent_stress) {
    const NetworkConfig cfg = make_multibranch_graph();

    ParallelInferenceEngine::Options opts;
    opts.max_concurrent_frames = 4;
    opts.intraop_subtasks = 4;
    opts.enable_interop = true;

    ParallelInferenceEngine v2(opts);
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    DEBUG_EXPECT_EQ(v2.operators().size(), static_cast<size_t>(10));

    constexpr int kThreads = 4;
    constexpr int kFramesPerThread = 6;
    constexpr int kRounds = 3;
    constexpr int kInputs = kThreads * kFramesPerThread;   // 24 个输入轮转复用

    std::vector<Tensor> inputs;
    inputs.reserve(kInputs);
    for (int i = 0; i < kInputs; ++i) inputs.push_back(make_input(700 + i));

    // ── 单线程基线（同一台引擎、逐帧串行）──
    std::vector<std::vector<Tensor>> baseline(kInputs);
    for (int i = 0; i < kInputs; ++i) {
        auto r = v2.predict(inputs[static_cast<size_t>(i)]);
        DEBUG_EXPECT_TRUE(r.ok());
        if (!r.ok()) {
            print(MES::_err, "<test_parallel_inference> T7 基线帧 {} predict 失败: {}",
                  i, r.message());
            continue;
        }
        if (!r.value().ok) {
            print(MES::_err, "<test_parallel_inference> T7 基线帧 {} 内部失败: {}",
                  i, r.value().error);
            continue;
        }
        baseline[static_cast<size_t>(i)] = r.value().outputs;
    }

    // ── 死锁看门狗：并发路径挂住时以非零码退出（绝不静默挂住 CI）──
    std::mutex mon_m;
    std::condition_variable mon_cv;
    std::atomic<bool> finished{false};
    std::thread watchdog([&]() {
        std::unique_lock<std::mutex> lk(mon_m);
        if (!mon_cv.wait_for(lk, std::chrono::seconds(90),
                             [&] { return finished.load(std::memory_order_acquire); })) {
            print(MES::_err,
                  "<test_parallel_inference> T7 压力用例 90s 未完成（疑似死锁）");
            std::_Exit(3);
        }
    });

    // ── 并发压力：帧内 inter-op + 多帧在飞同时生效 ──
    std::atomic<int> failures{0};
    std::atomic<int> compared{0};
    std::mutex err_m;
    std::vector<std::string> errors;
    float worst_diff = 0.0f;
    std::mutex diff_m;

    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t]() {
            for (int round = 0; round < kRounds; ++round) {
                for (int k = 0; k < kFramesPerThread; ++k) {
                    const int idx = t * kFramesPerThread + k;
                    const size_t si = static_cast<size_t>(idx);
                    auto r = v2.predict(inputs[si]);
                    if (!r.ok() || !r.value().ok) {
                        failures.fetch_add(1);
                        std::lock_guard<std::mutex> lk(err_m);
                        errors.push_back("帧 " + std::to_string(idx) + " 第 " +
                                         std::to_string(round) + " 轮失败: " +
                                         (r.ok() ? r.value().error : r.message()));
                        continue;
                    }
                    // 与串行基线比较（并发帧之间不得互相看到对方的中间张量）
                    if (r.value().outputs.size() != baseline[si].size()) {
                        failures.fetch_add(1);
                        std::lock_guard<std::mutex> lk(err_m);
                        errors.push_back("帧 " + std::to_string(idx) + " 输出个数不一致");
                        continue;
                    }
                    bool ok = true;
                    float frame_worst = 0.0f;
                    for (size_t o = 0; o < baseline[si].size(); ++o) {
                        float diff = 0.0f;
                        if (!max_abs_diff(baseline[si][o], r.value().outputs[o], diff)) {
                            ok = false;
                            break;
                        }
                        frame_worst = std::max(frame_worst, diff);
                    }
                    if (!ok || frame_worst > 1e-5f) {
                        failures.fetch_add(1);
                        std::lock_guard<std::mutex> lk(err_m);
                        errors.push_back("帧 " + std::to_string(idx) + " 与基线不一致 max_diff=" +
                                         std::to_string(frame_worst));
                        continue;
                    }
                    {
                        std::lock_guard<std::mutex> lk(diff_m);
                        worst_diff = std::max(worst_diff, frame_worst);
                    }
                    compared.fetch_add(1);
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
            .count();

    {
        std::lock_guard<std::mutex> lk(mon_m);
        finished.store(true, std::memory_order_release);
    }
    mon_cv.notify_all();
    watchdog.join();

    // ── 断言：不出错 / 不死锁（能走到这里即证明没死锁）/ 结果与单线程一致 ──
    const int expected = kThreads * kFramesPerThread * kRounds;
    for (const auto& e : errors) print(MES::_err, "<test_parallel_inference> T7 {}", e);
    DEBUG_EXPECT_EQ(failures.load(), 0);
    DEBUG_EXPECT_TRUE(errors.empty());
    DEBUG_EXPECT_EQ(compared.load(), expected);
    DEBUG_EXPECT_TRUE(worst_diff <= 1e-5f);
    // 用例真的跑到了「帧内多节点并行」路径上（否则本用例没有覆盖意义）
    const auto st = v2.stats();
    DEBUG_EXPECT_TRUE(st.interop_node_tasks > 0);
    DEBUG_EXPECT_TRUE(st.peak_nodes_in_flight >= 2);
    DEBUG_EXPECT_EQ(st.frames, static_cast<uint64_t>(expected + kInputs));

    print(MES::_inf,
          "<test_parallel_inference> T7 压力：帧={}（并发 {} + 串行基线 {}），线程={}，轮={}，"
          "耗时={:.1f}ms，与基线最大绝对差={:.3e}，失败={}，节点在飞峰值={}，"
          "投池节点={}，守卫争用={}",
          expected + kInputs, expected, kInputs, kThreads, kRounds, elapsed_ms,
          static_cast<double>(worst_diff), failures.load(), st.peak_nodes_in_flight,
          static_cast<unsigned long long>(st.interop_node_tasks), st.guard_contentions);
}

// ==============================================================================
// T8（T4d）：V1 生产路径缺省吃到算子内并行 —— 同步 engine->predict 直跑
//   取证口径（方案 R13-(5) 的「同步路径」）：InferenceEngine::predict 自己置线程局部
//   intra-op 提示 ⇒ 算子问 T4c 决策器（decide/note/run_intraop_decided）；
//   @320 类形状两层 stride2 卷积（320→160→80）在决策器默认常量下应判并行 ⇒
//   decisions > 0 且 parallel_calls > 0。@160 小块由决策器判「不值得」，不在本用例。
//   断言只增不减：本用例是 T4d 新增，不改动任何既有断言。
// ==============================================================================

// @320 类形状线性两层卷积链（decoder=none ⇒ 只比 raw 输出）
NetworkConfig make_t4d_chain_graph() {
    NetworkConfig cfg;
    cfg.name = "t4d_intraop_chain";
    cfg.version = "1.0";
    cfg.operator_fusion = false;   // 无 bn/silu：算子集合与配置一一对应

    OperatorConfig c1;
    c1.type = "conv2d";
    c1.name = "conv1";
    c1.params["in_channels"] = 3;
    c1.params["out_channels"] = 16;
    c1.params["kernel_size"] = 3;
    c1.params["stride"] = 2;
    c1.params["padding"] = 1;

    OperatorConfig c2;
    c2.type = "conv2d";
    c2.name = "conv2";
    c2.params["in_channels"] = 16;
    c2.params["out_channels"] = 32;
    c2.params["kernel_size"] = 3;
    c2.params["stride"] = 2;
    c2.params["padding"] = 1;

    cfg.operators = {c1, c2};
    cfg.connections = {{"conv1", "conv2", 0}};
    return cfg;
}

// @320 确定性输入（1×3×320×320；LCG，同一 seed 两次调用完全一致）
Tensor make_t4d_input(uint32_t seed) {
    constexpr size_t kC = 3, kHW = 320;
    uint32_t s = seed * 2654435761u + 7u;
    std::vector<float> data(kC * kHW * kHW);
    for (size_t i = 0; i < data.size(); ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor({1, kC, kHW, kHW}, data);
}

DEBUG_TEST_F(parallel_inference_fixture, t8_v1_sync_predict_eats_intraop) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    InferenceEngine v1;
    DEBUG_EXPECT_TRUE(v1.build_dag(make_t4d_chain_graph()).ok());
    PostProcessConfig pc;
    pc.decoder = "none";
    v1.set_postprocess_config(pc);
    fill_deterministic_weights(v1);

    const Tensor input = make_t4d_input(41u);
    core::reset_intraop_sched_stats();
    core::reset_intraop_op_stats();

    int ok_frames = 0;
    for (int i = 0; i < 3; ++i) {
        auto r = v1.predict(input);
        DEBUG_EXPECT_TRUE(r.ok());
        if (r.ok() && r.value().ok) ++ok_frames;
    }
    DEBUG_EXPECT_EQ(ok_frames, 3);

    const auto st = core::get_intraop_sched_stats();
    DEBUG_EXPECT_GT(st.decisions, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GT(st.parallel_calls, static_cast<uint64_t>(0));
    const auto os = core::get_intraop_op_stats(core::intraop_op_kind::conv2d);
    DEBUG_EXPECT_GT(os.parallel_calls, static_cast<uint64_t>(0));

    print(MES::_inf,
          "<test_parallel_inference> T8（T4d 同步路径）V1 predict @320：decisions={} "
          "parallel_calls={} rejected={} degraded={} peak_blocks={} op_parallel={} "
          "op_fallback_in_pool={}",
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.parallel_calls),
          static_cast<unsigned long long>(st.rejected_calls),
          static_cast<unsigned long long>(st.rejected_degraded),
          static_cast<unsigned long long>(st.peak_blocks),
          static_cast<unsigned long long>(os.parallel_calls),
          static_cast<unsigned long long>(os.fallback_in_pool));
}

// ==============================================================================
// T9（T4d）：V1 / V2 @320 类形状同输入 —— 原始输出 memcmp 逐位一致
//   取证口径（R13-(5) 的「V1/V2 输出逐位一致」）：两臂权重由同一检查点回填（逐字节
//   相同），各跑一次 predict，对 raw 输出张量做 std::memcmp（强于 C3 的 ≤1e-5）。
//   本用例只增断言、不动 C3 的既有断言。
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, t9_v1_v2_outputs_memcmp_identical) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    const NetworkConfig cfg = make_t4d_chain_graph();

    // ── V2：构建 + 填确定性权重 + 落检查点（口径同 C3）──
    ParallelInferenceEngine v2;
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    PostProcessConfig pc;
    pc.decoder = "none";
    v2.set_postprocess_config(pc);
    fill_deterministic_weights(v2);
    DEBUG_EXPECT_TRUE(total_param_elements(v2) > 0);

    const std::string ckpt = temp_checkpoint_path();
    DEBUG_EXPECT_TRUE(CheckpointIO::save(v2.operators(), ckpt).ok());

    // ── V1：同配置构建 + 同一份权重回填（逐字节相同）──
    InferenceEngine v1;
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    v1.set_postprocess_config(pc);
    DEBUG_EXPECT_TRUE(v1.load(ckpt).ok());

    const Tensor input = make_t4d_input(77u);
    core::reset_intraop_sched_stats();

    auto r1 = v1.predict(input);
    auto r2 = v2.predict(input);
    DEBUG_EXPECT_TRUE(r1.ok() && r1.value().ok);
    DEBUG_EXPECT_TRUE(r2.ok() && r2.value().ok);
    DEBUG_EXPECT_TRUE(r1.ok() && r2.ok() &&
                      r1.value().outputs.size() == r2.value().outputs.size());

    size_t compared_elems = 0;
    size_t memcmp_fail = 0;
    float worst = 0.0f;
    if (r1.ok() && r2.ok() && r1.value().ok && r2.value().ok) {
        for (size_t o = 0; o < r1.value().outputs.size() &&
                           o < r2.value().outputs.size(); ++o) {
            const Tensor& a = r1.value().outputs[o];
            const Tensor& b = r2.value().outputs[o];
            DEBUG_EXPECT_TRUE(a.size() == b.size());
            if (a.size() != b.size()) continue;
            compared_elems += a.size();
            if (a.size() == 0) continue;
            if (std::memcmp(static_cast<const void*>(a.data()),
                            static_cast<const void*>(b.data()),
                            a.size() * sizeof(float)) != 0) {
                ++memcmp_fail;
            }
            float d = 0.0f;
            if (max_abs_diff(a, b, d)) worst = std::max(worst, d);
        }
    }

    DEBUG_EXPECT_GT(compared_elems, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(memcmp_fail, static_cast<size_t>(0));   // 逐位一致（memcmp == 0）

    const auto st = core::get_intraop_sched_stats();
    print(MES::_inf,
          "<test_parallel_inference> T9（T4d 逐位对拍）V1 vs V2 @320：memcmp_fail={} "
          "elems={} max_abs_diff={:.3e} decisions={} parallel_calls={}",
          memcmp_fail, compared_elems, static_cast<double>(worst),
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.parallel_calls));

    std::error_code ec;
    std::filesystem::remove(ckpt, ec);
}

// main 入口
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
