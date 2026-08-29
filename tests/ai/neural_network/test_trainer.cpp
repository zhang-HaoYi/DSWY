// test_trainer.cpp - 训练器端到端测试
// 覆盖：dense 链回归训练 loss 下降、梯度积累、保存/加载权重回环

#include "debug/test.hpp"
#include "AI/neural_network/training/trainer.h"
#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/tensor.h"

#include <vector>
#include <string>
#include <memory>
#include <cmath>

using namespace AI::neural_network;

// ── 合成回归数据：y = 2x + 1（逐元素），输入 3 维 → 输出 3 维 ──
class RegressionDataset : public data::Dataset {
public:
    explicit RegressionDataset(size_t n, size_t in_dim, size_t out_dim)
        : n_(n), in_dim_(in_dim), out_dim_(out_dim) {}

    size_t size() const override { return n_; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "RegressionDataset: 越界");
        }
        data::Sample s;
        std::vector<float> x(in_dim_);
        std::vector<float> t(out_dim_);
        for (size_t k = 0; k < in_dim_; ++k) {
            float v = static_cast<float>((index * 7 + k * 3) % 100) / 100.0f;  // [0,1)
            x[k] = v;
        }
        for (size_t k = 0; k < out_dim_; ++k) {
            t[k] = 2.0f * x[k % in_dim_] + 1.0f;   // y = 2x + 1
        }
        s.input = Tensor({in_dim_}, x);
        s.target = Tensor({out_dim_}, t);
        return mylib::result<data::Sample>::success(std::move(s));
    }

private:
    size_t n_, in_dim_, out_dim_;
};

// dense 链配置：3 → 8 → 3
std::vector<OperatorConfig> make_dense_configs() {
    OperatorConfig c1, c2;
    c1.type = "dense";
    c1.params["in_features"] = 3;
    c1.params["out_features"] = 8;
    c2.type = "dense";
    c2.params["in_features"] = 8;
    c2.params["out_features"] = 3;
    return {c1, c2};
}

class trainer_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

DEBUG_TEST_F(trainer_fixture, dense_regression_loss_drops) {
    // 确保 dense 算子已注册
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("dense"));

    RegressionDataset ds(60, 3, 3);
    data::DataLoader loader(16, /*shuffle=*/false, 42);
    auto batches_res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(batches_res.ok());
    auto batches = std::move(batches_res.value());

    training::TrainConfig cfg;
    cfg.epochs = 400;
    cfg.batch_size = 16;
    cfg.gradient_accumulation = 1;   // 每批 step 一次（un-normalized 累积梯度的 SGD 需较小 lr）
    cfg.learning_rate = 0.01f;
    cfg.seed = 123;

    training::Trainer trainer(cfg);
    auto ops = make_dense_configs();
    auto result_res = trainer.run(ops, batches);
    DEBUG_EXPECT_TRUE(result_res.ok());
    auto& result = result_res.value();

    DEBUG_EXPECT_TRUE(result.ok);
    DEBUG_EXPECT_EQ(result.losses.size(), static_cast<size_t>(cfg.epochs));

    // 校验 loss 显著下降
    if (result.losses.size() >= 2) {
        float first = result.losses.front();
        float last = result.losses.back();
        DEBUG_EXPECT_LT(last, first);
        DEBUG_EXPECT_LT(last, first * 0.5f);
    }

    // 校验算子结构（末层 dense 权重应为 [3,8]）
    const auto& trained = trainer.operators();
    DEBUG_EXPECT_EQ(trained.size(), static_cast<size_t>(2));
    const auto& last_w_shape = trained[1]->parameters()[0]->value().shape();
    DEBUG_EXPECT_EQ(last_w_shape.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(last_w_shape[0], static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(last_w_shape[1], static_cast<size_t>(8));
}

DEBUG_TEST_F(trainer_fixture, save_load_roundtrip) {
    RegressionDataset ds(30, 3, 3);
    data::DataLoader loader(10, false, 0);
    auto batches_res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(batches_res.ok());

    training::TrainConfig cfg;
    cfg.epochs = 20;
    cfg.learning_rate = 0.05f;
    training::Trainer trainer(cfg);
    auto ops = make_dense_configs();
    auto r = trainer.run(ops, batches_res.value());
    DEBUG_EXPECT_TRUE(r.ok() && r.value().ok);

    // 保存为 json
    const std::string path = "tmp_trainer_ckpt.json";
    auto saved = trainer.save(trainer.operators(), path);
    DEBUG_EXPECT_TRUE(saved.ok());

    // 用全新 InferenceEngine 同结构加载，校验首层权重一致
    inference::InferenceEngine eng(ops);
    auto loaded = eng.load(path);
    DEBUG_EXPECT_TRUE(loaded.ok());

    const auto& orig = trainer.operators()[0]->parameters()[0]->value().values();
    const auto& reloaded = eng.operators()[0]->parameters()[0]->value().values();
    DEBUG_EXPECT_EQ(orig.size(), reloaded.size());
    bool same = (orig.size() == reloaded.size());
    for (size_t i = 0; same && i < orig.size(); ++i) {
        if (std::fabs(orig[i] - reloaded[i]) > 1e-5f) same = false;
    }
    DEBUG_EXPECT_TRUE(same);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}