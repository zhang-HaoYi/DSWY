// test_detection_loss.cpp - YOLOv8 配置驱动损失（CiouLoss / DflLoss）单元 + Trainer 集成测试
// 验证：
//   - CiouLoss 前向（已知两框的 1-CIoU 值合理）
//   - CiouLoss 梯度与中心差分数值梯度一致（rel_error < 1e-2）
//   - DflLoss 前向
//   - DflLoss 梯度与中心差分数值梯度一致（rel_error < 1e-2）
//   - Trainer 配置 loss type="ciou"/"dfl" 在 dense 链上可正常训练（返回 ok）
// 使用 DEBUG_TEST_F 框架（参照 test_trainer.cpp）

#include "debug/test.hpp"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/training/trainer.h"
#include "AI/neural_network/data/dataset.h"

#include <vector>
#include <string>
#include <memory>
#include <cmath>

using namespace AI::neural_network;
using namespace AI::neural_network::operators;

// ── 数值梯度工具（中心差分）──
// 对损失函数 f(pred) 在参数索引 idx 处的数值偏导
template<typename F>
static float central_diff(const F& fn, const std::vector<float>& pred,
                          size_t idx, float h = 1e-4f) {
    std::vector<float> pp = pred, pm = pred;
    pp[idx] += h;
    pm[idx] -= h;
    const float f_plus = fn(pp);
    const float f_minus = fn(pm);
    return (f_plus - f_minus) / (2.0f * h);
}

// 相对误差（含 0 梯度保护）
static float rel_error(float a, float b) {
    return std::fabs(a - b) / (std::fabs(b) + 1e-10f);
}

class detection_loss_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ═══════════════════ CiouLoss ═══════════════════

DEBUG_TEST_F(detection_loss_fixture, ciou_forward_reasonable) {
    // pred 与 target 均为 [4]（cx,cy,w,h）
    Tensor pred({4}, {50.0f, 50.0f, 40.0f, 30.0f});
    Tensor near({4}, {52.0f, 51.0f, 42.0f, 32.0f});
    Tensor far({4}, {80.0f, 80.0f, 30.0f, 30.0f});

    CiouLoss loss;
    auto l_near = loss.compute(pred, near);
    auto l_far = loss.compute(pred, far);
    DEBUG_EXPECT_TRUE(l_near.ok());
    DEBUG_EXPECT_TRUE(l_far.ok());

    // 1-CIoU：重叠越少损失越大。near 应落在 (0,1)；far 可能 >1（CIoU 可为负），保证有限且更大
    DEBUG_EXPECT_TRUE(l_near.value() > 0.0f && l_near.value() < 1.0f);
    DEBUG_EXPECT_TRUE(std::isfinite(l_far.value()));
    DEBUG_EXPECT_TRUE(l_far.value() > 0.0f);
    DEBUG_EXPECT_TRUE(l_near.value() < l_far.value());

    // 完全一致的框 -> 损失接近 0
    auto l_same = loss.compute(pred, pred);
    DEBUG_EXPECT_TRUE(l_same.ok());
    DEBUG_EXPECT_FLOAT_EQ(0.0f, l_same.value(), 1e-2f);

    // 尺寸不匹配应失败
    Tensor bad({8}, {1,2,3,4,5,6,7,8});
    auto l_bad = loss.compute(pred, bad);
    DEBUG_EXPECT_TRUE(!l_bad.ok());
}

DEBUG_TEST_F(detection_loss_fixture, ciou_gradient_finite_diff) {
    // pred [4], target [4]，单框
    const std::vector<float> pred = {45.0f, 55.0f, 35.0f, 25.0f};
    const std::vector<float> target = {50.0f, 50.0f, 40.0f, 30.0f};
    const float h = 1e-3f;

    // compute 包装（返回单框损失，输入为 4 坐标）
    auto fn = [&](const std::vector<float>& p) -> float {
        Tensor pt({4}, p);
        Tensor tg({4}, target);
        CiouLoss loss;
        auto r = loss.compute(pt, tg);
        return r.ok() ? r.value() : -1.0f;
    };

    Tensor pt({4}, pred);
    Tensor tg({4}, target);
    CiouLoss loss;
    auto g = loss.gradient(pt, tg);
    DEBUG_EXPECT_TRUE(g.ok());
    const auto& gv = g.value().values();

    // 逐参数校验数值梯度
    for (size_t k = 0; k < 4; ++k) {
        const float num = central_diff(fn, pred, k, h);
        const float ana = gv[k];
        DEBUG_EXPECT_TRUE(std::isfinite(ana) && std::isfinite(num));
        DEBUG_EXPECT_LT(rel_error(ana, num), 1e-2f);
    }
}

// ═══════════════════ DflLoss ═══════════════════

DEBUG_TEST_F(detection_loss_fixture, dfl_forward_reasonable) {
    // pred [reg_max]，target [1]（连续位置）
    const size_t reg_max = 8;
    Tensor pred({reg_max}, {0.5f, 0.7f, 1.2f, 0.3f, 0.1f, 0.2f, 0.4f, 0.1f});
    Tensor target({1}, {4.3f});

    DflLoss loss;
    auto r = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(r.ok());
    // 交叉熵损失应为正
    DEBUG_EXPECT_TRUE(r.value() > 0.0f);
    DEBUG_EXPECT_TRUE(std::isfinite(r.value()));

    // 尺寸不匹配应失败
    Tensor bad({5}, {1,2,3,4,5});
    auto r_bad = loss.compute(pred, bad);
    DEBUG_EXPECT_TRUE(!r_bad.ok());
}

DEBUG_TEST_F(detection_loss_fixture, dfl_gradient_finite_diff) {
    const size_t reg_max = 8;
    std::vector<float> pred = {0.6f, 0.8f, -0.4f, 1.5f, -1.2f, 0.9f, 0.3f, -0.7f};
    const std::vector<float> target = {3.6f};
    const float h = 1e-4f;

    auto fn = [&](const std::vector<float>& p) -> float {
        Tensor pt({reg_max}, p);
        Tensor tg({1}, target);
        DflLoss loss;
        auto r = loss.compute(pt, tg);
        return r.ok() ? r.value() : -1.0f;
    };

    Tensor pt({reg_max}, pred);
    Tensor tg({1}, target);
    DflLoss loss;
    auto g = loss.gradient(pt, tg);
    DEBUG_EXPECT_TRUE(g.ok());
    const auto& gv = g.value().values();

    DEBUG_EXPECT_EQ(gv.size(), reg_max);
    for (size_t k = 0; k < reg_max; ++k) {
        const float num = central_diff(fn, pred, k, h);
        const float ana = gv[k];
        DEBUG_EXPECT_TRUE(std::isfinite(ana) && std::isfinite(num));
        DEBUG_EXPECT_LT(rel_error(ana, num), 1e-2f);
    }
}

// ═══════════════════ Trainer 配置驱动损失 ═══════════════════

// 通用回归数据集：输入 in_dim，输出 out_dim（y = 2x + 1 逐元素）
class DenseRegDataset : public data::Dataset {
public:
    DenseRegDataset(size_t n, size_t in_dim, size_t out_dim)
        : n_(n), in_(in_dim), out_(out_dim) {}

    size_t size() const override { return n_; }

    mylib::result<data::Sample> get(size_t index) const override {
        if (index >= n_) {
            return mylib::result<data::Sample>::failure(
                mylib::error_code::out_of_range, "DenseRegDataset: 越界");
        }
        data::Sample s;
        std::vector<float> x(in_);
        std::vector<float> t(out_);
        for (size_t k = 0; k < in_; ++k) {
            float v = static_cast<float>((index * 7 + k * 3) % 100) / 100.0f;  // [0,1)
            x[k] = v;
        }
        for (size_t k = 0; k < out_; ++k) {
            t[k] = 2.0f * x[k % in_] + 1.0f;   // 值域约 [1,3]
        }
        s.input = Tensor({in_}, x);
        s.target = Tensor({out_}, t);
        return mylib::result<data::Sample>::success(std::move(s));
    }

private:
    size_t n_, in_, out_;
};

// dense 链配置：in -> hidden -> out
static std::vector<OperatorConfig> make_dense(size_t in, size_t hidden, size_t out) {
    OperatorConfig c1, c2;
    c1.type = "dense";
    c1.params["in_features"] = static_cast<int>(in);
    c1.params["out_features"] = static_cast<int>(hidden);
    c2.type = "dense";
    c2.params["in_features"] = static_cast<int>(hidden);
    c2.params["out_features"] = static_cast<int>(out);
    return {c1, c2};
}

DEBUG_TEST_F(detection_loss_fixture, trainer_ciou_configured) {
    // dense 链 3->8->4，loss type="ciou"，输出 [4] 供 CIoU 使用
    DenseRegDataset ds(20, 3, 4);
    data::DataLoader loader(8, /*shuffle=*/false, 42);
    auto batches_res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(batches_res.ok());

    training::TrainConfig cfg;
    cfg.epochs = 3;
    cfg.learning_rate = 1e-3f;
    cfg.seed = 7;
    cfg.loss.type = "ciou";
    training::Trainer trainer(cfg);
    auto r = trainer.run(make_dense(3, 8, 4), batches_res.value());
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(r.value().ok);
    DEBUG_EXPECT_EQ(r.value().losses.size(), static_cast<size_t>(3));
    // 损失应为有限正数
    for (float l : r.value().losses) DEBUG_EXPECT_TRUE(std::isfinite(l) && l >= 0.0f);
}

DEBUG_TEST_F(detection_loss_fixture, trainer_dfl_configured) {
    // dense 链 3->16->16，loss type="dfl"，输出 [16]=reg_max，target [1]（位置值域 [1,3]）
    DenseRegDataset ds(20, 3, 1);
    data::DataLoader loader(8, /*shuffle=*/false, 42);
    auto batches_res = loader.load_batches(ds);
    DEBUG_EXPECT_TRUE(batches_res.ok());

    training::TrainConfig cfg;
    cfg.epochs = 3;
    cfg.learning_rate = 1e-3f;
    cfg.seed = 7;
    cfg.loss.type = "dfl";
    training::Trainer trainer(cfg);
    auto r = trainer.run(make_dense(3, 16, 16), batches_res.value());
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(r.value().ok);
    DEBUG_EXPECT_EQ(r.value().losses.size(), static_cast<size_t>(3));
    for (float l : r.value().losses) DEBUG_EXPECT_TRUE(std::isfinite(l) && l >= 0.0f);
}

// 注册表应含 ciou / dfl
DEBUG_TEST_F(detection_loss_fixture, registry_has_ciou_dfl) {
    DEBUG_EXPECT_TRUE(registry::LossRegistry::is_registered("ciou"));
    DEBUG_EXPECT_TRUE(registry::LossRegistry::is_registered("dfl"));
    auto c = registry::LossRegistry::create("ciou");
    auto d = registry::LossRegistry::create("dfl");
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(d.ok());
    DEBUG_EXPECT_STREQ(c.value()->type().c_str(), "ciou");
    DEBUG_EXPECT_STREQ(d.value()->type().c_str(), "dfl");
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 内置损失注册（ciou/dfl/yolov8 等）收敛为显式惰性注册（builtin_registry），
    // 兄弟测试均在 main/setup 调本函数——本测试缺此调用致注册表查询恒空，补上
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}