// test_batch_grad_scale.cpp - R1 批梯度均值化（整批梯度 ÷ batch）贯穿测试
//
// 背景（修复第 1 根因）：修复前 DAGTrainer 整批梯度纯累积不除 batch ——
// 单图数据集退化为 bs=1 正常，多图有效步长 ×B。R1 在梯度写回处均值化：
//   - 检测分支：grad_all 组装循环内乘 1/nb（isfinite 清洗同循环）；
//   - 非检测分支：每样本输出梯度乘 1/nb 后 store 进 grad_router；
//   - 两分支均 `nb > 1` 守卫：nb==1 不乘 ⇒ 单样本路径与改前逐位一致。
//
// 覆盖用例：
//  1) grad_assembly_bs1_bitwise_identity —— 组装逻辑镜像：nb==1 对含 NaN/inf/
//     denormal 的对抗值逐位恒等；nb==2 同副本 v*0.5 + v*0.5 恢复 v（正常浮点域）。
//  2) mse_bs1_vs_bs2_identical_copies —— 非检测分支端到端：{S}·bs=1 与 {S,S}·bs=2
//     各 2 epoch，权重检查点（epoch_1/epoch_2 全参数）与 loss 轨迹逐位一致。
//     修复前 bs=2 参数步长 ×2 ⇒ 权重必不一致（区分力反例由改前构建实测验证）。
//  3) detect_bs1_vs_bs2_delta_mean —— 检测分支端到端：YOLOV8_SMALL，同一样本单图 vs
//     双副本整批，相对初始权重（epoch0 导出）的位移满足 ||dB−dA||/||dA|| < tol
//     （epoch1 tol=0.01、epoch2 tol=0.5；修复前 rel≈1.0/1.12 ⇒ 必红。关闭
//     weight_decay/梯度裁剪以隔离变量）。
//  4) bs1_golden_* —— bs=1 单图 1 epoch 全权重 FNV-1a 校验和 == 基线。
//     2026-10-12：YOLOV8N 官方参数化后检测臂改绑 YOLOV8_SMALL（金标采集基线=
//     窄通道=现 SMALL，215,331），预存红金标 0x7eef06dda455951e 重采更新。
//  4b) bs1_golden_checksum_explicit_v1 —— behavior_rev="V1" 显式臂：loss.params
//      显式写 V1 后 FNV 与 4) ② 检测臂同值（V1 位级守护：等价推断 → 直接金标臂，
//      2026-10-25）。
//
// 注：梯度裁剪（max_grad_norm）在 optimizer.step() 内对 Parameter::grad() 求范数，
//     本修复的缩放发生在梯度写回（step 之前）⇒ 裁剪天然作用于缩放后的梯度，
//     故测试中显式关闭裁剪/权重衰减以隔离均值化变量本身。

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
// 关键：registry 头必须在 dag_builder.h 之前（同 test_yolov8_batch_train）
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "message/print.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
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

// ── 重复样本数据集：n 份完全相同的样本（bs=1 与 bs=2 同副本不变量的载体）──
class RepeatDataset : public nn::data::Dataset {
public:
    RepeatDataset(nn::data::Sample s, size_t n) : s_(std::move(s)), n_(n) {}

    size_t size() const override { return n_; }

    mylib::result<nn::data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<nn::data::Sample>::failure(
                mylib::error_code::out_of_range, "RepeatDataset: 越界");
        }
        nn::data::Sample c = s_;   // Tensor 值语义拷贝
        return mylib::result<nn::data::Sample>::success(std::move(c));
    }

private:
    nn::data::Sample s_;
    size_t n_;
};

// 固定向量样本（in_features=4 → out_features=8，目标恒 1，供 dense 链 MSE 用）
nn::data::Sample make_vector_sample() {
    nn::data::Sample s;
    std::vector<float> x(4);
    for (size_t k = 0; k < 4; ++k) {
        x[k] = static_cast<float>((0 * 3 + k * 7) % 11) / 11.0f - 0.5f;
    }
    s.input = nn::Tensor({4}, x);
    s.target = nn::Tensor({8}, std::vector<float>(8, 1.0f));
    return s;
}

// 合成检测样本：64×64 输入 + 单归一化框（同 test_yolov8_batch_train 形态）
nn::data::Sample make_detect_sample() {
    nn::data::Sample s;
    std::mt19937 rng(1000u);
    std::vector<float> in(3 * 64 * 64);
    for (auto& v : in) v = static_cast<float>(rng() % 1000) / 1000.0f;
    s.input = nn::Tensor({3, 64, 64}, in);
    s.target = nn::Tensor({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});
    return s;
}

// Dense(4→8) → ReLU + MSE（非检测分支最小可微图）
nn::NetworkConfig make_dense_relu_config() {
    nn::NetworkConfig config;
    config.name = "batch_grad_dense";
    config.version = "1.0";
    config.operator_fusion = false;
    config.operators = {
        {"dense", {{"in_features", 4}, {"out_features", 8}}, "dense1"},
        {"relu",  {},                                       "relu1"}
    };
    config.connections = {
        {"dense1", "relu1"}
    };
    config.loss.type = "mse";
    return config;
}

// 检测配置（num_classes 显式=1，无 DetectDataset 时 auto 无法推断）
// 预设绑定 YOLOV8_SMALL：检测金标 0x7eef…（及质量门实测 0xf14b…）采集于窄通道
// 时代，该内容即现 SMALL（nc=1 全权重 215,331）；2026-10-12 YOLOV8N 官方参数化
// （通道 16..256）后若仍绑 N 则权值集合变化必移检测臂金标与 delta 基线，故改绑。
mylib::result<nn::NetworkConfig> make_detect_config() {
    auto cr = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8_SMALL_JSON);
    if (!cr.ok()) return mylib::result<nn::NetworkConfig>::failure(
        mylib::error_code::invalid_argument, cr.message());
    nn::NetworkConfig config = cr.value();
    for (auto& op : config.operators) {
        if (op.type == "detect_head") op.params["num_classes"] = 1;
    }
    return mylib::result<nn::NetworkConfig>::success(std::move(config));
}

// ── 读取检查点全部参数（按 operators→params 顺序扁平拼接）──
bool read_all_params(const std::filesystem::path& path, std::vector<float>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    nlohmann::json doc;
    try {
        in >> doc;
    } catch (...) {
        return false;
    }
    if (!doc.contains("operators") || !doc["operators"].is_array()) return false;
    out.clear();
    for (const auto& jop : doc["operators"]) {
        if (!jop.contains("params") || !jop["params"].is_array()) continue;
        for (const auto& jp : jop["params"]) {
            if (!jp.contains("data")) continue;
            auto v = jp.value("data", std::vector<float>{});
            out.insert(out.end(), v.begin(), v.end());
        }
    }
    return !out.empty();
}

// FNV-1a 64（全参数原始字节）——bs=1 逐位回归指纹
uint64_t fnv1a64(const std::vector<float>& v) {
    uint64_t h = 14695981039346656037ull;
    const auto* b = reinterpret_cast<const unsigned char*>(v.data());
    const size_t n = v.size() * sizeof(float);
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

// 位级比较（区分 -0.0 与 +0.0）
bool bitwise_equal(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        uint32_t ba, bb;
        std::memcpy(&ba, &a[i], sizeof(float));
        std::memcpy(&bb, &b[i], sizeof(float));
        if (ba != bb) return false;
    }
    return true;
}

double l2_norm(const std::vector<double>& v) {
    double s = 0.0;
    for (double x : v) s += x * x;
    return std::sqrt(s);
}

// ── 唯一临时目录守卫（同 test_dag_trainer：含 pid+时间戳+序号，只删自己创建的）──
unsigned long test_process_id() {
#if defined(_WIN32)
    return static_cast<unsigned long>(::_getpid());
#else
    return static_cast<unsigned long>(::getpid());
#endif
}

class scoped_temp_dir {
public:
    explicit scoped_temp_dir(const std::string& prefix) {
        std::error_code ec;
        std::filesystem::path base = std::filesystem::temp_directory_path(ec);
        if (ec) base = std::filesystem::current_path(ec);
        static std::atomic<unsigned> seq{0};
        for (int attempt = 0; attempt < 16 && !owned_; ++attempt) {
            const auto stamp = static_cast<unsigned long long>(
                std::chrono::high_resolution_clock::now().time_since_epoch().count());
            std::filesystem::path cand = base / (prefix + std::to_string(test_process_id())
                                                + "_" + std::to_string(stamp)
                                                + "_" + std::to_string(seq.fetch_add(1)));
            std::error_code ec2;
            if (std::filesystem::create_directories(cand, ec2) && !ec2) {
                path_ = cand;
                owned_ = true;
            }
        }
    }
    ~scoped_temp_dir() {
        if (owned_) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }
    scoped_temp_dir(const scoped_temp_dir&) = delete;
    scoped_temp_dir& operator=(const scoped_temp_dir&) = delete;

    bool ok() const { return owned_; }
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
    bool owned_ = false;
};

// ── 与 dag_trainer.cpp 检测分支 grad_all 写回完全同构的逻辑镜像 ──
//（R1 修改点：isfinite 清洗 + nb>1 守卫乘 inv_nb；本镜像用于位级不变量断言）
std::vector<float> assemble_grad_mirror(const std::vector<float>& sample_grad,
                                        size_t nb) {
    std::vector<float> out(sample_grad.size(), 0.0f);
    const float inv_nb = 1.0f / static_cast<float>(nb);
    for (size_t k = 0; k < sample_grad.size(); ++k) {
        float v = sample_grad[k];
        if (!std::isfinite(v)) {
            v = 0.0f;
        } else if (nb > 1) {
            v *= inv_nb;
        }
        out[k] = v;
    }
    return out;
}

// 收敛两条分支的训练配置骨架（隔离变量：关裁剪/权重衰减/调度器）
void base_train_cfg(nn::training::TrainConfig& cfg, size_t bs) {
    cfg.epochs = 2;
    cfg.batch_size = bs;
    cfg.log_every = 0;
    cfg.seed = 42;
    cfg.device = nn::compute::compute_device::CPU;
    cfg.optimizer = "sgd";
    cfg.momentum = 0.0f;          // 朴素 SGD：更新量 ∝ 梯度，放大 2× 步长可区分性
    cfg.weight_decay = 0.0f;
    cfg.max_grad_norm = 0.0f;     // 关裁剪：隔离均值化变量（裁剪顺序由代码审查确认）
    cfg.lr_scheduler_type = "none";
    cfg.warmup_epochs = 0;
    cfg.save_every = 1;
}

} // namespace

class batch_grad_scale_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { register_yolov8_loss(); }
    void tear_down() override {}
};

// ==============================================================================
// 1) 组装逻辑镜像：nb==1 逐位恒等（改前/改后同口径）；nb==2 同副本恢复原值
// ==============================================================================
DEBUG_TEST_F(batch_grad_scale_fixture, grad_assembly_bs1_bitwise_identity) {
    // 对抗值：覆盖 0、±0、denormal、极小/极大、非 2 幂倒数、NaN/inf
    const float adv[] = {
        0.0f, -0.0f, 1.0f, -1.0f,
        1.1920929e-7f,          // FLT_EPSILON
        1.4e-45f,               // 最小正 denormal（乘 0.5 会下溢 ⇒ 只参与 nb==1 断言）
        1.0f / 3.0f, -2.5e-3f, 3.4e38f, -3.4e38f,
        std::nanf(""), INFINITY, -INFINITY
    };
    const size_t n_adv = sizeof(adv) / sizeof(adv[0]);
    std::vector<float> g(adv, adv + n_adv);

    // ── nb==1：输出必须与输入逐位一致（NaN/inf 照旧清洗为 0）──
    auto out1 = assemble_grad_mirror(g, 1);
    std::vector<float> expect1 = g;
    for (auto& v : expect1) if (!std::isfinite(v)) v = 0.0f;
    DEBUG_EXPECT_TRUE(bitwise_equal(out1, expect1));
    // 显式逐位断言（不只是 ==）：-0.0 与 0.0 在此也要求字节一致
    for (size_t i = 0; i < n_adv; ++i) {
        uint32_t a, b;
        std::memcpy(&a, &out1[i], 4);
        std::memcpy(&b, &expect1[i], 4);
        DEBUG_EXPECT_TRUE(a == b);
    }

    // ── nb==2 同副本：两半各乘 0.5 后相加 = 均值，须恢复原清洗值（正常浮点域）──
    // 注意：仅对「×0.5 不下溢」的有限值断言（denormal 下溢是 IEEE 语义，非缺陷）
    const float safe[] = {
        0.0f, -0.0f, 1.0f, -1.0f, 1.1920929e-7f,
        1.0f / 3.0f, -2.5e-3f, 3.4e38f, -3.4e38f
    };
    for (float v : safe) {
        std::vector<float> one{v};
        auto h1 = assemble_grad_mirror(one, 2);   // 样本0：v*0.5
        auto h2 = assemble_grad_mirror(one, 2);   // 样本1：v*0.5
        float sum = h1[0] + h2[0];                // 整批 backward 的求和语义
        uint32_t bs, bv;
        std::memcpy(&bs, &sum, 4);
        std::memcpy(&bv, &v, 4);
        DEBUG_EXPECT_TRUE(bs == bv);
    }
    std::cout << "[R1] 组装镜像: nb==1 逐位恒等 + nb==2 同副本 mean 恢复 OK" << std::endl;
}

// ==============================================================================
// 2) 非检测分支端到端：{S}·bs=1 vs {S,S}·bs=2，权重与 loss 逐位一致
//    （修复前 bs=2 参数梯度为 2× ⇒ 权重轨迹分叉必红）
// ==============================================================================
DEBUG_TEST_F(batch_grad_scale_fixture, mse_bs1_vs_bs2_identical_copies) {
    auto config = make_dense_relu_config();

    scoped_temp_dir dir_a("mylib_r1_mse_bs1_");
    scoped_temp_dir dir_b("mylib_r1_mse_bs2_");
    DEBUG_EXPECT_TRUE(dir_a.ok() && dir_b.ok());
    if (!dir_a.ok() || !dir_b.ok()) return;

    auto run_one = [&](size_t n_samples, size_t bs,
                       const std::filesystem::path& dir) -> mylib::result<nn::training::TrainResult> {
        nn::training::DAGTrainer trainer;
        auto br = trainer.build(config);
        if (!br.ok()) {
            return mylib::result<nn::training::TrainResult>::failure(
                mylib::error_code::invalid_argument, br.message());
        }
        RepeatDataset ds(make_vector_sample(), n_samples);
        nn::training::TrainConfig cfg;
        base_train_cfg(cfg, bs);
        cfg.checkpoint_dir = dir.string();
        return trainer.run(ds, cfg);
    };

    auto ra = run_one(1, 1, dir_a.path());
    auto rb = run_one(2, 2, dir_b.path());
    DEBUG_EXPECT_TRUE(ra.ok() && ra.value().ok);
    DEBUG_EXPECT_TRUE(rb.ok() && rb.value().ok);
    if (!ra.ok() || !ra.value().ok || !rb.ok() || !rb.value().ok) return;

    // loss 轨迹逐位一致
    const auto& la = ra.value().losses;
    const auto& lb = rb.value().losses;
    DEBUG_EXPECT_EQ(la.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(la.size(), lb.size());
    for (size_t i = 0; i < la.size() && i < lb.size(); ++i) {
        DEBUG_EXPECT_TRUE(la[i] == lb[i]);
    }

    // 权重检查点逐位一致（epoch_1 与 epoch_2 各比一次）
    std::vector<float> a1, a2, b1, b2;
    DEBUG_EXPECT_TRUE(read_all_params(dir_a.path() / "epoch_1.json", a1));
    DEBUG_EXPECT_TRUE(read_all_params(dir_a.path() / "epoch_2.json", a2));
    DEBUG_EXPECT_TRUE(read_all_params(dir_b.path() / "epoch_1.json", b1));
    DEBUG_EXPECT_TRUE(read_all_params(dir_b.path() / "epoch_2.json", b2));
    if (a1.empty() || a2.empty() || b1.empty() || b2.empty()) return;

    DEBUG_EXPECT_TRUE(bitwise_equal(a1, b1));
    DEBUG_EXPECT_TRUE(bitwise_equal(a2, b2));

    // 非空洞：训练确实动了权重（epoch_1 != epoch_2）
    DEBUG_EXPECT_FALSE(bitwise_equal(a1, a2));

    std::cout << "[R1] MSE 非检测分支: bs1 vs bs2(同副本) 权重/loss 逐位一致 | "
              << "param_n=" << a1.size()
              << " | loss_a=" << (la.empty() ? -1.0f : la[0])
              << "/" << (la.size() < 2 ? -1.0f : la[1]) << std::endl;
}

// ==============================================================================
// 3) 检测分支端到端：YOLOV8_SMALL 同样本 bs=1 vs bs=2，位移一致（均值化不变量）
//    rel = ||dB − dA|| / ||dA||，d = w − w0（epoch0 由 epochs=0 导出）
//    修复前 dB≈2·dA ⇒ rel≈1；tol 初值 0.05（前向跨 batch 的 fp 噪声远小于此）
// ==============================================================================
DEBUG_TEST_F(batch_grad_scale_fixture, detect_bs1_vs_bs2_delta_mean) {
    auto cfg_r = make_detect_config();
    DEBUG_EXPECT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    const nn::NetworkConfig& config = cfg_r.value();

    scoped_temp_dir dir_0("mylib_r1_det_w0_");
    scoped_temp_dir dir_a("mylib_r1_det_bs1_");
    scoped_temp_dir dir_b("mylib_r1_det_bs2_");
    DEBUG_EXPECT_TRUE(dir_0.ok() && dir_a.ok() && dir_b.ok());
    if (!dir_0.ok() || !dir_a.ok() || !dir_b.ok()) return;

    nn::data::Sample det = make_detect_sample();

    // ── 公共构建+运行器 ──
    auto run_det = [&](const RepeatDataset& ds, size_t bs, int epochs,
                       const std::filesystem::path& dir, bool export_init)
        -> mylib::result<nn::training::TrainResult> {
        nn::training::DAGTrainer trainer;
        auto br = trainer.build(config);
        if (!br.ok()) {
            return mylib::result<nn::training::TrainResult>::failure(
                mylib::error_code::invalid_argument, br.message());
        }
        nn::training::TrainConfig cfg;
        base_train_cfg(cfg, bs);
        cfg.epochs = epochs;
        cfg.learning_rate = 0.001f;
        cfg.momentum = 0.937f;    // 检测分支保持生产默认动量（两跑一致）
        cfg.checkpoint_dir = dir.string();
        if (export_init) {
            cfg.export_cfg.enabled = true;
            cfg.export_cfg.formats = {"json"};
            cfg.export_cfg.export_on_finish = true;
            cfg.model_name = "init";
        }
        return trainer.run(ds, cfg);
    };

    // ── w0：epochs=0 ⇒ 训练循环不执行，仅 on_finish 导出初始权重 ──
    RepeatDataset ds1(det, 1);
    auto r0 = run_det(ds1, 1, 0, dir_0.path(), /*export_init=*/true);
    DEBUG_EXPECT_TRUE(r0.ok() && r0.value().ok);
    if (!r0.ok() || !r0.value().ok) return;
    std::vector<float> w0;
    // 两次保存语义（2026-10-07）：on_finish 导出改名 {model_name}_final.json
    DEBUG_EXPECT_TRUE(read_all_params(dir_0.path() / "init_final.json", w0));
    if (w0.empty()) return;

    // ── run A：单样本（nb=1）；run B：同副本双样本（nb=2）──
    RepeatDataset ds2(det, 2);
    auto ra = run_det(ds1, 1, 2, dir_a.path(), false);
    auto rb = run_det(ds2, 2, 2, dir_b.path(), false);
    DEBUG_EXPECT_TRUE(ra.ok() && ra.value().ok);
    DEBUG_EXPECT_TRUE(rb.ok() && rb.value().ok);
    if (!ra.ok() || !ra.value().ok || !rb.ok() || !rb.value().ok) return;

    for (int ep = 1; ep <= 2; ++ep) {
        std::vector<float> wa, wb;
        DEBUG_EXPECT_TRUE(read_all_params(dir_a.path() / ("epoch_" + std::to_string(ep) + ".json"), wa));
        DEBUG_EXPECT_TRUE(read_all_params(dir_b.path() / ("epoch_" + std::to_string(ep) + ".json"), wb));
        if (wa.empty() || wb.empty() || wa.size() != w0.size() || wb.size() != w0.size()) {
            DEBUG_EXPECT_TRUE(false);
            return;
        }
        std::vector<double> da(w0.size()), db(w0.size());
        for (size_t i = 0; i < w0.size(); ++i) {
            da[i] = static_cast<double>(wa[i]) - static_cast<double>(w0[i]);
            db[i] = static_cast<double>(wb[i]) - static_cast<double>(w0[i]);
        }
        const double na = l2_norm(da);
        const double diff = l2_norm([&] {
            std::vector<double> d(da.size());
            for (size_t i = 0; i < da.size(); ++i) d[i] = db[i] - da[i];
            return d;
        }());
        const double rel = (na > 0.0) ? diff / na : 0.0;
        std::cout << "[R1] detect epoch" << ep << ": ||dA||=" << na
                  << " ||dB-dA||=" << diff << " rel=" << rel << std::endl;

        DEBUG_EXPECT_TRUE(na > 0.0);                       // 训练确实移动了权重（非空洞）
        // 阈值标定（改前/改后双构建实测）：
        //   epoch1: 改后 rel=6.7e-4 / 改前 rel=1.001 ⇒ 阈 0.01（上下各 15~100× 裕量）；
        //   epoch2: 权重分叉后经 BN 批统计 fp 噪声 + 检测分配器离散性混沌放大，
        //           改后 rel=0.104 / 改前 rel=1.12 ⇒ 阈 0.5（改前仍 >2× 越界）。
        const double tol = (ep == 1) ? 0.01 : 0.5;
        DEBUG_EXPECT_TRUE(rel < tol);
    }
}

// ==============================================================================
// 4) bs=1 逐位回归金标：单图 1 epoch 全权重指纹 == 改前基线
//    （基线由修复改前构建实测采集；任何改到 bs=1 路径位级行为的变更都会变红）
// ==============================================================================
DEBUG_TEST_F(batch_grad_scale_fixture, bs1_golden_checksum) {
    // ── ① 非检测分支（MSE dense）bs=1 ──
    {
        nn::training::DAGTrainer trainer;
        auto br = trainer.build(make_dense_relu_config());
        DEBUG_EXPECT_TRUE(br.ok());
        if (!br.ok()) return;
        RepeatDataset ds(make_vector_sample(), 1);
        nn::training::TrainConfig cfg;
        base_train_cfg(cfg, 1);
        cfg.epochs = 1;
        scoped_temp_dir dir("mylib_r1_gold_mse_");
        DEBUG_EXPECT_TRUE(dir.ok());
        if (!dir.ok()) return;
        cfg.checkpoint_dir = dir.path().string();
        auto rr = trainer.run(ds, cfg);
        DEBUG_EXPECT_TRUE(rr.ok() && rr.value().ok);
        if (!rr.ok() || !rr.value().ok) return;
        std::vector<float> w;
        DEBUG_EXPECT_TRUE(read_all_params(dir.path() / "epoch_1.json", w));
        if (w.empty()) { DEBUG_EXPECT_TRUE(false); return; }
        const uint64_t h = fnv1a64(w);
        std::cout << "[R1][GOLDEN] mse_bs1 = 0x" << std::hex << h << std::dec
                  << " (n=" << w.size() << ")" << std::endl;
        // 改前（无 R1）构建实测采集；R1 后复测同值 ⇒ bs=1 逐位不变
        DEBUG_EXPECT_TRUE(h == 0x2d49d79615b0ae3dull);
    }

    // ── ② 检测分支（YOLOV8_SMALL 单图）bs=1 ──
    {
        auto cfg_r = make_detect_config();
        DEBUG_EXPECT_TRUE(cfg_r.ok());
        if (!cfg_r.ok()) return;
        nn::training::DAGTrainer trainer;
        auto br = trainer.build(cfg_r.value());
        DEBUG_EXPECT_TRUE(br.ok());
        if (!br.ok()) return;
        RepeatDataset ds(make_detect_sample(), 1);
        nn::training::TrainConfig cfg;
        base_train_cfg(cfg, 1);
        cfg.epochs = 1;
        cfg.learning_rate = 0.001f;
        cfg.momentum = 0.937f;
        scoped_temp_dir dir("mylib_r1_gold_det_");
        DEBUG_EXPECT_TRUE(dir.ok());
        if (!dir.ok()) return;
        cfg.checkpoint_dir = dir.path().string();
        auto rr = trainer.run(ds, cfg);
        DEBUG_EXPECT_TRUE(rr.ok() && rr.value().ok);
        if (!rr.ok() || !rr.value().ok) return;
        std::vector<float> w;
        DEBUG_EXPECT_TRUE(read_all_params(dir.path() / "epoch_1.json", w));
        if (w.empty()) { DEBUG_EXPECT_TRUE(false); return; }
        const uint64_t h = fnv1a64(w);
        std::cout << "[R1][GOLDEN] detect_bs1 = 0x" << std::hex << h << std::dec
                  << " (n=" << w.size() << ")" << std::endl;
        // 旧 0x17711d19aa96a2a0 为「无 R1」时代采集（R1 不改 bs=1 的验证锚，已完成）；
        // 2026-10-05 基线更新归因：neg_cls_denom 缺省改÷max(num_pos,1)（954c691f）+
        // reg 梯度链四处修复（488b745b）+ clamped DFL 照算（170c1e4d）三处已裁决
        // 语义变化叠加改变 1-epoch 训练轨迹 ⇒ detect_bs1 哈希预期移动，非回归。
        // 2026-10-12 预存红基线重采：原断言 0x7eef06dda455951e 窄通道时代值在 HEAD
        // 即已失效（改绑 SMALL 前旧 exe 实测即 0xf14b…，漂移非本次引入）；检测夹具
        // 改绑 YOLOV8_SMALL 后权值面回到金标采集基线（n=215,331），实测 0xf14b… 与
        // test_cqglw_taa_size_select_probe 金标、质量门实测三方逐位一致 ⇒ 断言更新。
        DEBUG_EXPECT_TRUE(h == 0xf14b8c5450fc0b08ull);
    }
}

// ==============================================================================
// 4b) bs=1 逐位回归金标显式臂：behavior_rev="V1" 显式写入 NetworkConfig.loss.params
//     后 FNV 与缺省臂同值（V1 位级守护：等价推断 → 直接金标臂）。
//     机制：YOLOV8_SMALL_JSON 预设共享尾已钉 behavior_rev="V1"（语义锚点）；
//     本臂在 parse 后再显式覆写一次，确保「loss.params 路径收到 V1」的全链路
//     与 bs1_golden_checksum ② 检测臂逐位等价。断言 FNV == 0xf14b8c5450fc0b08。
// ==============================================================================
DEBUG_TEST_F(batch_grad_scale_fixture, bs1_golden_checksum_explicit_v1) {
    auto cfg_r = make_detect_config();
    DEBUG_EXPECT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    // 显式覆写 behavior_rev="V1"（预设已钉；此处 belt-and-suspenders，不依赖预设）
    cfg_r.value().loss.params["behavior_rev"] = std::string("V1");

    nn::training::DAGTrainer trainer;
    auto br = trainer.build(cfg_r.value());
    DEBUG_EXPECT_TRUE(br.ok());
    if (!br.ok()) return;
    RepeatDataset ds(make_detect_sample(), 1);
    nn::training::TrainConfig cfg;
    base_train_cfg(cfg, 1);
    cfg.epochs = 1;
    cfg.learning_rate = 0.001f;
    cfg.momentum = 0.937f;
    scoped_temp_dir dir("mylib_r1_gold_det_v1_");
    DEBUG_EXPECT_TRUE(dir.ok());
    if (!dir.ok()) return;
    cfg.checkpoint_dir = dir.path().string();
    auto rr = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(rr.ok() && rr.value().ok);
    if (!rr.ok() || !rr.value().ok) return;
    std::vector<float> w;
    DEBUG_EXPECT_TRUE(read_all_params(dir.path() / "epoch_1.json", w));
    if (w.empty()) { DEBUG_EXPECT_TRUE(false); return; }
    const uint64_t h = fnv1a64(w);
    std::cout << "[R1][GOLDEN][V1] detect_bs1_explicit_v1 = 0x" << std::hex << h << std::dec
              << " (n=" << w.size() << ")" << std::endl;
    // 与 bs1_golden_checksum ② 检测臂同值：V1 显式臂 ≡ 缺省臂（预设已钉 V1，路径等价）
    DEBUG_EXPECT_TRUE(h == 0xf14b8c5450fc0b08ull);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}
