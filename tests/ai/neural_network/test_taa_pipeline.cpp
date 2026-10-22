// test_taa_pipeline.cpp - P3-B 批内 TAA 前半流水单测（切片 S4 后半；方案 §6.2）
//
// 覆盖（对应任务门）：
//   ① 同 seed 位级：流水开（env 清除）两跑 vs 流水关（env=0）两跑，
//      losses/learning_rates/final_loss 逐位 memcmp 一致（C1；选型 A 并行段位级中性）；
//   ② 路径覆盖：sample 缺省路径（denom_scope 缺省）与 two_pass 路径
//      （denom_scope="batch"，loss 白名单既有键）都过位级门；
//   ③ nb==1 路径零变化：batch_size=1（全批单样本）ON vs OFF 逐位一致；
//   ④ env 故障回退键精确匹配：MYLIB_TAA_PIPELINE=0/off/OFF →
//      taa_pipeline_allowed()=false；"on"/未知值/未设 → 不干预（缺省开）；
//   ⑤ 池面降级：池任务内（in_pool_task）→ false（同步兜底）；进程启动时池未
//      初始化 → false（main() 头检）；
//   ⑥ e2e（CPU device）：YOLOv8N 5 样本 bs=2（尾批 1）1 epoch ON/OFF 全位级门
//      + 流水确实激活（total_per=5460 ≥ 阈值，nb=2 批走池任务清洗）——经
//      taa_pipeline_pool_clean_count() 硬断言（nb>1 e2e 臂 ON>0、env=off 臂==0），
//      杜绝流水空转仍绿的通过风险（P2-1 修复）。
//
// 并行安全依据（裁决见检查点 t4-p3b 与手册 §P3-B）：
//   清洗任务只读各自梯度缓冲（gradient 返回新分配 Tensor，所有权移交）+ 写
//   grad_all 不相交区间；compute/assign/Σ 累加与 gradient 调用保持主线程串行
//   （C6：CQGLW 状态机跨样本串行推进，每样本每步恰 1 次 assign）。

#include "debug/test.hpp"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/tensor.h"
#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

// ── e2e 臂（⑥）所需（沿用 test_yolov8_batch_train / test_batch_prefetch 口径）──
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
void set_taa_env(const char* v) {
#if defined(_WIN32)
    _putenv_s("MYLIB_TAA_PIPELINE", v ? v : "");
#else
    if (v && *v) ::setenv("MYLIB_TAA_PIPELINE", v, 1);
    else ::unsetenv("MYLIB_TAA_PIPELINE");
#endif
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

// e2e 单跑：YOLOV8N + 5 样本 + 1 epoch；每跑独立 DAGTrainer。
// two_pass=true ⇒ loss 白名单既有键 denom_scope="batch"（批级分母两遍协议）。
E2eRun run_yolov8_once(size_t n_samples, size_t batch_size, bool two_pass = false) {
    E2eRun out;
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    if (!config_result.ok()) return out;
    for (auto& op : config_result.value().operators) {
        if (op.type == "detect_head") {
            op.params["num_classes"] = 1;
        }
    }
    if (two_pass) {
        config_result.value().loss.params["denom_scope"] = std::string("batch");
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

// float 序列逐位比较（losses / learning_rates）
bool bitwise_equal(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) return false;
    }
    return true;
}

// ON（流水开）/ OFF（env 强制关）双跑协议：返回前已做全位级断言
struct PipeRuns {
    bool ok = false;
    E2eRun on1, on2, off1, off2;
    size_t on_clean_count = 0;   // P3-B 流水激活探针：ON 臂池任务清洗计数
    size_t off_clean_count = 0;  // env=off 臂：流水不激活 ⇒ 必须为 0
};

PipeRuns run_on_off(size_t n_samples, size_t batch_size, bool two_pass) {
    PipeRuns r;
    set_taa_env(nullptr);                       // ON：池已初始化 ⇒ allowed()=true
    nn::training::taa_pipeline_pool_clean_reset();
    r.on1 = run_yolov8_once(n_samples, batch_size, two_pass);
    r.on2 = run_yolov8_once(n_samples, batch_size, two_pass);
    r.on_clean_count = nn::training::taa_pipeline_pool_clean_count();
    set_taa_env("0");                           // OFF：唯一差异 = 流水本身
    nn::training::taa_pipeline_pool_clean_reset();
    r.off1 = run_yolov8_once(n_samples, batch_size, two_pass);
    r.off2 = run_yolov8_once(n_samples, batch_size, two_pass);
    r.off_clean_count = nn::training::taa_pipeline_pool_clean_count();
    set_taa_env(nullptr);
    r.ok = r.on1.ok && r.on2.ok && r.off1.ok && r.off2.ok;
    return r;
}

// 全位级门（①②③⑥ 共用；断言经全局记录上下文，无需 fixture 实例）
void expect_all_bitwise(const PipeRuns& r) {
    DEBUG_EXPECT_TRUE(r.ok);
    if (!r.ok) return;
    // P3-B 激活探针（env=off 臂）：流水绝不激活 ⇒ 池任务清洗计数恒为 0
    DEBUG_EXPECT_TRUE(r.off_clean_count == 0);
    // ON 两跑确定性
    DEBUG_EXPECT_TRUE(bitwise_equal(r.on1.losses, r.on2.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(r.on1.learning_rates, r.on2.learning_rates));
    DEBUG_EXPECT_TRUE(std::memcmp(&r.on1.final_loss, &r.on2.final_loss, sizeof(float)) == 0);
    // OFF 两跑确定性
    DEBUG_EXPECT_TRUE(bitwise_equal(r.off1.losses, r.off2.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(r.off1.learning_rates, r.off2.learning_rates));
    // C1 核心门：ON vs OFF 全组合逐位一致
    DEBUG_EXPECT_TRUE(bitwise_equal(r.on1.losses, r.off1.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(r.on1.losses, r.off2.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(r.on2.losses, r.off1.losses));
    DEBUG_EXPECT_TRUE(bitwise_equal(r.on1.learning_rates, r.off1.learning_rates));
    DEBUG_EXPECT_TRUE(bitwise_equal(r.on2.learning_rates, r.off2.learning_rates));
    DEBUG_EXPECT_TRUE(std::memcmp(&r.on1.final_loss, &r.off1.final_loss, sizeof(float)) == 0);
    DEBUG_EXPECT_TRUE(std::memcmp(&r.on2.final_loss, &r.off2.final_loss, sizeof(float)) == 0);
    DEBUG_EXPECT_TRUE(r.on1.losses.size() > 0);
    DEBUG_EXPECT_TRUE(std::isfinite(r.on1.losses.back()));
}

} // namespace

class taa_pipeline_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { register_yolov8_loss(); }
    void tear_down() override { set_taa_env(nullptr); }
};

// ==============================================================================
// ④ env 故障回退键：MYLIB_TAA_PIPELINE 精确匹配 {"0","off","OFF"} → false；
//    on/未知值/未设 → 不干预（缺省开）
// ==============================================================================
DEBUG_TEST_F(taa_pipeline_fixture, env_kill_switch_gates_taa_pipeline_allowed) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());
    set_taa_env(nullptr);                    // 清除 → 缺省开
    DEBUG_EXPECT_TRUE(nn::training::taa_pipeline_allowed());
    set_taa_env("0");
    DEBUG_EXPECT_FALSE(nn::training::taa_pipeline_allowed());
    set_taa_env("off");
    DEBUG_EXPECT_FALSE(nn::training::taa_pipeline_allowed());
    set_taa_env("OFF");                      // 精确匹配第三字面量
    DEBUG_EXPECT_FALSE(nn::training::taa_pipeline_allowed());
    set_taa_env("on");                       // 精确匹配：on 不在关闭集 ⇒ 不干预（开）
    DEBUG_EXPECT_TRUE(nn::training::taa_pipeline_allowed());
    set_taa_env("garbage");                  // 未知值同样不干预
    DEBUG_EXPECT_TRUE(nn::training::taa_pipeline_allowed());
    set_taa_env(nullptr);                    // 恢复
    DEBUG_EXPECT_TRUE(nn::training::taa_pipeline_allowed());
}

// ==============================================================================
// ⑤ 池面降级：池任务内（in_pool_task 嵌套）→ false（同步兜底，gemm_mt/P3-A 同款）
// ==============================================================================
DEBUG_TEST_F(taa_pipeline_fixture, in_pool_task_degrades_to_serial) {
    ensure_pool();
    set_taa_env(nullptr);
    DEBUG_EXPECT_TRUE(nn::training::taa_pipeline_allowed());   // 主线程：开
    bool allowed_in_pool = true;
    auto tok = runtime::get_pool().submit([&allowed_in_pool]() {
        allowed_in_pool = nn::training::taa_pipeline_allowed();
    });
    tok.get();
    DEBUG_EXPECT_FALSE(allowed_in_pool);     // 池任务内嵌套 ⇒ 关（防过载）
}

// ==============================================================================
// ② sample 缺省路径（denom_scope 缺省）e2e ON/OFF 全位级门
//    （5 样本 bs=2 → 批 [2,2,1]：nb=2 批走流水清洗，尾批 nb==1 走零改动路径；
//     total_per=5460 ≥ kTaaPipeMinElems ⇒ 流水真实激活）
// ==============================================================================
DEBUG_TEST_F(taa_pipeline_fixture, e2e_sample_scope_on_off_bitwise) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());
    PipeRuns r = run_on_off(5, 2, /*two_pass=*/false);
    expect_all_bitwise(r);
    DEBUG_EXPECT_TRUE(r.on_clean_count > 0);  // P3-B 流水真实激活（nb=2 批池任务清洗）
    print(MES::_inf, "[P3-B] sample 路径 e2e ON loss= {} vs OFF loss= {}（逐位一致）",
          r.on1.final_loss, r.off1.final_loss);
}

// ==============================================================================
// ② two_pass 路径（denom_scope="batch"，批级分母两遍协议）e2e ON/OFF 全位级门
//    （pass1 compute 串行真实 assign + pass2 gradient 清洗段流水）
// ==============================================================================
DEBUG_TEST_F(taa_pipeline_fixture, e2e_two_pass_on_off_bitwise) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());
    PipeRuns r = run_on_off(5, 2, /*two_pass=*/true);
    expect_all_bitwise(r);
    DEBUG_EXPECT_TRUE(r.on_clean_count > 0);  // P3-B 流水真实激活（pass2 池任务清洗）
    print(MES::_inf, "[P3-B] two_pass 路径 e2e ON loss= {} vs OFF loss= {}（逐位一致）",
          r.on1.final_loss, r.off1.final_loss);
}

// ==============================================================================
// ③ nb==1 路径零变化：batch_size=1（每批单样本零拷贝路径，无并行面）
//    ON vs OFF 逐位一致
// ==============================================================================
DEBUG_TEST_F(taa_pipeline_fixture, e2e_single_sample_batch_on_off_bitwise) {
    ensure_pool();
    DEBUG_EXPECT_TRUE(runtime::get_pool().is_initialized());
    PipeRuns r = run_on_off(3, 1, /*two_pass=*/false);
    expect_all_bitwise(r);
    DEBUG_EXPECT_TRUE(r.on_clean_count == 0);  // P3-B nb==1 零改动路径，流水不激活
}

// ==============================================================================
// main 头检（⑤ 池未初始化臂）：进程启动时线程池尚未初始化 ⇒ allowed()=false
//    （必须先于任何 ensure_pool；放在 run_all_tests 之前执行）
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 池未初始化（若本 exe 未被其它路径先行初始化）⇒ 判据必须为 false
    if (!runtime::get_pool().is_initialized()) {
        if (nn::training::taa_pipeline_allowed()) {
            print(MES::_err, "[P3-B] 池未初始化时 taa_pipeline_allowed() 应为 false");
            return 1;
        }
    }
    return debug::test::run_all_tests();
}
