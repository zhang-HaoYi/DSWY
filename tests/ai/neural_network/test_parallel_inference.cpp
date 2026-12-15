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
// T8 / S1-b：continuation 观测面（get_intraop_continuation_stats）
#include "AI/neural_network/core/intraop_continuation.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"
// t4 修复轮：测试装置专用的「确定耗时 conv2d」子类（继承 Conv2dOperator）
#include "AI/neural_network/operators/conv2d_operator.h"
// t4 修复轮：测试装置专用的「确定性耗时」直通算子需要向注册表登记一次
#include "AI/neural_network/registry/operator_registry.h"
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
#include <fstream>
#include <iterator>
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

// ==============================================================================
// t4 修复轮：测试装置专用「确定性耗时」源算子（**只为测试装置服务，不进生产图**）
//
// 为什么需要它（问题本体，质量轮 E17）：t4 的两条断言
//   AsyncParallelEngine::stats().peak_concurrent            >= 2
//   ParallelInferenceEngine::stats().peak_concurrent_frames >= 2
// 要求「3 帧真的在引擎内同时推进」。而 async_parallel_engine.cpp 的 T7 错峰派发把相邻
// 两次派发的间隔压到 `service_est_ms_ / max_inflight`（本用例 max_inflight=3）：
// 当单帧服务时长 s 趋近 0（未打桩的合成小图 ≈ 数毫秒）时，派发间隔 s/3 同样趋近 0，
// 于是「第 1 帧在第 2 帧被派发之前就已经算完」成了竞态 ⇒ executing_ 回落 ⇒ 帧级峰值偶发 1。
// 这是**测试装置**（极短服务时长）与错峰基线的耦合，不是引擎缺陷：生产里 s 是数百 ms，
// s/3 ≪ s，三帧必然重叠。
//
// 修复（只动测试装置，不改任何生产派发/并发语义）：把 t4 那份图的**源算子**换成下面这个
// 带确定耗时的 conv2d 子类，使单帧服务时长 s 成为一个与错峰基线可比较的已知量：
//   s ≈ kSlowOpMs = 300ms，派发间隔 ≈ s/3 = 100ms
//   ⇒ 第 2、3 帧必然在第 1 帧仍在飞时被派发 ⇒ 峰值 ≥ 2 是结构性事实。
// 逐处余量论证写在 t4 用例体内的「确定性论证」段（最紧的一处仍有 ≥150ms 余量）。
//
// 为什么继承 Conv2dOperator 而不是写一个直通算子：t4 的图是 make_detect_graph()，
// 它的 detect_head 需要 24×24 / 12×12 两档特征图；继承既保住形状契约（继续走真实
// 卷积），又只需在真实前向之外**多加**一段可控等待——数值仍由真实算子产生，
// 不会因为「换了算子」而让 t4 的其余断言（result.ok / 交付 frame_id）失真。
// ==============================================================================
constexpr int kSlowOpMs = 300;

class slow_conv2d_operator : public operators::Conv2dOperator {
public:
    mylib::result<Tensor> forward(const Tensor& input) override {
        auto r = operators::Conv2dOperator::forward(input);
        // 等待放在真实卷积之后（不是在之前）：本用例只观测「帧在引擎内同时在飞」，
        // 与数值/顺序无关；放在之后再睡，仍能得到「派发→完成 ≈ 真实计算 + 300ms」。
        std::this_thread::sleep_for(std::chrono::milliseconds(kSlowOpMs));
        return r;
    }

    std::string type() const override { return "test_slow_conv2d"; }
};

// 幂等注册（重复注册返回 already_exists，属预期）
void ensure_slow_op_registered() {
    static std::once_flag once;
    std::call_once(once, []() {
        (void)registry::OperatorRegistry::register_operator(
            "test_slow_conv2d",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<slow_conv2d_operator>();
            });
    });
}

// @param source_type 源算子（无入边、直接吃 input 的那个节点）的类型名。
//   缺省 "conv2d" ⇒ 与历史逐字相同的图。t4 传 "test_slow_conv2d"：同一张图的**同一处**
//   换成带确定耗时的子类，用于把单帧服务时长钉成与错峰派发基线可比较的量（见上方注释）。
NetworkConfig make_detect_graph(const std::string& source_type = "conv2d") {
    NetworkConfig cfg;
    cfg.name = "v2_parity_graph";
    cfg.version = "1.0";
    // 关闭自动融合：本图无 bn/silu，保持算子集合与配置一一对应（结构断言更直观）
    cfg.operator_fusion = false;

    OperatorConfig a;
    a.type = source_type;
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
    // 修 t4 的 flaky（质量轮 E17）：给本用例的**源算子**换成带确定耗时的子类。
    // 断言本身（`peak_concurrent >= 2` / `peak_concurrent_frames >= 2`）与用例结构均未改动。
    ensure_slow_op_registered();
    const NetworkConfig cfg = make_detect_graph("test_slow_conv2d");
    const PostProcessConfig post = make_detect_post_config();

    // ── 「为什么 3 帧必然重叠」的确定性论证（本用例的全部前提都在这里）─────────
    // 记单帧服务时长 s（= 派发→execute_frame_ 收尾记账，见 async_parallel_engine.cpp
    // 的 `service_est_ms_` 取样点）。slow_conv2d 在真实卷积之后无条件 sleep
    // kSlowOpMs=300ms ⇒ **s ≥ 300ms 对每一帧都成立**（与调度负载无关）。
    //
    // 错峰派发的间隔 = service_est / max_inflight（max_inflight=3）：
    //   · 首帧完成前：估计未知 ⇒ 用 bootstrap 先验 kBootstrapServiceMs=450ms ⇒ 间隔 150ms
    //   · 首帧完成后：估计 = 实测样本 ≥ 300ms（EMA 只会在 [300ms, …] 内平滑）⇒ 间隔 ≥ 100ms
    // ⇒ **任何两次相邻派发的间隔 ≤ 150ms**（上界，与负载无关）。
    //
    // 于是第 2 帧最迟在「第 1 帧派发后 150ms」被派发，而第 1 帧最早也要 300ms 才收尾
    // ⇒ 两者在引擎内重叠的窗口 ≥ 150ms。要破坏这个结论，调度抖动必须把派发线程的
    // `wait_until` 唤醒推迟 >150ms（或让单帧凭空提前 150ms 完成），这在实测抖动
    // 量级（毫秒）上不成立 ⇒ `peak_concurrent >= 2` 是结构性事实，不是概率事件。
    // 另：3 次提交时 in_flight 依次为 0/1/2 < max_inflight=3 ⇒ 一帧都不会被「丢最旧」
    // 丢掉（否则重叠的前提就不成立了），紧随其后的 6 次取结果保证 6 帧全部交付。
    // ─────────────────────────────────────────────────────────────────────────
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
        // 未放宽：仍要求峰值 ≥2（见上方确定性论证：慢源算子使重叠成为结构性事实）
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

// ==============================================================================
// T8 / S1-b：continuation（叶子 conv2d 异步块执行）
//   本用例是**新路径唯一的自动化覆盖**：continuation 缺省关闭（灰度），其他用例
//   全部走同步路径 ⇒ 若只跑既有用例，新代码一行都不会被执行。
//
//   三条断言口径（对应方案 §6.6 / §6.5 质量门）：
//   ① 异步真的发生了：`continuation_nodes > 0` 且 `continuation_blocks >= 2`；
//   ② 位级不变：V1 与 V2(continuation 开) 的原始输出 memcmp 逐字节相同 —— 这是
//      「continuation 不改变数值结果」的硬证据（块划分只改「谁算哪段」）；
//   ③ 退同步不丢节点：`in_pool_task` 闸 / 拿不到额度时节点仍必须算完（用「输出
//      与同步路径一致」间接证明，帧不挂起本身就是不丢节点的证据）。
// ==============================================================================

DEBUG_TEST_F(parallel_inference_fixture, t10_continuation_leaf_conv2d) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    // 两节点链（conv1 → conv2）都是 conv2d，conv2 是叶子 ⇒ 单输入 + 叶子 + CPU
    const NetworkConfig cfg = make_t4d_chain_graph();

    // ── V2（continuation 开）：先建、填确定性权重、存检查点 ──
    ParallelInferenceEngine::Options opts;
    opts.enable_intraop_continuation = true;
    opts.enable_interop = true;
    ParallelInferenceEngine v2(opts);
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    PostProcessConfig pc;
    pc.decoder = "none";
    v2.set_postprocess_config(pc);
    fill_deterministic_weights(v2);

    const std::string ckpt = temp_checkpoint_path();
    DEBUG_EXPECT_TRUE(CheckpointIO::save(v2.operators(), ckpt).ok());

    // ── V1：同配置 + 同一份权重（逐字节相同）──
    InferenceEngine v1;
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    v1.set_postprocess_config(pc);
    DEBUG_EXPECT_TRUE(v1.load(ckpt).ok());

    // 决策器冷启动会先跑「单线程探针」（1 次/算子/进程）⇒ 先喂足样本，让 conv2d
    // 在第一次调用就判并行。样本给「单位成本很贵 + 加速比很好」，绕开探针与闸门。
    core::reset_intraop_sched_stats();
    core::reset_intraop_continuation_stats();
    core::feed_work_sample(core::intraop_op_kind::conv2d, 1000, 2000000);   // 2ms/1000 单位
    core::feed_speedup_sample(core::intraop_op_kind::conv2d, 4.0);
    for (int i = 0; i < 4; ++i) {
        core::feed_speedup_sample(core::intraop_op_kind::conv2d, 4.0);
    }

    // 预热一次（探针 / 冷启动池唤醒），再取正式结果
    const Tensor input = make_t4d_input(91u);
    auto warm = v2.predict(input);
    DEBUG_EXPECT_TRUE(warm.ok() && warm.value().ok);

    const auto cont0 = core::get_intraop_continuation_stats();
    auto r2 = v2.predict(input);
    auto r1 = v1.predict(input);
    DEBUG_EXPECT_TRUE(r1.ok() && r1.value().ok);
    DEBUG_EXPECT_TRUE(r2.ok() && r2.value().ok);

    // ── ① 异步真的发生了 ──
    const auto cont = core::get_intraop_continuation_stats();
    const auto st = v2.stats();
    print(MES::_inf,
          "<test_parallel_inference> T10 continuation：引擎 continuation_nodes={} "
          "blocks={} fallbacks={} inline={}；全局 submissions={} blocked(in_pool={} "
          "pool_uninit={} no_quota={}) peak_inflight={} peak_granted={} "
          "peak_sections={}",
          static_cast<unsigned long long>(st.continuation_nodes),
          static_cast<unsigned long long>(st.continuation_blocks),
          static_cast<unsigned long long>(st.continuation_fallbacks),
          static_cast<unsigned long long>(st.continuation_inline),
          static_cast<unsigned long long>(cont.submissions),
          static_cast<unsigned long long>(cont.blocked_in_pool),
          static_cast<unsigned long long>(cont.blocked_pool_uninit),
          static_cast<unsigned long long>(cont.blocked_no_quota),
          cont.peak_inflight, cont.peak_granted, cont.peak_parallel_sections);
    (void)cont0;
    DEBUG_EXPECT_GT(st.continuation_nodes, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(st.continuation_blocks, static_cast<uint64_t>(2));
    // C6：在飞块数峰值不得超过 cap = 池线程数 − 1
    const int threads = static_cast<int>(::runtime::get_pool().core_threads());
    DEBUG_EXPECT_LE(cont.peak_inflight, (threads > 1) ? threads - 1 : 1);
    // 防线 2 绝不能在「驱动线程不是池任务」时触发
    DEBUG_EXPECT_EQ(cont.blocked_in_pool, static_cast<uint64_t>(0));

    // ── ② 位级不变（memcmp）──
    DEBUG_EXPECT_TRUE(r1.value().outputs.size() == r2.value().outputs.size());
    size_t cmp_elems = 0;
    size_t cmp_fail = 0;
    float worst = 0.0f;
    for (size_t o = 0; o < r1.value().outputs.size() && o < r2.value().outputs.size(); ++o) {
        const Tensor& a = r1.value().outputs[o];
        const Tensor& b = r2.value().outputs[o];
        DEBUG_EXPECT_TRUE(a.size() == b.size());
        if (a.size() != b.size() || a.size() == 0) continue;
        cmp_elems += a.size();
        if (std::memcmp(static_cast<const void*>(a.data()),
                        static_cast<const void*>(b.data()),
                        a.size() * sizeof(float)) != 0) {
            ++cmp_fail;
        }
        float d = 0.0f;
        if (max_abs_diff(a, b, d)) worst = std::max(worst, d);
    }
    DEBUG_EXPECT_GT(cmp_elems, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(cmp_fail, static_cast<size_t>(0));   // continuation 不改数值结果

    print(MES::_inf,
          "<test_parallel_inference> T10 逐位对拍（V1 同步 vs V2 continuation）："
          "memcmp_fail={} elems={} max_abs_diff={:.3e}",
          cmp_fail, cmp_elems, static_cast<double>(worst));

    // ── ③ 关闭 Option 时不走 continuation（灰度开关有效）──
    ParallelInferenceEngine v2_off;   // 缺省 enable_intraop_continuation = false
    DEBUG_EXPECT_TRUE(v2_off.build_dag(cfg).ok());
    v2_off.set_postprocess_config(pc);
    DEBUG_EXPECT_TRUE(v2_off.load(ckpt).ok());
    const auto off0 = v2_off.stats();
    auto r_off = v2_off.predict(input);
    DEBUG_EXPECT_TRUE(r_off.ok() && r_off.value().ok);
    DEBUG_EXPECT_EQ(v2_off.stats().continuation_nodes, off0.continuation_nodes);
    DEBUG_EXPECT_EQ(v2_off.stats().continuation_nodes, static_cast<uint64_t>(0));

    std::error_code ec;
    std::filesystem::remove(ckpt, ec);
}

// ==============================================================================
// T8 / S1-b **修复轮**：P0-1 / P0-2 / P0-3 / P0-4 的自动化证据
//
// 四类断言口径（对应质量轮工单与用户裁定）：
//   ① P0-1：额度必须归还 —— 收妥后 `inflight_now == 0 && sections_now == 0`，
//      且「连续多帧都能拿到授予」（旧实现只生效一次，第二帧就 no_quota）；
//   ② P0-3：`granted < want` 时**不得截断输出** —— 位级对拍（memcmp）比同步路径；
//   ③ 跨帧公平：`others > 0` 分支**真的执行过**（`split_grants > 0`），并采到每帧
//      实际拿到块数的分布（`granted_hist`）。只证单帧 `sections==1` 不算通过；
//   ④ P0-4：真实 37 节点图（office 配置）上 continuation 确实被激活。
//
// 说明：本组用例**不采任何计时**、不产出任何加速比数字（机器不空闲，明令禁止）。
// ==============================================================================

namespace {

// 单输入 + 单下游的 conv2d 链：让 continuation 在**宽松判据**下可触发。
//   input → conv_a → conv_b → conv_c → conv_d（末节点零下游）
// 中间节点各有一个下游 ⇒ 旧「叶子」判据下它们全部走同步；放宽后应全部可触发。
NetworkConfig make_cont_chain_graph(int layers, size_t hw,
                                    size_t in_ch, size_t out_ch) {
    NetworkConfig cfg;
    cfg.name = "t8_cont_chain";
    cfg.version = "1.0";
    cfg.operator_fusion = false;

    std::string prev;
    for (int i = 0; i < layers; ++i) {
        const std::string nm = "c" + std::to_string(i);
        OperatorConfig op;
        op.type = "conv2d";
        op.name = nm;
        op.params["in_channels"] = static_cast<int>(i == 0 ? in_ch : out_ch);
        op.params["out_channels"] = static_cast<int>(out_ch);
        op.params["kernel_size"] = 3;
        op.params["stride"] = 1;
        op.params["padding"] = 1;
        cfg.operators.push_back(op);
        if (!prev.empty()) cfg.connections.push_back({prev, nm, 0});
        prev = nm;
    }
    (void)hw;
    return cfg;
}

// 确定性输入（1×C×hw×hw）
Tensor make_cont_input(size_t c, size_t hw, uint32_t seed) {
    uint32_t s = seed * 2654435761u + 11u;
    std::vector<float> data(c * hw * hw);
    for (size_t i = 0; i < data.size(); ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor({1, c, hw, hw}, data);
}

// 决策器预热：喂「很贵 + 加速比很好」的样本，绕开探针与闸门（与 t10 同口径）
void feed_conv2d_parallel_samples() {
    core::feed_work_sample(core::intraop_op_kind::conv2d, 1000, 2000000);
    for (int i = 0; i < 5; ++i) {
        core::feed_speedup_sample(core::intraop_op_kind::conv2d, 4.0);
    }
    // 开销样本给得很小 ⇒ ⑥ 收益闸门 `save > safety × overhead` 必然通过
    for (int i = 0; i < 5; ++i) core::feed_overhead_sample(100);
}

// 打印块数分布（跨帧公平的实测证据；只报分布，不报时间）
void print_granted_hist(const core::intraop_continuation_stats& s, const char* tag) {
    std::string hist;
    for (int i = 2; i < 64; ++i) {
        if (s.granted_hist[i] == 0) continue;
        if (!hist.empty()) hist += " ";
        hist += std::to_string(i) + "x" + std::to_string(s.granted_hist[i]);
    }
    print(MES::_inf,
          "<test_parallel_inference> {} 块数分布：{}（split_grants={} split_limited={} "
          "peak_sections={} inflight_now={} sections_now={} quota_released={}）",
          tag, hist.empty() ? "(无授予)" : hist,
          static_cast<unsigned long long>(s.split_grants),
          static_cast<unsigned long long>(s.split_limited),
          s.peak_parallel_sections, s.inflight_now, s.sections_now,
          static_cast<unsigned long long>(s.quota_released));
}

} // namespace

// ── ① P0-1：额度归还（不再「只生效一次」）＋ 跨帧公平 others>0 分支实测 ────────
//
// 为什么必须新增（质量轮铁证）：旧实现 `release_continuation_blocks` 全仓零调用，
// 而 `g_parallel_sections` 的 +1/-1 都在那个没人调的函数里 ⇒
//   · `g_cont_inflight` 首次授予 31 块后**永不归还** ⇒ 之后每帧 `room≈0` ⇒ no_quota；
//   · `g_parallel_sections` 首次 +1 后永不 -1 ⇒ `others` 恒 >0 且用了旧的允许量。
// 本用例用 **4 层链** 让同一帧内连续出现多个可触发的 conv2d（修复后 middle 节点也在
// 判据内），再跑多帧：期望 `continuation_nodes` 随帧数**线性增长**（旧实现恒 1）。
DEBUG_TEST_F(parallel_inference_fixture, t11_continuation_quota_returned_and_split) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    // 4 层 @256：单层工作量够大（决策器判并行），但 4 层串行总算量仍在秒级内。
    // 判据要求「单输入 + 单下游」⇒ c0..c2 各 1 个下游，c3 零下游 ⇒ 4 个全部可触发。
    const NetworkConfig cfg = make_cont_chain_graph(/*layers=*/4, /*hw=*/256,
                                                   /*in_ch=*/3, /*out_ch=*/24);

    ParallelInferenceEngine::Options opts;
    opts.enable_intraop_continuation = true;
    opts.enable_interop = true;
    opts.max_concurrent_frames = 3;
    ParallelInferenceEngine v2(opts);
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    PostProcessConfig pc;
    pc.decoder = "none";
    v2.set_postprocess_config(pc);
    fill_deterministic_weights(v2);

    const std::string ckpt = temp_checkpoint_path();
    DEBUG_EXPECT_TRUE(CheckpointIO::save(v2.operators(), ckpt).ok());

    InferenceEngine v1;
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    v1.set_postprocess_config(pc);
    DEBUG_EXPECT_TRUE(v1.load(ckpt).ok());

    core::reset_intraop_sched_stats();
    core::reset_intraop_continuation_stats();
    feed_conv2d_parallel_samples();

    const Tensor input = make_cont_input(3, 256, 123u);

    // 预热一帧（探针 / 池唤醒），然后清零观测面重新开始计数
    auto warm = v2.predict(input);
    DEBUG_EXPECT_TRUE(warm.ok() && warm.value().ok);
    core::reset_intraop_continuation_stats();
    const uint64_t nodes_before = v2.stats().continuation_nodes;

    // 连续 3 帧（同一引擎、串行调用）：旧实现只有第 1 帧能拿到额度
    int ok_frames = 0;
    for (int i = 0; i < 3; ++i) {
        auto r = v2.predict(input);
        DEBUG_EXPECT_TRUE(r.ok());
        if (r.ok() && r.value().ok) ++ok_frames;
    }
    DEBUG_EXPECT_EQ(ok_frames, 3);

    const auto st = v2.stats();
    const auto cont = core::get_intraop_continuation_stats();
    const uint64_t nodes_delta = st.continuation_nodes - nodes_before;

    print(MES::_inf,
          "<test_parallel_inference> T11 额度归还：3 帧内 continuation_nodes 增量={} "
          "（旧实现恒 1 ⇒ 额度泄漏）；submissions={} no_quota={} inline={} "
          "peak_inflight={} peak_granted={} peak_sections={}",
          static_cast<unsigned long long>(nodes_delta),
          static_cast<unsigned long long>(cont.submissions),
          static_cast<unsigned long long>(cont.blocked_no_quota),
          static_cast<unsigned long long>(cont.inline_blocks),
          cont.peak_inflight, cont.peak_granted, cont.peak_parallel_sections);
    print_granted_hist(cont, "T11");

    // ── P0-1 核心断言：额度确实归还了 ──
    // ① 3 帧里至少触发了 3 次（4 层链每帧至少 1 个 conv2d 能进并行段；旧实现恒 1）
    DEBUG_EXPECT_GE(nodes_delta, static_cast<uint64_t>(3));
    // ② 收妥后全局计数归零（泄漏的直接反面）
    DEBUG_EXPECT_EQ(cont.inflight_now, 0);
    DEBUG_EXPECT_EQ(cont.sections_now, 0);
    // ③ 归还总量 == 授予总量（每个授予都被配对归还）
    uint64_t granted_total = 0;
    for (int i = 0; i < 64; ++i) {
        granted_total += static_cast<uint64_t>(cont.granted_hist[i]) *
                         static_cast<uint64_t>(i >= 2 ? i : 0);
    }
    DEBUG_EXPECT_EQ(cont.quota_released, granted_total);
    // ④ 没有额度泄漏诊断
    DEBUG_EXPECT_EQ(cont.quota_leaked_on_destroy, static_cast<uint64_t>(0));
    // ⑤ C6：峰值不超过 cap
    const int threads = static_cast<int>(::runtime::get_pool().core_threads());
    DEBUG_EXPECT_LE(cont.peak_inflight, (threads > 1) ? threads - 1 : 1);

    // ── ② 跨帧公平：多线程真并发进入并行段，采每帧实际拿到块数分布 ──
    // 方案 §6.5 硬门：「不得以投池就天然公平为由跳过实测」。做法：3 个线程同时
    // predict（同一引擎，帧隔离由 FrameState 保证），让 `g_parallel_sections > 1`
    // 真的成立 ⇒ 后来的帧走 `others > 0` 的分摊分支。
    core::reset_intraop_continuation_stats();
    const uint64_t nodes_before_mt = v2.stats().continuation_nodes;

    constexpr int kThreads = 3;
    constexpr int kRounds = 4;
    std::atomic<int> mt_ok{0};
    std::atomic<int> mt_fail{0};
    {
        std::vector<std::thread> ths;
        ths.reserve(kThreads);
        std::mutex start_m;
        std::condition_variable start_cv;
        int ready = 0;
        bool go = false;
        for (int t = 0; t < kThreads; ++t) {
            ths.emplace_back([&, t]() {
                {
                    std::unique_lock<std::mutex> lk(start_m);
                    ++ready;
                    start_cv.notify_all();
                    start_cv.wait(lk, [&]() { return go; });
                }
                // 每线程一个小错位，保证三段并行段真的重叠（不是「投池就公平」的假设）
                for (int i = 0; i < t; ++i) std::this_thread::yield();
                for (int r = 0; r < kRounds; ++r) {
                    auto res = v2.predict(input);
                    if (res.ok() && res.value().ok) {
                        mt_ok.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        mt_fail.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
        }
        {
            std::unique_lock<std::mutex> lk(start_m);
            start_cv.wait(lk, [&]() { return ready == kThreads; });
            go = true;
        }
        start_cv.notify_all();
        for (auto& th : ths) th.join();
    }

    const auto cont_mt = core::get_intraop_continuation_stats();
    const uint64_t nodes_delta_mt = v2.stats().continuation_nodes - nodes_before_mt;
    print(MES::_inf,
          "<test_parallel_inference> T11 并发（{} 线程 × {} 轮）：ok={} fail={} "
          "continuation_nodes 增量={} submissions={} no_quota={} peak_sections={} "
          "split_grants={} split_limited={}",
          kThreads, kRounds, mt_ok.load(), mt_fail.load(),
          static_cast<unsigned long long>(nodes_delta_mt),
          static_cast<unsigned long long>(cont_mt.submissions),
          static_cast<unsigned long long>(cont_mt.blocked_no_quota),
          cont_mt.peak_parallel_sections,
          static_cast<unsigned long long>(cont_mt.split_grants),
          static_cast<unsigned long long>(cont_mt.split_limited));
    print_granted_hist(cont_mt, "T11-并发");

    DEBUG_EXPECT_EQ(mt_fail.load(), 0);
    DEBUG_EXPECT_EQ(mt_ok.load(), kThreads * kRounds);
    DEBUG_EXPECT_GT(nodes_delta_mt, static_cast<uint64_t>(0));
    // ★ 这一条是方案 §6.5 硬门的**执行证据**：`others > 0` 分支真的跑过。
    //   只证「单帧 peak_sections == 1」不算通过（那是质量轮明确点名的反面）。
    DEBUG_EXPECT_GT(cont_mt.split_grants, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(cont_mt.peak_parallel_sections, 2);
    // 分摊必须是**部分授予**（不重现 all-or-nothing）：至少一次拿到 < room 的块数
    DEBUG_EXPECT_GT(cont_mt.split_limited, static_cast<uint64_t>(0));
    // 并发结束后同样必须归零（额度不随并发残留）
    DEBUG_EXPECT_EQ(cont_mt.inflight_now, 0);
    DEBUG_EXPECT_EQ(cont_mt.sections_now, 0);
    DEBUG_EXPECT_LE(cont_mt.peak_inflight, (threads > 1) ? threads - 1 : 1);

    // ── ③ 位级不变：并发结果与 V1 逐位一致（continuation + 分摊不改数值）──
    auto r1 = v1.predict(input);
    auto r2 = v2.predict(input);
    DEBUG_EXPECT_TRUE(r1.ok() && r2.ok());
    if (r1.ok() && r2.ok()) {
        size_t cmp_fail = 0;
        size_t cmp_elems = 0;
        for (size_t o = 0; o < r1.value().outputs.size() &&
                           o < r2.value().outputs.size(); ++o) {
            const Tensor& a = r1.value().outputs[o];
            const Tensor& b = r2.value().outputs[o];
            if (a.size() != b.size() || a.size() == 0) continue;
            cmp_elems += a.size();
            if (std::memcmp(static_cast<const void*>(a.data()),
                            static_cast<const void*>(b.data()),
                            a.size() * sizeof(float)) != 0) {
                ++cmp_fail;
            }
        }
        DEBUG_EXPECT_GT(cmp_elems, static_cast<size_t>(0));
        DEBUG_EXPECT_EQ(cmp_fail, static_cast<size_t>(0));
        print(MES::_inf,
              "<test_parallel_inference> T11 位级对拍（V1 同步 vs V2 continuation，"
              "含中间节点可触发面）：memcmp_fail={} elems={}",
              cmp_fail, cmp_elems);
    }

    std::error_code ec;
    std::filesystem::remove(ckpt, ec);
}

// ── ② P0-3：`granted < want` 时**不得截断输出** ────────────────────────────
//
// 如何稳定造出 `granted < want`：
//   决策器给 `want`（blocks = 建议值），执行器按 `cap - g_cont_inflight - sync_busy`
//   只授予 `granted`。用一个**占位任务**把池的核心线程占住，并用一个在飞 continuation
//   块组把 `g_cont_inflight` 顶到 cap 附近 —— 此时 want（= 宽度上限 32 级的 hint）
//   远大于 granted。
//   更稳的做法（本用例采用）：先用**多个引擎同时 predict** 让首帧吃满 cap，随后本帧只
//   能拿残值；同时把 `hint` 声明得很大（intraop_subtasks = 硬件并发）⇒ want 大。
// 断言（这是修复的全部意义）：
//   · 若块数口径不一致（旧实现 `ctx->blocks = want`，执行器只跑 granted 块），
//     则末尾 `[granted, want)` 段的行单元永不计算 ⇒ 输出保持 init 的 0.0f ⇒
//     **与 V1 逐位不同**（memcmp != 0）且数值显著偏小；
//   · 修复后 `ctx->blocks == granted` ⇒ 全部行单元被覆盖 ⇒ memcmp == 0。
// 为了让 `granted < want` **必然**发生，本用例在跑之前先手工把 cap 压小：
// 用 `intraop_subtasks` 声明一个很大的 want，再让另一个引擎先占掉大部分额度。
DEBUG_TEST_F(parallel_inference_fixture, t12_continuation_granted_less_than_want) {
    DEBUG_EXPECT_TRUE(ensure_pool());
    const int threads = static_cast<int>(::runtime::get_pool().core_threads());
    const int cap = (threads > 1) ? (threads - 1) : 1;

    // 两节点链 conv1 → conv2：conv2 是**非源**的末节点（源节点走 ① 分支，到不了
    // continuation 入口；本用例必须用非源节点才能命中 ② 的入口）。
    NetworkConfig cfg;
    cfg.name = "t8_truncation";
    cfg.version = "1.0";
    cfg.operator_fusion = false;
    OperatorConfig c0;
    c0.type = "conv2d";
    c0.name = "stem";
    c0.params["in_channels"] = 3;
    c0.params["out_channels"] = 16;
    c0.params["kernel_size"] = 3;
    c0.params["stride"] = 1;
    c0.params["padding"] = 1;
    OperatorConfig c1;
    c1.type = "conv2d";
    c1.name = "only";
    c1.params["in_channels"] = 16;
    c1.params["out_channels"] = 32;
    c1.params["kernel_size"] = 3;
    c1.params["stride"] = 1;
    c1.params["padding"] = 1;
    cfg.operators = {c0, c1};
    cfg.connections = {{"stem", "only", 0}};

    // 声明 width = 硬件并发（= want 很大），让 want 远大于可授予量
    ParallelInferenceEngine::Options opts;
    opts.enable_intraop_continuation = true;
    opts.enable_interop = true;
    opts.intraop_subtasks = 0;   // 0 = 物理并行度（= 池线程数，>= cap+1）
    ParallelInferenceEngine v2(opts);
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    PostProcessConfig pc;
    pc.decoder = "none";
    v2.set_postprocess_config(pc);
    fill_deterministic_weights(v2);

    const std::string ckpt = temp_checkpoint_path();
    DEBUG_EXPECT_TRUE(CheckpointIO::save(v2.operators(), ckpt).ok());

    InferenceEngine v1;
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    v1.set_postprocess_config(pc);
    DEBUG_EXPECT_TRUE(v1.load(ckpt).ok());

    core::reset_intraop_sched_stats();
    core::reset_intraop_continuation_stats();
    feed_conv2d_parallel_samples();

    // @256 单层 conv2d（3→32, k3）：units = 256 行单元，足够多块切分
    const Tensor input = make_cont_input(3, 256, 55u);
    auto warm = v2.predict(input);
    DEBUG_EXPECT_TRUE(warm.ok() && warm.value().ok);

    // ── 制造 `granted < want`：先占住额度，再让本节点只能拿残值 ──
    // 做法：用 `acquire_continuation_blocks` 直接预占 cap-2 块（模拟「另一个帧/引擎
    // 正在并行段」的状态）。本模块的授予是进程级的，故这会让随后的真实授予只剩 ~2 块，
    // 而决策器的 want 仍是 30+ ⇒ **必然** `granted < want`。
    // 这只是测试侧的额度占用（用同一个公开 API，不改实现），跑完立刻归还。
    const int hog = (cap >= 4) ? (cap - 2) : 1;
    auto hog_ledger = std::make_shared<core::intraop_quota_ledger>();
    const int hog_got = core::acquire_continuation_blocks(hog, cap, hog_ledger);
    DEBUG_EXPECT_GE(hog_got, 2);
    const int expected_max_grant = cap - hog_got;
    print(MES::_inf,
          "<test_parallel_inference> T12 额度占用：cap={} hog_requested={} "
          "hog_granted={} ⇒ 本节点最多只能拿 {} 块",
          cap, hog, hog_got, expected_max_grant);

    core::reset_intraop_continuation_stats();
    auto r2 = v2.predict(input);       // continuation 被压到 granted < want
    auto r1 = v1.predict(input);       // V1 同步基准（全行单元都算）

    // 归还占位额度（否则后续用例会看到残留 —— 这正是 P0-1 要防的形态）
    {
        auto hog_group = std::make_shared<core::intraop_block_group>();
        hog_group->granted.store(hog_got);
        hog_group->quota = hog_ledger;
        core::release_continuation_blocks(hog_group);
    }

    DEBUG_EXPECT_TRUE(r1.ok() && r1.value().ok);
    DEBUG_EXPECT_TRUE(r2.ok() && r2.value().ok);

    const auto st = v2.stats();
    const auto cont = core::get_intraop_continuation_stats();
    print(MES::_inf,
          "<test_parallel_inference> T12 块数口径：continuation_nodes={} "
          "continuation_blocks={} peak_granted={} peak_inflight={} no_quota={} "
          "fallbacks={}（want 由决策器给，granted 被占位压小）",
          static_cast<unsigned long long>(st.continuation_nodes),
          static_cast<unsigned long long>(st.continuation_blocks),
          cont.peak_granted, cont.peak_inflight,
          static_cast<unsigned long long>(cont.blocked_no_quota),
          static_cast<unsigned long long>(st.continuation_fallbacks));
    print_granted_hist(cont, "T12");

    // 本用例的前提：真的走成了 continuation，且真的只拿到 < want 的块数
    DEBUG_EXPECT_GT(st.continuation_nodes, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GT(cont.peak_granted, 1);
    DEBUG_EXPECT_LT(cont.peak_granted, expected_max_grant + 1);
    // ★ 核心断言：`granted < want` 也必须与 V1 逐位一致（旧实现在此截断输出）
    size_t cmp_fail = 0;
    size_t cmp_elems = 0;
    float worst_zero_tail_ratio = 0.0f;
    if (r1.ok() && r2.ok()) {
        for (size_t o = 0; o < r1.value().outputs.size() &&
                           o < r2.value().outputs.size(); ++o) {
            const Tensor& a = r1.value().outputs[o];
            const Tensor& b = r2.value().outputs[o];
            if (a.size() != b.size() || a.size() == 0) continue;
            cmp_elems += a.size();
            if (std::memcmp(static_cast<const void*>(a.data()),
                            static_cast<const void*>(b.data()),
                            a.size() * sizeof(float)) != 0) {
                ++cmp_fail;
            }
            // 额外量化「截断」形态：统计 V2 里为 0 而 V1 里非 0 的元素比例。
            // 块数口径不一致时该段永不被写 ⇒ 保持 init 的 0.0f ⇒ 比例显著 > 0。
            size_t zero_but_nonzero = 0;
            for (size_t i = 0; i < a.size(); ++i) {
                if (a.data()[i] != 0.0f && b.data()[i] == 0.0f) ++zero_but_nonzero;
            }
            worst_zero_tail_ratio =
                std::max(worst_zero_tail_ratio,
                         static_cast<float>(zero_but_nonzero) /
                             static_cast<float>(a.size()));
        }
    }
    DEBUG_EXPECT_GT(cmp_elems, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(cmp_fail, static_cast<size_t>(0));
    DEBUG_EXPECT_FLOAT_EQ(worst_zero_tail_ratio, 0.0f, 1e-6f);
    print(MES::_inf,
          "<test_parallel_inference> T12 截断消除：memcmp_fail={} elems={} "
          "V2 零而 V1 非零的比例={:.6f}（旧实现在 granted<want 时该比例为块数缺口占比）",
          cmp_fail, static_cast<unsigned long long>(cmp_elems),
          static_cast<double>(worst_zero_tail_ratio));

    // 收妥后归零（额度寿命）
    const auto cont_end = core::get_intraop_continuation_stats();
    DEBUG_EXPECT_EQ(cont_end.inflight_now, 0);
    DEBUG_EXPECT_EQ(cont_end.sections_now, 0);

    std::error_code ec;
    std::filesystem::remove(ckpt, ec);
}

// ── ③ P0-4：真实 37 节点图（office 配置）上 continuation 确实被激活 ────────────
//
// 为什么必须新增（质量轮铁证）：`dependents[idx].empty()` 对 office 图的每个 conv2d
// 恒 false（conv_2..conv_7 各有一个 bn 下游，唯一 outdeg=0 是 detect）
// ⇒ 旧判据下 continuation 在生产图上**永不激活**，S1 是死代码。
// 本用例不改 demo（C5），直接用 `ConfigParser::parse_json` 读同一份配置构建图。
// 权重用确定性填充（不加载 .onnx —— 本用例只验「新路径被激活且数值正确」，
// 不需要生产权重；这也避免依赖被 .gitignore 忽略的 res/ 资产）。
DEBUG_TEST_F(parallel_inference_fixture, t13_continuation_real_office_graph) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    // 配置路径来自编译期 SOURCE_DIR（与 bench 同口径）；资产缺失时跳过（T0b 惯例：
    // 本用例在 main 里不能返回 77，故用「读不到就明确记 SKIP 并只跑合成分支」处理）
    const std::string cfg_path = std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office-old/"
        "yolov8n-office-old_config.json";
    std::error_code ec;
    if (!std::filesystem::exists(cfg_path, ec)) {
        print(MES::_war,
              "<test_parallel_inference> T13 跳过：office 配置不存在（res/ 被 .gitignore "
              "忽略）path={}", cfg_path);
        return;
    }
    std::ifstream ifs(cfg_path, std::ios::binary);
    if (!ifs) {
        print(MES::_war, "<test_parallel_inference> T13 跳过：无法打开 {}", cfg_path);
        return;
    }
    std::string text((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
    auto parsed = ConfigParser::parse_json(text);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const NetworkConfig cfg = parsed.value();

    // 图结构事实核对（若资产变了，本用例的前提必须显式失败而不是静默通过）
    size_t conv_count = 0;
    size_t detect_count = 0;
    for (const auto& op : cfg.operators) {
        if (op.type == "conv2d") ++conv_count;
        if (op.type == "detect_head") ++detect_count;
    }
    print(MES::_inf,
          "<test_parallel_inference> T13 office 图：节点数={} conv2d={} detect_head={}",
          cfg.operators.size(), conv_count, detect_count);
    DEBUG_EXPECT_EQ(cfg.operators.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(conv_count, static_cast<size_t>(7));
    DEBUG_EXPECT_EQ(detect_count, static_cast<size_t>(1));

    ParallelInferenceEngine::Options opts;
    opts.enable_intraop_continuation = true;
    opts.enable_interop = true;
    opts.max_concurrent_frames = 2;
    ParallelInferenceEngine v2(opts);
    DEBUG_EXPECT_TRUE(v2.build_dag(cfg).ok());
    PostProcessConfig pc;
    pc.decoder = "none";     // 只比 raw 输出，不解码
    v2.set_postprocess_config(pc);
    fill_deterministic_weights(v2);

    const std::string ckpt = temp_checkpoint_path();
    DEBUG_EXPECT_TRUE(CheckpointIO::save(v2.operators(), ckpt).ok());

    InferenceEngine v1;
    DEBUG_EXPECT_TRUE(v1.build_dag(cfg).ok());
    v1.set_postprocess_config(pc);
    DEBUG_EXPECT_TRUE(v1.load(ckpt).ok());

    // @96 小输入：37 节点图在 CPU 上跑得动（本用例只验结构与数值，不采计时）
    const Tensor input = make_cont_input(3, 96, 2024u);
    core::reset_intraop_sched_stats();
    core::reset_intraop_continuation_stats();
    feed_conv2d_parallel_samples();

    auto warm = v2.predict(input);
    DEBUG_EXPECT_TRUE(warm.ok());
    if (!warm.ok()) return;
    DEBUG_EXPECT_TRUE(warm.value().ok);

    core::reset_intraop_continuation_stats();
    const uint64_t nodes_before = v2.stats().continuation_nodes;
    auto r2 = v2.predict(input);
    auto r1 = v1.predict(input);
    const uint64_t nodes_delta = v2.stats().continuation_nodes - nodes_before;

    DEBUG_EXPECT_TRUE(r1.ok() && r1.value().ok);
    DEBUG_EXPECT_TRUE(r2.ok() && r2.value().ok);

    const auto st = v2.stats();
    const auto cont = core::get_intraop_continuation_stats();
    print(MES::_inf,
          "<test_parallel_inference> T13 真实 37 节点图：continuation_nodes 增量={} "
          "continuation_blocks={} fallbacks={} inline={} submissions={} no_quota={} "
          "peak_granted={} peak_inflight={}",
          static_cast<unsigned long long>(nodes_delta),
          static_cast<unsigned long long>(st.continuation_blocks),
          static_cast<unsigned long long>(st.continuation_fallbacks),
          static_cast<unsigned long long>(st.continuation_inline),
          static_cast<unsigned long long>(cont.submissions),
          static_cast<unsigned long long>(cont.blocked_no_quota),
          cont.peak_granted, cont.peak_inflight);
    print_granted_hist(cont, "T13");

    // ★ 本用例存在的全部意义：真实图上 continuation **被激活**
    DEBUG_EXPECT_GT(nodes_delta, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GT(st.continuation_blocks, static_cast<uint64_t>(1));
    // 且数值与 V1 逐位一致（激活不等于正确 —— 两条都要）
    size_t cmp_fail = 0;
    size_t cmp_elems = 0;
    if (r1.ok() && r2.ok()) {
        for (size_t o = 0; o < r1.value().outputs.size() &&
                           o < r2.value().outputs.size(); ++o) {
            const Tensor& a = r1.value().outputs[o];
            const Tensor& b = r2.value().outputs[o];
            if (a.size() != b.size() || a.size() == 0) continue;
            cmp_elems += a.size();
            if (std::memcmp(static_cast<const void*>(a.data()),
                            static_cast<const void*>(b.data()),
                            a.size() * sizeof(float)) != 0) {
                ++cmp_fail;
            }
        }
    }
    DEBUG_EXPECT_GT(cmp_elems, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(cmp_fail, static_cast<size_t>(0));
    print(MES::_inf,
          "<test_parallel_inference> T13 位级对拍（V1 同步 vs V2 continuation，"
          "37 节点真实图）：memcmp_fail={} elems={}", cmp_fail,
          static_cast<unsigned long long>(cmp_elems));

    // 收妥后额度归零（真实图上同样闭合）
    DEBUG_EXPECT_EQ(cont.inflight_now, 0);
    DEBUG_EXPECT_EQ(cont.sections_now, 0);

    std::error_code ec2;
    std::filesystem::remove(ckpt, ec2);
}

// ── ④ 跨配置切引擎：额度不得串味（用户临时追加硬约束）────────────────────────
//
// 断言：
//   ① 引擎 A 授予配额后销毁 ⇒ 全局余额归零（`inflight_now == 0 && sections_now == 0`）；
//   ② 随后构造引擎 B（**换一份网络配置**）⇒ B 仍能正常拿到授予（不得因 A 的残留而
//      `no_quota`），且 `continuation_nodes > 0`。
// 若额度只按全局 `node idx` 归属，这台用例会以「B 起手 no_quota / A 的额度永久残留」
// 的形态失败 —— 那正是这条约束要防的跨配置串味。
DEBUG_TEST_F(parallel_inference_fixture, t14_continuation_quota_survives_engine_switch) {
    DEBUG_EXPECT_TRUE(ensure_pool());
    core::reset_intraop_sched_stats();
    core::reset_intraop_continuation_stats();

    const int threads = static_cast<int>(::runtime::get_pool().core_threads());
    const int cap = (threads > 1) ? (threads - 1) : 1;

    // 引擎 A：2 节点链（conv→conv）
    const NetworkConfig cfg_a = make_t4d_chain_graph();
    uint64_t a_nodes = 0;
    {
        ParallelInferenceEngine::Options oa;
        oa.enable_intraop_continuation = true;
        oa.enable_interop = true;
        ParallelInferenceEngine a(oa);
        DEBUG_EXPECT_TRUE(a.build_dag(cfg_a).ok());
        PostProcessConfig pc;
        pc.decoder = "none";
        a.set_postprocess_config(pc);
        fill_deterministic_weights(a);

        core::reset_intraop_sched_stats();
        feed_conv2d_parallel_samples();
        const Tensor in_a = make_t4d_input(7u);
        auto w = a.predict(in_a);
        DEBUG_EXPECT_TRUE(w.ok() && w.value().ok);
        auto r = a.predict(in_a);
        DEBUG_EXPECT_TRUE(r.ok() && r.value().ok);
        a_nodes = a.stats().continuation_nodes;
        print(MES::_inf,
              "<test_parallel_inference> T14 引擎 A（2 节点链）continuation_nodes={}",
              static_cast<unsigned long long>(a_nodes));
    }   // ← A 在此销毁（析构里做额度闭合）

    const auto after_a = core::get_intraop_continuation_stats();
    print(MES::_inf,
          "<test_parallel_inference> T14 A 销毁后：inflight_now={} sections_now={} "
          "quota_released={} quota_leaked_on_destroy={}",
          after_a.inflight_now, after_a.sections_now,
          static_cast<unsigned long long>(after_a.quota_released),
          static_cast<unsigned long long>(after_a.quota_leaked_on_destroy));
    // ① A 的额度不得残留到进程级计数器里
    DEBUG_EXPECT_EQ(after_a.inflight_now, 0);
    DEBUG_EXPECT_EQ(after_a.sections_now, 0);
    // 正常路径（每次授予都被 on_complete 归还）不得触发「析构时才发现残留」
    DEBUG_EXPECT_EQ(after_a.quota_leaked_on_destroy, static_cast<uint64_t>(0));

    // 引擎 B：**换一份配置**（3 层链 @128，节点数与下标语义都不同）
    const NetworkConfig cfg_b = make_cont_chain_graph(/*layers=*/3, /*hw=*/128,
                                                      /*in_ch=*/3, /*out_ch=*/16);
    {
        ParallelInferenceEngine::Options ob;
        ob.enable_intraop_continuation = true;
        ob.enable_interop = true;
        ParallelInferenceEngine b(ob);
        DEBUG_EXPECT_TRUE(b.build_dag(cfg_b).ok());
        PostProcessConfig pc;
        pc.decoder = "none";
        b.set_postprocess_config(pc);
        fill_deterministic_weights(b);

        const Tensor in_b = make_cont_input(3, 128, 909u);
        auto w = b.predict(in_b);
        DEBUG_EXPECT_TRUE(w.ok() && w.value().ok);
        const uint64_t b_before = b.stats().continuation_nodes;
        const uint64_t noquota_before = core::get_intraop_continuation_stats().blocked_no_quota;
        auto r = b.predict(in_b);
        DEBUG_EXPECT_TRUE(r.ok() && r.value().ok);
        const auto cont_b = core::get_intraop_continuation_stats();
        print(MES::_inf,
              "<test_parallel_inference> T14 引擎 B（3 层链 @128，换配置）："
              "continuation_nodes 增量={} no_quota 增量={} inflight_now={} "
              "sections_now={} peak_granted={}",
              static_cast<unsigned long long>(b.stats().continuation_nodes - b_before),
              static_cast<unsigned long long>(cont_b.blocked_no_quota - noquota_before),
              cont_b.inflight_now, cont_b.sections_now, cont_b.peak_granted);

        // ② B 不能被 A 的残留饿死：必须拿到授予并真的走异步
        DEBUG_EXPECT_GT(b.stats().continuation_nodes - b_before,
                        static_cast<uint64_t>(0));
        DEBUG_EXPECT_GT(cont_b.peak_granted, 1);
        DEBUG_EXPECT_LE(cont_b.peak_inflight, cap);
        // 每次收妥后归零
        DEBUG_EXPECT_EQ(cont_b.inflight_now, 0);
        DEBUG_EXPECT_EQ(cont_b.sections_now, 0);
    }
    const auto after_b = core::get_intraop_continuation_stats();
    DEBUG_EXPECT_EQ(after_b.inflight_now, 0);
    DEBUG_EXPECT_EQ(after_b.sections_now, 0);
    DEBUG_EXPECT_EQ(after_b.quota_leaked_on_destroy, static_cast<uint64_t>(0));
}

// ==============================================================================
// T15（A3 归属辨清）：真实 office 37 节点图上，拒绝原因 × 算子种类的**计数矩阵**
//
// 存在意义：demo 真机日志给出 `reject_reason[grain]=252`，但一维账说不出「谁交的」。
// 上一轮归因给的是 concat（4 concat × 78 帧 = 312 上界），复核意见给的是 SPPF 内部
// 3 个 MaxPool 继承 hint（3 × 78 = 234）。两者都是**推理**，不是观测。
// 本用例在**同一张真实图**上把 decisions / reject_reason 再按 `intraop_op_kind` 切一刀，
// 用矩阵直接裁决；并顺带回答「每帧决策次数由谁构成」。
//
// 为什么**不用 demo**：demo 是交互菜单 + 真相机 + GUI（C5），本环境跑不起来，也不许改造。
// t13 已证明这份 37 节点配置能被 ConfigParser 读入并构造真实图，故本用例复用同一路径。
//
// 为什么跑**两档**（interop 开 / 关）：
//   · interop 开 = demo 的形态，但「哪个节点落在驱动线程、哪个落进池任务」由调度决定，
//     ⇒ 拒绝原因里会混入 `in_pool_task`（决策器第二道闸，与 grain 无关）；
//   · interop 关 = 全部节点在驱动线程执行 ⇒ 只有「规模/收益」类拒绝，归因不受调度抖动。
//   两档并列才能说清「grain 是算子属性」还是「grain 是线程归属的产物」。
//
// 本用例**只读计数**，不读任何计时（机器不空闲；计数字段是确定性的，不受负载影响）。
// ==============================================================================
namespace {

// 一档（interop 开/关）跑 N 帧并打印矩阵。返回 false = 帧执行失败（调用方断言）。
bool run_attribution_arm(const NetworkConfig& cfg, const char* tag, bool interop,
                         int frames, const Tensor& input) {
    using namespace AI::neural_network::core;

    ParallelInferenceEngine::Options opts;
    opts.enable_intraop_continuation = true;
    opts.enable_interop = interop;
    opts.max_concurrent_frames = 3;
    ParallelInferenceEngine v2(opts);
    if (!v2.build_dag(cfg).ok()) return false;
    PostProcessConfig pc;
    pc.decoder = "none";
    v2.set_postprocess_config(pc);
    fill_deterministic_weights(v2);

    // 预热一帧：唤醒池线程、让单线程成本探针与加速比窗先有样本（否则首帧全是 probe）。
    // 然后清零观测面，正式计数 —— 与本文件 t11/t13 同口径。
    auto warm = v2.predict(input);
    if (!warm.ok() || !warm.value().ok) return false;
    core::reset_intraop_sched_stats();

    for (int i = 0; i < frames; ++i) {
        const uint64_t before = get_intraop_sched_stats().decisions;
        auto r = v2.predict(input);
        if (!r.ok() || !r.value().ok) return false;
        // 逐帧增量：单帧决策次数是否恒定？（不恒定 ⇒ 「每帧 N 次」这个说法本身
        // 需要限定口径，否则用它做归因会得出错误结论）只打前 6 帧，避免刷屏。
        if (i < 6) {
            const uint64_t d = get_intraop_sched_stats().decisions - before;
            print(MES::_inf,
                  "<test_parallel_inference>   T15[{}] 帧 {}/{} 决策增量={}", tag, i + 1,
                  frames, static_cast<unsigned long long>(d));
        }
    }

    const auto st = get_intraop_sched_stats();
    constexpr size_t kKinds = static_cast<size_t>(intraop_op_kind::kinds);
    constexpr size_t kRejects = static_cast<size_t>(intraop_reject::kinds);
    static const char* const kKindName[] = {"conv2d", "pooling", "concat"};

    // ── 总量与每帧平均 ──
    print(MES::_inf,
          "<test_parallel_inference> T15[{}] 真实 37 节点图 × {} 帧：decisions={} "
          "parallel_calls={} rejected_calls={} rejected_degraded={}；"
          "每帧决策={:.2f} 每帧并行={:.2f} 每帧拒绝={:.2f}",
          tag, frames,
          static_cast<unsigned long long>(st.decisions),
          static_cast<unsigned long long>(st.parallel_calls),
          static_cast<unsigned long long>(st.rejected_calls),
          static_cast<unsigned long long>(st.rejected_degraded),
          static_cast<double>(st.decisions) / frames,
          static_cast<double>(st.parallel_calls) / frames,
          static_cast<double>(st.rejected_calls) / frames);

    // ── 决策次数按算子种类分解（答「每帧 N 次由谁构成」）──
    uint64_t decide_sum = 0;
    for (size_t k = 0; k < kKinds; ++k) decide_sum += st.decisions_by_kind[k];
    std::string decide_line;
    for (size_t k = 0; k < kKinds; ++k) {
        if (!decide_line.empty()) decide_line += " ";
        decide_line += std::string(kKindName[k]) + "=" +
                       std::to_string(st.decisions_by_kind[k]) +
                       std::string("（") +
                       std::to_string(static_cast<double>(st.decisions_by_kind[k]) / frames) +
                       "/帧）";
    }
    print(MES::_inf,
          "<test_parallel_inference> T15[{}] 决策归属 by_kind: {}｜行和={} 与 decisions={} "
          "一致={}",
          tag, decide_line, static_cast<unsigned long long>(decide_sum),
          static_cast<unsigned long long>(st.decisions),
          (decide_sum == st.decisions) ? "是" : "否（漏记！）");

    // ── 决策判据的**输入**（不是计时跑分，是计数/窗口均值）：回答「grain 为何是 grain」
    // 需要知道三类算子各自被采用的 unit_cost 与实测加速比 —— 这两者决定了
    // `grain_blocks = serial/kMinBlockWorkNs` 与 ⑤b 加速比闸门是否闭合。
    // 只读结构体里已有的聚合字段，不新增任何计时。
    {
        std::string uc, sp;
        for (size_t k = 0; k < kKinds; ++k) {
            if (!uc.empty()) uc += " ";
            if (!sp.empty()) sp += " ";
            uc += std::string(kKindName[k]) + "=" + std::to_string(st.unit_cost_ns[k]);
            sp += std::string(kKindName[k]) + "=" + std::to_string(st.speedup_mean[k]);
        }
        const auto tune = core::intraop_sched_tuning();
        print(MES::_inf,
              "<test_parallel_inference> T15[{}] 判据输入：unit_cost_ns[ns/单位工作] {}｜"
              "speedup_mean {}｜常量 kMinBlockWorkNs={:.0f} kSafetyFactor={:.2f} "
              "kMinSpeedup={:.2f} overhead_ns={:.1f}",
              tag, uc, sp, tune.min_block_work_ns, tune.safety_factor, tune.min_speedup,
              st.overhead_ns);
    }

    // ── 拒绝原因 × 算子种类矩阵：**非零行才打印**（零行会把输出淹掉，且无信息量）──
    print(MES::_inf,
          "<test_parallel_inference> T15[{}] 拒绝矩阵（行=原因，列=算子种类；只列非零行，"
          "每行附 reject_reason 原值供比对）：", tag);
    uint64_t reject_sum = 0;
    for (size_t r = 0; r < kRejects; ++r) {
        if (st.reject_reason[r] == 0) continue;
        reject_sum += st.reject_reason[r];
        uint64_t row_sum = 0;
        std::string cells;
        for (size_t k = 0; k < kKinds; ++k) {
            row_sum += st.reject_reason_by_kind[r][k];
            if (!cells.empty()) cells += " ";
            cells += std::string(kKindName[k]) + "=" +
                     std::to_string(st.reject_reason_by_kind[r][k]);
        }
        print(MES::_inf,
              "<test_parallel_inference>   reject_by_kind[{:>2}] {:<14} | {} | 行和={} "
              "reject_reason[{}]={} 一致={} 占拒绝总数={:.1f}%",
              r, intraop_reject_name(static_cast<intraop_reject>(r)), cells,
              static_cast<unsigned long long>(row_sum), r,
              static_cast<unsigned long long>(st.reject_reason[r]),
              (row_sum == st.reject_reason[r]) ? "是" : "否（漏记！）",
              (st.rejected_calls > 0)
                  ? 100.0 * static_cast<double>(st.reject_reason[r]) /
                        static_cast<double>(st.rejected_calls)
                  : 0.0);
    }
    print(MES::_inf,
          "<test_parallel_inference> T15[{}] 矩阵闭合：Σ reject_reason={} 与 "
          "rejected_calls={} 一致={}（含 rejected_degraded={}）",
          tag, static_cast<unsigned long long>(reject_sum),
          static_cast<unsigned long long>(st.rejected_calls),
          (reject_sum == st.rejected_calls) ? "是" : "否（见 rejected_degraded）",
          static_cast<unsigned long long>(st.rejected_degraded));

    // ── 断言（矩阵自身的一致性 —— 这是「可证观测面」的判据，不是数值期望）──
    // ① 两处累加严格同源 ⇒ 行和必须恒等于一维账；不等即「新增观测面漏记」。
    for (size_t r = 0; r < kRejects; ++r) {
        uint64_t row_sum = 0;
        for (size_t k = 0; k < kKinds; ++k) row_sum += st.reject_reason_by_kind[r][k];
        DEBUG_EXPECT_EQ(row_sum, st.reject_reason[r]);
    }
    // ② 决策按种类分解必须无漏：Σ = decisions
    DEBUG_EXPECT_EQ(decide_sum, st.decisions);
    DEBUG_EXPECT_GT(st.decisions, static_cast<uint64_t>(0));
    return true;
}

} // namespace

DEBUG_TEST_F(parallel_inference_fixture, t15_continuation_reject_attribution) {
    DEBUG_EXPECT_TRUE(ensure_pool());

    // 配置路径与 t13 同口径（编译期 SOURCE_DIR；资产缺失时明确 SKIP，不静默通过）
    const std::string cfg_path = std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office-old/"
        "yolov8n-office-old_config.json";
    std::error_code ec;
    if (!std::filesystem::exists(cfg_path, ec)) {
        print(MES::_war,
              "<test_parallel_inference> T15 跳过：office 配置不存在 path={}", cfg_path);
        return;
    }
    std::ifstream ifs(cfg_path, std::ios::binary);
    if (!ifs) {
        print(MES::_war, "<test_parallel_inference> T15 跳过：无法打开 {}", cfg_path);
        return;
    }
    std::string text((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
    auto parsed = ConfigParser::parse_json(text);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    const NetworkConfig cfg = parsed.value();

    // 图结构事实核对：与 t13 同一前提（资产变了就显式失败，而不是静默换图）
    size_t conv_count = 0;
    size_t concat_count = 0;
    size_t sppf_count = 0;
    size_t c2f_count = 0;
    for (const auto& op : cfg.operators) {
        if (op.type == "conv2d") ++conv_count;
        if (op.type == "concat") ++concat_count;
        if (op.type == "sppf") ++sppf_count;
        if (op.type == "c2f") ++c2f_count;
    }
    print(MES::_inf,
          "<test_parallel_inference> T15 office 图：节点数={} conv2d={} concat={} sppf={} c2f={}",
          cfg.operators.size(), conv_count, concat_count, sppf_count, c2f_count);
    DEBUG_EXPECT_EQ(cfg.operators.size(), static_cast<size_t>(37));
    DEBUG_EXPECT_EQ(concat_count, static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(sppf_count, static_cast<size_t>(1));

    // 24 帧：每帧 48 个决策量级的图 ⇒ 千级样本，统计稳定；@96 小输入保证 CPU 跑得动。
    // @640 档另跑 12 帧：demo 的 k_input_size 就是 640，而 grain 判据依赖「工作量 /
    // unit_cost」⇒ **输入尺寸会改变 grain 的归属**（小图 conv2d 小，大图 conv2d 大）。
    // 不跑 640 就无法把本矩阵与 demo 日志的 grain=252 摆在同一个尺寸口径上比较。
    const Tensor input96 = make_cont_input(3, 96, 2024u);
    constexpr int kFrames = 24;

    // 档 A（demo 形态）：interop 开 —— 部分节点落进池任务，拒绝里会混入 in_pool_task
    DEBUG_EXPECT_TRUE(run_attribution_arm(cfg, "interop=on @96", true, kFrames, input96));
    // 档 B（归因干净形态）：interop 关 —— 全部节点在驱动线程，剔除线程归属的干扰
    DEBUG_EXPECT_TRUE(run_attribution_arm(cfg, "interop=off @96", false, kFrames, input96));

    // 档 C：**与 demo 同尺寸**（640），interop 开。「grain 由谁产生」在这一档才有
    // 与真机日志同口径的可比性 —— 尺寸变了，grain 的归属也可能整体换边。
    const Tensor input640 = make_cont_input(3, 640, 2024u);
    constexpr int kFrames640 = 12;
    DEBUG_EXPECT_TRUE(run_attribution_arm(cfg, "interop=on @640", true, kFrames640, input640));
}

// main 入口
int main(int argc, char** argv) {
    // 应用 init 解析出的 config（含 --debug_filter）：t4 修复轮的 ≥20 次单测连跑需要
    // 「只跑 t4」的确定性入口；无参运行时 config 为空，行为与直接 run_all_tests() 一致。
    auto cfg = debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests(cfg);
}
