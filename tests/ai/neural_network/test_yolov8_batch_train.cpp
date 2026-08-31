// test_yolov8_batch_train.cpp - 整批 [B,C,H,W] 训练路径验证（Phase4）
//
// 目标：验证 DAGTrainer 的「检测整批一次前向（标准 BN 语义）→ 逐样本损失/梯度切片 → 整批反向」
// 在 B>1 下可用、损失有限无 NaN：
//   1) 用 YOLOV8N 预设构建 DAG（含 detect head）+ yolov8 损失
//   2) 合成 2 个 64×64 检测样本（各含一个归一化框），batch_size=2 → 整批前向命中 nb=2 分支
//   3) 训练 1 epoch，断言 run ok、losses 有限且非 NaN
//
// 说明：整批 BN 为标准语义（batch 内跨样本统计），与 batch=1×N 严格不等价，故此处只验证可用性与有限性。

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
// 关键：registry 头必须在 dag_builder.h 之前，否则 AI::neural_network::runtime
//       命名空间会导致 runtime::registry::TypeRegistry 解析失败
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/registry/loss_operators.h"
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

#include <vector>
#include <string>
#include <memory>
#include <cmath>
#include <random>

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
    // 已由 yolov8_loss.cpp 静态中继注册，此处显式注册以防静态库裁剪
    if (!nn::registry::LossRegistry::is_registered("yolov8")) {
        nn::registry::LossRegistry::register_loss("yolov8",
            []() -> std::unique_ptr<nn::LossBase> {
                return std::make_unique<nn::loss::Yolov8Loss>();
            });
    }
}

constexpr size_t kImg = 64;

// 合成双样本检测数据集：每个样本一个居中归一化框
class SynthDetDataset : public nn::data::Dataset {
public:
    size_t size() const override { return 2; }

    mylib::result<nn::data::Sample> get(size_t index) const override {
        if (index >= 2) {
            return mylib::result<nn::data::Sample>::failure(
                mylib::error_code::out_of_range, "SynthDetDataset: 越界");
        }
        std::mt19937 rng(static_cast<unsigned>(1000 + index * 7));
        std::vector<float> in(3 * kImg * kImg);
        for (auto& v : in) v = static_cast<float>(rng() % 1000) / 1000.0f;

        nn::data::Sample s;
        s.input = nn::Tensor({3, kImg, kImg}, in);
        // 单框：[class_id, l, t, r, b]（画布系归一化，几何有效：l<r 且 t<b）
        // 宽高 0.6，中心随样本略偏：index0 中心(0.5,0.5)，index1 中心(0.45,0.55)
        if (index == 0) {
            s.target = nn::Tensor({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});
        } else {
            s.target = nn::Tensor({1, 5}, {0.0f, 0.15f, 0.25f, 0.75f, 0.85f});
        }
        return mylib::result<nn::data::Sample>::success(std::move(s));
    }
};

} // namespace

class yolov8_batch_train_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { register_yolov8_loss(); }
    void tear_down() override {}
};

DEBUG_TEST_F(yolov8_batch_train_fixture, batched_forward_train_1_epoch) {
    auto config_result = nn::ConfigParser::parse_json(nn::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config_result.ok());
    if (!config_result.ok()) {
        print(MES::_err, "配置解析失败: {}", config_result.message());
        return;
    }
    // 损失须为 yolov8 才会走检测整批路径
    DEBUG_EXPECT_STREQ(config_result.value().loss.type.c_str(), "yolov8");

    // detect head 的 num_classes 预设为 "auto"，但 build 无 DetectDataset 时无法推断，
    // 此处显式指定为 1（本测试只有 class 0 目标），使 DetectHeadOperator::setup 可成功。
    for (auto& op : config_result.value().operators) {
        if (op.type == "detect_head") {
            op.params["num_classes"] = 1;
        }
    }

    nn::training::DAGTrainer trainer;
    auto build_res = trainer.build(config_result.value());
    DEBUG_EXPECT_TRUE(build_res.ok());
    if (!build_res.ok()) {
        print(MES::_err, "DAGTrainer build 失败: {}", build_res.message());
        return;
    }

    SynthDetDataset ds;
    nn::training::TrainConfig cfg;
    cfg.epochs = 1;
    cfg.batch_size = 2;   // 双样本 → 整批 BN (nb=2)
    cfg.log_every = 0;
    cfg.learning_rate = 0.001f;
    cfg.seed = 42;

    auto run_res = trainer.run(ds, cfg);
    DEBUG_EXPECT_TRUE(run_res.ok());
    if (!run_res.ok()) {
        print(MES::_err, "训练失败: {}", run_res.message());
        return;
    }
    const auto& result = run_res.value();
    DEBUG_EXPECT_TRUE(result.ok);
    if (!result.ok) {
        print(MES::_err, "训练结果 message: {}", result.message);
        return;
    }
    DEBUG_EXPECT_EQ(result.losses.size(), static_cast<size_t>(1));

    float loss = result.losses.empty() ? 0.0f : result.losses.front();
    print(MES::_inf, "[BATCH-TRAIN] 整批 nb=2 单 epoch avg_loss = {}", loss);
    // 损失必须有限且非 NaN
    DEBUG_EXPECT_TRUE(std::isfinite(loss));
    DEBUG_EXPECT_TRUE(loss == loss);   // 非 NaN
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}