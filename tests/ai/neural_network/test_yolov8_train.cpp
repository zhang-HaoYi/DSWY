// test_yolov8_train.cpp - YOLOv8 兼容配置端到端测试
// 覆盖：conv2d+batch_norm+relu 顺序链 训练收敛 → 检查点保存 → 推理加载回填 → 回归
//
// 说明：
// - 网络：conv(bn+relu) x2 + 1x1 head，输入 [3,16,16]，输出 [80,8,8]
// - 合成可学习数据：input [3,16,16]，target 由 input 2x2 平均池化 + 通道常量偏移构成
// - 训练用 Trainer（内建 MSE），纯 CPU，逐样本前向/反向
// - 检查点用 CheckpointIO（json），推理用 InferenceEngine 加载权重
// - BN 推理态 set_training(false) 使用 running 统计（从训练链拷贝），输出稳定

#include "debug/test.hpp"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/training/trainer.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "message/print.hpp"

#include <vector>
#include <string>
#include <memory>
#include <map>
#include <any>
#include <cmath>
#include <random>

using namespace AI::neural_network;
using AI::neural_network::operators::BatchNormOperator;

// ── 网络维度常量（输入 [C,H,W] 单样本，输出 [80,H/2,W/2]） ──
namespace {
constexpr size_t kInC = 3, kInH = 16, kInW = 16;
constexpr size_t kOutC = 80, kOutH = 8, kOutW = 8;
constexpr size_t kNumEpochs = 80;
constexpr size_t kNumSamples = 8;
} // namespace

// ── YOLOv8 兼容算子配置链（conv2d+batch_norm+relu 顺序链 → 1x1 head） ──
std::vector<OperatorConfig> make_yolov8_configs() {
    auto add = [](std::vector<OperatorConfig>& v, const std::string& type,
                  std::map<std::string, std::any> p) {
        OperatorConfig c;
        c.type = type;
        c.params = std::move(p);
        v.push_back(std::move(c));
    };
    std::vector<OperatorConfig> cs;
    add(cs, "conv2d", {{"in_channels", 3}, {"out_channels", 16},
                       {"kernel_size", 3},  {"stride", 1},      {"padding", 1}});
    add(cs, "batch_norm", {{"num_features", 16}});
    add(cs, "relu", {});
    add(cs, "conv2d", {{"in_channels", 16}, {"out_channels", 32},
                       {"kernel_size", 3},  {"stride", 2},       {"padding", 1}});
    add(cs, "batch_norm", {{"num_features", 32}});
    add(cs, "relu", {});
    add(cs, "conv2d", {{"in_channels", 32}, {"out_channels", 80},
                       {"kernel_size", 1},  {"stride", 1},       {"padding", 0}});
    return cs;
}

// ── 合成可学习数据集：输出 [80,8,8]，由输入 2x2 平均池化 + 通道偏移构成 ──
class YoloDataset : public data::Dataset {
public:
    explicit YoloDataset(size_t n) : n_(n) {}
    size_t size() const override { return n_; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "YoloDataset: 越界");
        }
        // 固定种子保证输入可复现
        std::mt19937 rng(static_cast<unsigned>(1000 + index * 7));
        std::vector<float> in(kInC * kInH * kInW);
        for (auto& v : in) v = static_cast<float>(rng() % 1000) / 1000.0f;

        data::Sample s;
        s.input = Tensor({kInC, kInH, kInW}, in);

        // 目标：对每通道做 2x2 平均池化到 8x8 空间场，再叠加通道常量偏移
        std::vector<float> tgt(kOutC * kOutH * kOutW);
        for (size_t y = 0; y < kOutH; ++y) {
            for (size_t x = 0; x < kOutW; ++x) {
                float pooled = 0.0f;
                for (size_t c = 0; c < kInC; ++c) {
                    size_t base = (c * kInH + 2 * y) * kInW + 2 * x;
                    pooled += in[base] + in[base + 1]
                           + in[base + kInW] + in[base + kInW + 1];
                }
                pooled /= (4.0f * static_cast<float>(kInC));
                for (size_t c = 0; c < kOutC; ++c) {
                    size_t idx = (c * kOutH + y) * kOutW + x;
                    tgt[idx] = 0.3f * pooled
                             + 0.02f * static_cast<float>(c) / static_cast<float>(kOutC);
                }
            }
        }
        s.target = Tensor({kOutC, kOutH, kOutW}, tgt);
        return mylib::result<data::Sample>::success(std::move(s));
    }

private:
    size_t n_;
};

// ── 辅助：按序前向一组算子链 ──
mylib::result<Tensor> forward_chain(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                                    const Tensor& input) {
    Tensor x = input;
    for (const auto& op : ops) {
        auto fwd = op->forward(x);
        if (!fwd.ok()) {
            return mylib::result<Tensor>::failure(fwd.error(), fwd.message());
        }
        x = std::move(fwd.value());
    }
    return mylib::result<Tensor>::success(std::move(x));
}

// ── 辅助：两张量相对均方根误差（a 相对 b 的误差除以 b 的幅度） ──
float rms_relative(const Tensor& a, const Tensor& b) {
    if (a.size() != b.size() || a.size() == 0) return 1e9f;
    double se = 0.0, mag = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        double d = static_cast<double>(a.data()[i]) - static_cast<double>(b.data()[i]);
        se += d * d;
        mag += static_cast<double>(b.data()[i]) * static_cast<double>(b.data()[i]);
    }
    double n = std::sqrt(se / static_cast<double>(a.size()));
    double denom = std::sqrt(mag / static_cast<double>(a.size()));
    if (denom < 1e-9) return (n < 1e-6) ? 0.0f : 1e9f;
    return static_cast<float>(n / denom);
}

// ── 测试夹具 ──
class yolov8_train_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

DEBUG_TEST_F(yolov8_train_fixture, end_to_end_train_checkpoint_infer) {
    // 显式引用各算子类型，强制链接其静态注册器（规避静态库裁剪未引用编译单元）
    {
        operators::Conv2dOperator c;        (void)c;
        operators::BatchNormOperator b;     (void)b;
        operators::ActivationOperator r1(operators::ActivationType::RELU);
        operators::ActivationOperator r2(operators::ActivationType::SIGMOID);
        (void)r1; (void)r2;
    }

    // 校验算子注册（conv2d/batch_norm/relu）
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("conv2d"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("batch_norm"));
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("relu"));

    // 准备数据
    const auto& ops_cfg = make_yolov8_configs();
    YoloDataset ds(kNumSamples);
    data::DataLoader loader(kNumSamples, /*shuffle=*/false, 42);
    auto batches_res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(batches_res.ok());
    if (!batches_res.ok()) return;
    auto batches = std::move(batches_res.value());
    const Tensor& first_input = batches[0].inputs[0];
    const Tensor& first_target = batches[0].targets[0];
    DEBUG_EXPECT_EQ(first_input.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(first_target.ndim(), static_cast<size_t>(3));

    // ── 步骤一：训练（conv2d+batch_norm+relu 链，内建 MSE 损失，SGD） ──
    training::TrainConfig cfg;
    cfg.epochs = static_cast<int>(kNumEpochs);
    cfg.batch_size = kNumSamples;
    cfg.gradient_accumulation = 1;
    cfg.learning_rate = 0.01f;
    cfg.seed = 123;
    training::Trainer trainer(cfg);
    auto run_res = trainer.run(ops_cfg, batches);
    if (!run_res.ok()) { print(MES::_err, "  [TRAIN] run_res: {}", run_res.message()); }
    DEBUG_EXPECT_TRUE(run_res.ok());
    if (!run_res.ok()) return;
    const auto& result = run_res.value();
    if (!result.ok) { print(MES::_err, "  [TRAIN] result.message: {}", result.message); }
    DEBUG_EXPECT_TRUE(result.ok);
    DEBUG_EXPECT_EQ(result.losses.size(), static_cast<size_t>(kNumEpochs));

    print(MES::_inf, "  [TRAIN] YOLOv8 兼容链训练完成");
    for (size_t i = 0; i < result.losses.size(); ++i) {
        if (i == 0 || i + 1 == result.losses.size()) {
            print(MES::_inf, "  [TRAIN] epoch {}: loss = {}", i, result.losses[i]);
        }
    }

    // 训练收敛断言：末 epoch 损失显著低于首 epoch
    if (result.losses.size() >= 2) {
        float first = result.losses.front();
        float last = result.losses.back();
        DEBUG_EXPECT_LT(last, first);
        DEBUG_EXPECT_LT(last, first * 0.85f);
    }

    // ── 步骤二：训练末层输出（训练态，首样本作为参考） ──
    const auto& trained = trainer.operators();
    auto ref_res = forward_chain(trained, first_input);
    if (!ref_res.ok()) { print(MES::_err, "  [REF] ref_res: {}", ref_res.message()); }
    DEBUG_EXPECT_TRUE(ref_res.ok());
    if (!ref_res.ok()) return;
    const Tensor& ref = ref_res.value();
    DEBUG_EXPECT_EQ(ref.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(ref.dim(0), kOutC);
    DEBUG_EXPECT_EQ(ref.dim(1), kOutH);
    DEBUG_EXPECT_EQ(ref.dim(2), kOutW);

    // ── 步骤三：检查点保存（json） ──
    const std::string path = "tmp_yolov8_ckpt.json";
    auto saved = trainer.save(trained, path);
    DEBUG_EXPECT_TRUE(saved.ok());

    // ── 步骤四：推理加载（InferenceEngine 同配置，load 权重） ──
    inference::InferenceEngine eng(ops_cfg);
    auto loaded = eng.load(path);
    DEBUG_EXPECT_TRUE(loaded.ok());
    if (!loaded.ok()) return;

    // 4a. 权重回填验证：训练态（用 batch 统计）forward 首样本应与训练末层输出一致
    auto load_out_res = eng.forward(first_input);
    DEBUG_EXPECT_TRUE(load_out_res.ok());
    if (!load_out_res.ok()) return;
    const Tensor& load_out = load_out_res.value();
    DEBUG_EXPECT_EQ(load_out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(load_out.dim(0), kOutC);
    DEBUG_EXPECT_EQ(load_out.dim(1), kOutH);
    DEBUG_EXPECT_EQ(load_out.dim(2), kOutW);
    float reload_rel = rms_relative(load_out, ref);
    print(MES::_inf, "  [INFER] 训练态重载输出相对误差 = {}", reload_rel);
    DEBUG_EXPECT_LT(reload_rel, 1e-3f);   // 权重正确回填 → 逐元素一致

    // 4b. BN 推理态：从训练链拷贝 running 统计 → set_training(false) → 输出稳定
    const auto& engops = eng.operators();
    for (size_t i = 0; i < engops.size(); ++i) {
        auto* b = dynamic_cast<BatchNormOperator*>(engops[i].get());
        if (!b) continue;
        const auto* tb = dynamic_cast<BatchNormOperator*>(trained[i].get());
        if (tb) b->set_running(tb->running_mean(), tb->running_var());
    }
    eng.set_training(false);
    auto infer_out_res = eng.forward(first_input);
    DEBUG_EXPECT_TRUE(infer_out_res.ok());
    if (!infer_out_res.ok()) return;
    const Tensor& infer_out = infer_out_res.value();
    DEBUG_EXPECT_EQ(infer_out.ndim(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(infer_out.dim(0), kOutC);
    DEBUG_EXPECT_EQ(infer_out.dim(1), kOutH);
    DEBUG_EXPECT_EQ(infer_out.dim(2), kOutW);

    // 推理态输出有限且稳定（无 NaN/Inf）
    bool finite = true;
    for (size_t i = 0; i < infer_out.size(); ++i) {
        if (!std::isfinite(infer_out.data()[i])) { finite = false; break; }
    }
    DEBUG_EXPECT_TRUE(finite);

    // 推理态（running 统计）与训练末层输出（batch 统计）量级一致（近似）
    float infer_rel = rms_relative(infer_out, ref);
    print(MES::_inf, "  [INFER] 推理态(running)与训练末层输出相对误差 = {}", infer_rel);
    DEBUG_EXPECT_LT(infer_rel, 1.0f);   // running 已收敛，二者保持同一量级
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册内置算子（conv2d/batch_norm/relu/sigmoid 等在 builtin_registry 中，幂等）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}