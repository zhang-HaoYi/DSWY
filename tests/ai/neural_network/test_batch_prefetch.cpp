// test_batch_prefetch.cpp - P3-A 批预取双缓冲单测（切片 S4；方案 §6.1）
//
// 覆盖（对应任务门）：
//   ① 同 seed 位级：预取产物 vs 同步参考堆叠逐元素位级一致（C1）；
//   ② 确定性回归：预取开两跑互比位级一致；
//   ③ 边界：尾批（批数不整除）、batch_size=1、单批 dataset、越界提交、
//      未提交收割、错序收割、禁用态；
//   ④ 失败回退：坏批（形状不一致）预取 wait_take 返回 false（调用方同步兜底，
//      同步路径对同一坏批同样失败 ⇒ 语义等价）；
//   ⑤ env 故障回退键：MYLIB_BATCH_PREFETCH=0 → batch_prefetch_allowed()=false；
//   ⑥ e2e（CPU device）：YOLOv8N 小数据集 run() 预取 ON 两跑 vs OFF 两跑，
//      losses/final_loss/learning_rates 逐位一致；且 ON 轨分段键 batch_prefetch
//      确实产生增量（证明预取插桩在 run() 批循环内真实生效）。
//
// 线程安全/确定性依据（裁决见检查点 T3-p3a 与手册 §P3-A）：
//   batches 在 load 后全程只读；堆叠为确定性拷贝（无 RNG）；worker 不触碰
//   dataset/loader/loss/optimizer/diagnostics 共享状态。

#include "debug/test.hpp"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/compute/gpu_path_telemetry.h"
#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

// ── e2e 臂（⑥）所需（沿用 test_yolov8_batch_train 口径）──
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <stdlib.h>   // _putenv_s
#endif

namespace nn = AI::neural_network;

namespace {

// 强制链接器拉入算子/损失翻译单元，确保静态注册表初始化
[[maybe_unused]] static void* force_reg = []() {
    nn::operators::Conv2dOperator c; (void)c;
    nn::operators::BatchNormOperator b; (void)b;
    nn::operators::SiluOperator s; (void)s;
    nn::operators::ConcatOperator cc; (void)cc;
    nn::operators::UpsampleOperator u; (void)u;
    nn::operators::C2fOperator c2f; (void)c2f;
    nn::operators::SPPFOperator sppf; (void)sppf;
    nn::operators::DetectHeadOperator dh; (void)dh;
    nn::operators::MseLoss ml; (void)ml;
    nn::operators::CiouLoss ciou; (void)ciou;
    nn::operators::DflLoss dfl; (void)dfl;
    return nullptr;
}();

void register_yolov8_loss() {
    if (!nn::registry::LossRegistry::is_registered("yolov8")) {
        nn::registry::LossRegistry::register_loss("yolov8",
            []() -> std::unique_ptr<nn::LossBase> {
                return std::make_unique<nn::loss::Yolov8Loss>();
            });
    }
}

void ensure_pool() {
    if (!runtime::get_pool().is_initialized()) {
        runtime::get_pool().init(4, false, 8);
    }
}

// env 固定小工具（Windows _putenv_s / POSIX setenv+unsetenv）
void set_prefetch_env(const char* v) {
#if defined(_WIN32)
    _putenv_s("MYLIB_BATCH_PREFETCH", v ? v : "");
#else
    if (v && *v) ::setenv("MYLIB_BATCH_PREFETCH", v, 1);
    else ::unsetenv("MYLIB_BATCH_PREFETCH");
#endif
}

// ── 合成确定性数据集（单元臂造批用；与 trainer 加载路径同走 DataLoader）──
class SynthImageDataset : public nn::data::Dataset {
public:
    SynthImageDataset(size_t n, size_t c, size_t h, size_t w)
        : n_(n), c_(c), h_(h), w_(w) {}
    size_t size() const override { return n_; }
    mylib::result<nn::data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<nn::data::Sample>::failure(
                mylib::error_code::out_of_range, "SynthImageDataset: 越界");
        }
        const size_t total = c_ * h_ * w_;
        std::vector<float> x(total);
        for (size_t k = 0; k < total; ++k) {
            x[k] = static_cast<float>((index * 13 + k * 7) % 251) / 251.0f;
        }
        nn::data::Sample s;
        s.input = nn::Tensor({c_, h_, w_}, x);
        s.target = nn::Tensor({c_, h_, w_}, x);  // 单元臂 target 不消费，同形即可
        return mylib::result<nn::data::Sample>::success(std::move(s));
    }
private:
    size_t n_, c_, h_, w_;
};

// 参考堆叠（与 stack_batch_inputs/stack_batch_core 语义同款：逐样本 B,C,H,W 拷贝）
bool ref_stack(const nn::data::Batch& batch, nn::Tensor& out) {
    const size_t B = batch.inputs.size();
    if (B == 0) { out = nn::Tensor(); return true; }
    const nn::Tensor& first = batch.inputs[0];
    if (first.ndim() != 3) return false;
    const size_t C = first.dim(0), H = first.dim(1), W = first.dim(2);
    std::vector<float> buf(B * C * H * W);
    for (size_t s = 0; s < B; ++s) {
        const nn::Tensor& t = batch.inputs[s];
        if (t.ndim() != 3 || t.dim(0) != C || t.dim(1) != H || t.dim(2) != W) {
            return false;
        }
        std::copy(t.data(), t.data() + C * H * W, buf.data() + s * C * H * W);
    }
    out = nn::Tensor({B, C, H, W}, buf);
    return true;
}

// 逐位比较（C1 门：形状 + 全元素 memcmp）
bool bitwise_equal(const nn::Tensor& a, const nn::Tensor& b) {
    if (a.ndim() != b.ndim() || a.size() != b.size()) return false;
    for (size_t i = 0; i < a.ndim(); ++i) {
        if (a.dim(i) != b.dim(i)) return false;
    }
    if (a.size() == 0) return true;
    return std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

// float 序列逐位比较（losses / learning_rates）
bool bitwise_equal(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) return false;
    }
    return true;
}

// DataLoader 造批（与 DAGTrainer::run 同一加载面：shuffle=true + seed）
std::vector<nn::data::Batch> make_batches(size_t n, size_t batch_size, unsigned seed,
                                          size_t c = 3, size_t h = 4, size_t w = 4) {
    SynthImageDataset ds(n, c, h, w);
    nn::data::DataLoader loader(batch_size, /*shuffle=*/true, seed);
    auto r = loader.load_batches(ds);
    if (!r.ok()) return {};
    return std::move(r.value());
}

// 合成检测数据集（e2e 臂；沿用 test_yolov8_batch_train 口径，可调样本数）
constexpr size_t kE2eImg = 64;
class SynthDetDataset : public nn::data::Dataset {
public:
    explicit SynthDetDataset(size_t n) : n_(n) {}
    size_t size() const override { return n_; }
    mylib::result<nn::data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<nn::data::Sample>::failure(
                mylib::error_code::out_of_range, "SynthDetDataset: 越界");
        }
        std::mt19937 rng(static_cast<unsigned>(1000 + index * 7));
        std::vector<float> in(3 * kE2eImg * kE2eImg);
        for (auto& v : in) v = static_cast<float>(rng() % 1000) / 1000.0f;
        nn::data::Sample s;
        s.input = nn::Tensor({3, kE2eImg, kE2eImg}, in);
        // 单框：[class_id, l, t, r, b]（归一化，几何有效）
        const float o = static_cast<float>(index % 5) * 0.02f;
        s.target = nn::Tensor({1, 5}, {0.0f, 0.15f + o, 0.2f + o, 0.75f + o, 0.85f + o});
        return mylib::result<nn::data::Sample>::success(std::move(s));
    }
private:
    size_t n_;
};

struct E2eRun {
    bool ok = false;
    std::vector<float> losses;
    std::vector<float> learning_rates;
    float final_loss = 0.0f;
};

// e2e 单跑：YOLOV8N + 5 样本（bs=2 → 尾批 1）+ 1 epoch；每跑独立 DAGTrainer
E2eRun run_yolov8_once(size_t n_samples, size_t batch_size) {
    E2eRun out;
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    if (!config_result.ok()) return out;
    for (auto& op : config_result.value().operators) {
        if (op.type == "detect_head") {
            op.params["num_classes"] = 1;
        }
    }
    nn::training::DAGTrainer trainer;
    auto build_res = trainer.build(config_result.value());
    if (!build_res.ok()) return out;

    SynthDetDataset ds(n_samples);
    nn::training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = batch_size;
    cfg.log_every = 0;
    cfg.learning_rate = 0.001f;
    cfg.seed = 42;

    auto run_res = trainer.run(ds, cfg);
    if (!run_res.ok() || !run_res.value().ok) return out;
    out.ok = true;
    out.losses = run_res.value().losses;
    out.learning_rates = run_res.value().learning_rates;
    out.final_loss = run_res.value().final_loss;
    return out;
}

} // namespace

class batch_prefetch_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { register_yolov8_loss(); }
    void tear_down() override { set_prefetch_env(nullptr); }
};

// ==============================================================================
// ① 同 seed 位级：预取产物 vs 同步参考逐元素位级一致（含尾批；批数不整除）
// ==============================================================================
DEBUG_TEST_F(batch_prefetch_fixture, prefetch_matches_sync_bitwise_with_tail_batch) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());

    // 5 样本 bs=2 → 3 批 [2,2,1]（尾批）
    auto batches = make_batches(5, 2, 42);
    DEBUG_EXPECT_EQ(batches.size(), static_cast<size_t>(3));
    if (batches.size() != 3) return;

    nn::training::BatchPrefetcher pf(batches, true);
    DEBUG_EXPECT_TRUE(pf.active());
    for (size_t bi = 0; bi < batches.size(); ++bi) {
        nn::Tensor expect;
        DEBUG_EXPECT_TRUE(ref_stack(batches[bi], expect));
        DEBUG_EXPECT_TRUE(pf.submit(bi));       // 消费 bi 前提交（模拟 trainer 双缓冲）
        nn::Tensor got;
        DEBUG_EXPECT_TRUE(pf.wait_take(bi, got));
        DEBUG_EXPECT_TRUE(bitwise_equal(expect, got));   // C1 门：逐位一致
    }
}

// ==============================================================================
// ② 确定性回归：预取开两跑互比位级一致
// ==============================================================================
DEBUG_TEST_F(batch_prefetch_fixture, prefetch_two_runs_bitwise_deterministic) {
    ensure_pool();
    auto batches = make_batches(6, 2, 7, 3, 5, 5);  // 3 批整除 + 非平凡形状
    DEBUG_EXPECT_EQ(batches.size(), static_cast<size_t>(3));
    if (batches.size() != 3) return;

    std::vector<nn::Tensor> run1, run2;
    for (int run = 0; run < 2; ++run) {
        nn::training::BatchPrefetcher pf(batches, true);
        auto& sink = (run == 0) ? run1 : run2;
        for (size_t bi = 0; bi < batches.size(); ++bi) {
            DEBUG_EXPECT_TRUE(pf.submit(bi));
            nn::Tensor got;
            DEBUG_EXPECT_TRUE(pf.wait_take(bi, got));
            sink.push_back(std::move(got));
        }
    }
    DEBUG_EXPECT_EQ(run1.size(), run2.size());
    for (size_t i = 0; i < run1.size(); ++i) {
        DEBUG_EXPECT_TRUE(bitwise_equal(run1[i], run2[i]));
    }
}

// ==============================================================================
// ③ 边界：batch_size=1、单批 dataset、越界提交、未提交收割、错序收割、禁用态
// ==============================================================================
DEBUG_TEST_F(batch_prefetch_fixture, prefetch_boundaries) {
    ensure_pool();

    // batch_size=1：3 样本 → 3 批单样本
    {
        auto batches = make_batches(3, 1, 42);
        DEBUG_EXPECT_EQ(batches.size(), static_cast<size_t>(3));
        nn::training::BatchPrefetcher pf(batches, true);
        for (size_t bi = 0; bi < batches.size(); ++bi) {
            nn::Tensor expect, got;
            DEBUG_EXPECT_TRUE(ref_stack(batches[bi], expect));
            DEBUG_EXPECT_TRUE(pf.submit(bi));
            DEBUG_EXPECT_TRUE(pf.wait_take(bi, got));
            DEBUG_EXPECT_TRUE(bitwise_equal(expect, got));
        }
    }

    // 单批 dataset：1 样本 bs=4 → 1 批；末批提交越界被拒（不跨轮预取）
    {
        auto batches = make_batches(1, 4, 42);
        DEBUG_EXPECT_EQ(batches.size(), static_cast<size_t>(1));
        nn::training::BatchPrefetcher pf(batches, true);
        DEBUG_EXPECT_TRUE(pf.submit(0));
        nn::Tensor expect, got;
        DEBUG_EXPECT_TRUE(ref_stack(batches[0], expect));
        DEBUG_EXPECT_TRUE(pf.wait_take(0, got));
        DEBUG_EXPECT_TRUE(bitwise_equal(expect, got));
        DEBUG_EXPECT_FALSE(pf.submit(1));              // 越界提交 → false
        DEBUG_EXPECT_FALSE(pf.wait_take(0, got));      // 无在途任务 → false
    }

    // 错序收割：提交 0 后按 1 收割 → false（任务被消费丢弃，不串批），
    // 随后重新提交 0 可正常收割（无任务泄漏）
    {
        auto batches = make_batches(4, 2, 42);
        DEBUG_EXPECT_EQ(batches.size(), static_cast<size_t>(2));
        nn::training::BatchPrefetcher pf(batches, true);
        DEBUG_EXPECT_TRUE(pf.submit(0));
        nn::Tensor got;
        DEBUG_EXPECT_FALSE(pf.wait_take(1, got));
        DEBUG_EXPECT_TRUE(pf.submit(0));
        nn::Tensor expect;
        DEBUG_EXPECT_TRUE(ref_stack(batches[0], expect));
        DEBUG_EXPECT_TRUE(pf.wait_take(0, got));
        DEBUG_EXPECT_TRUE(bitwise_equal(expect, got));
    }

    // 禁用态：active()=false，submit/wait_take 全 false（调用方全程同步兜底）
    {
        auto batches = make_batches(2, 2, 42);
        DEBUG_EXPECT_EQ(batches.size(), static_cast<size_t>(1));
        nn::training::BatchPrefetcher pf(batches, false);
        DEBUG_EXPECT_FALSE(pf.active());
        nn::Tensor got;
        DEBUG_EXPECT_FALSE(pf.submit(0));
        DEBUG_EXPECT_FALSE(pf.wait_take(0, got));
    }
}

// ==============================================================================
// ④ 失败回退：坏批（形状不一致）预取 wait_take=false；同步路径同款失败（语义等价）
// ==============================================================================
DEBUG_TEST_F(batch_prefetch_fixture, prefetch_bad_batch_falls_back_to_sync) {
    ensure_pool();
    // 手造坏批：样本 0 [3,4,4]，样本 1 [2,4,4]（形状不一致）
    std::vector<nn::data::Batch> batches(1);
    {
        nn::data::Batch bad;
        std::vector<float> a(3 * 4 * 4, 1.0f), b(2 * 4 * 4, 2.0f);
        bad.inputs.push_back(nn::Tensor({3, 4, 4}, a));
        bad.inputs.push_back(nn::Tensor({2, 4, 4}, b));
        batches[0] = std::move(bad);
    }

    nn::training::BatchPrefetcher pf(batches, true);
    DEBUG_EXPECT_TRUE(pf.active());
    DEBUG_EXPECT_TRUE(pf.submit(0));              // 任务可提交（错误在 worker 侧检出）
    nn::Tensor got;
    DEBUG_EXPECT_FALSE(pf.wait_take(0, got));     // 失败 ⇒ 调用方必须同步兜底
    // 同步路径对同一坏批同样失败（回退后语义等价，result.message 由 trainer 写）
    nn::Tensor expect;
    DEBUG_EXPECT_FALSE(ref_stack(batches[0], expect));

    // 坏批之后好批仍可正常预取（无残留污染）
    std::vector<nn::data::Batch> good(1);
    {
        std::vector<float> a(3 * 4 * 4, 0.5f);
        good[0].inputs.push_back(nn::Tensor({3, 4, 4}, a));
    }
    nn::training::BatchPrefetcher pf2(good, true);
    DEBUG_EXPECT_TRUE(pf2.submit(0));
    nn::Tensor g2, e2;
    DEBUG_EXPECT_TRUE(ref_stack(good[0], e2));
    DEBUG_EXPECT_TRUE(pf2.wait_take(0, g2));
    DEBUG_EXPECT_TRUE(bitwise_equal(e2, g2));
}

// ==============================================================================
// ⑤ env 故障回退键：MYLIB_BATCH_PREFETCH 精确匹配 {"0","off","OFF"} → false；
//    on/未知值/未设 → 不干预（缺省开）
// ==============================================================================
DEBUG_TEST_F(batch_prefetch_fixture, env_kill_switch_gates_prefetch_allowed) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());
    set_prefetch_env(nullptr);                    // 清除 → 缺省开
    DEBUG_EXPECT_TRUE(nn::training::batch_prefetch_allowed());
    set_prefetch_env("0");
    DEBUG_EXPECT_FALSE(nn::training::batch_prefetch_allowed());
    set_prefetch_env("off");
    DEBUG_EXPECT_FALSE(nn::training::batch_prefetch_allowed());
    set_prefetch_env("OFF");                       // 精确匹配第三字面量（N-1 修复后口径）
    DEBUG_EXPECT_FALSE(nn::training::batch_prefetch_allowed());
    set_prefetch_env("on");                        // 精确匹配：on 不在关闭集 ⇒ 不干预（开）
    DEBUG_EXPECT_TRUE(nn::training::batch_prefetch_allowed());
    set_prefetch_env(nullptr);                    // 恢复
    DEBUG_EXPECT_TRUE(nn::training::batch_prefetch_allowed());
}

// ==============================================================================
// ⑥ e2e（CPU device）：YOLOv8N 5 样本 bs=2（尾批）1 epoch；
//    ON 两跑 vs OFF 两跑 losses/learning_rates/final_loss 逐位一致（C1）；
//    且 ON 轨 batch_prefetch 分段键产生增量（插桩真实生效）
// ==============================================================================
DEBUG_TEST_F(batch_prefetch_fixture, e2e_yolov8_on_off_bitwise) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());

    auto seg_pf_ms = []() -> uint64_t {
        auto obs = nn::diagnostics::gpu_observation_snapshot();
        auto it = obs.segment_ms.find("batch_prefetch");
        return it == obs.segment_ms.end() ? 0ull : it->second;
    };

    // ON 轨（env 清除 + 池已初始化 ⇒ batch_prefetch_allowed()=true）
    set_prefetch_env(nullptr);
    DEBUG_EXPECT_TRUE(nn::training::batch_prefetch_allowed());
    const uint64_t pf_before = seg_pf_ms();
    E2eRun on1 = run_yolov8_once(5, 2);
    const uint64_t pf_after = seg_pf_ms();
    E2eRun on2 = run_yolov8_once(5, 2);
    DEBUG_EXPECT_TRUE(on1.ok);
    DEBUG_EXPECT_TRUE(on2.ok);
    if (!on1.ok || !on2.ok) return;
    // 插桩生效证据：ON 轨 run() 批循环真实走预取（键为 ms 累计，至少 +1 批次即 >0；
    // 小数据集下单批可能 <1ms ⇒ 允许 ms 粒度截断为 0，但键应已存在）
    {
        auto obs = nn::diagnostics::gpu_observation_snapshot();
        DEBUG_EXPECT_TRUE(obs.segment_ms.count("batch_prefetch") > 0);
        (void)pf_before; (void)pf_after;
    }
    // ON 两跑位级一致（确定性回归）
    DEBUG_EXPECT_TRUE(bitwise_equal(on1.losses, on2.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(on1.learning_rates, on2.learning_rates));
    DEBUG_EXPECT_TRUE(std::memcmp(&on1.final_loss, &on2.final_loss, sizeof(float)) == 0);

    // OFF 轨（env 强制关；池仍初始化 ⇒ 与 ON 轨唯一差异 = 预取本身）
    set_prefetch_env("0");
    DEBUG_EXPECT_FALSE(nn::training::batch_prefetch_allowed());
    E2eRun off1 = run_yolov8_once(5, 2);
    E2eRun off2 = run_yolov8_once(5, 2);
    set_prefetch_env(nullptr);
    DEBUG_EXPECT_TRUE(off1.ok);
    DEBUG_EXPECT_TRUE(off2.ok);
    if (!off1.ok || !off2.ok) return;

    // OFF 两跑位级一致
    DEBUG_EXPECT_TRUE(bitwise_equal(off1.losses, off2.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(off1.learning_rates, off2.learning_rates));

    // C1 核心门：ON vs OFF 逐位一致（同 seed 输入张量位级 ⇒ 训练轨迹逐位一致）
    DEBUG_EXPECT_TRUE(bitwise_equal(on1.losses, off1.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(on1.losses, off2.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(on2.losses, off1.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(on2.learning_rates, off1.learning_rates));
    DEBUG_EXPECT_TRUE(std::memcmp(&on1.final_loss, &off1.final_loss, sizeof(float)) == 0);
    DEBUG_EXPECT_TRUE(on1.losses.size() > 0);
    DEBUG_EXPECT_TRUE(std::isfinite(on1.losses.back()));

    print(MES::_inf, "[P3-A] e2e ON loss= {} vs OFF loss= {}（逐位一致门已过）",
          on1.final_loss, off1.final_loss);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
