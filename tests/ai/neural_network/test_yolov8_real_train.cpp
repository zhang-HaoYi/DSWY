// test_yolov8_real_train.cpp - YOLOv8 真实数据集训练流水线验证
//
// 验证完整链路：NDJSON → DetectDataset → DAGBuilder → DAGTrainer → 训练循环
// 使用小型检测数据集做 smoke test，验证管道不崩溃、损失可计算

#include <debug/test.hpp>
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"

// 注意：operator_registry.h 和 loss_registry.h 必须在 dag_builder.h 之前
// 否则 AI::neural_network::runtime 命名空间会导致 runtime::registry::TypeRegistry 解析失败
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/data/ndjson_converter.h"
#include "AI/neural_network/registry/dataset_registry.h"

// 强制链接静态库中的算子注册对象
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/registry/loss_operators.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/loss_registry.h"

#include "message/print.hpp"
#include "thread/pool.hpp"

// stb_image 实现宏（仅在本源文件定义一次）
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <iostream>
#include <string>

namespace {
void force_register() {
    using namespace AI::neural_network::operators;
    Conv2dOperator c; (void)c;
    BatchNormOperator b; (void)b;
    SiluOperator s; (void)s;
    DenseOperator d; (void)d;
    ActivationOperator a(ActivationType::RELU); (void)a;
    UpsampleOperator u; (void)u;
    ConcatOperator cat; (void)cat;
    // C2f/SPPF/DetectHead 需要 config 才能构造，但实例化即可触发链接
    C2fOperator c2f; (void)c2f;
    SPPFOperator sppf; (void)sppf;
    DetectHeadOperator dh; (void)dh;
    MseLoss ml; (void)ml;
    CrossEntropyLoss ce; (void)ce;
    CiouLoss ciou; (void)ciou;
    DflLoss dfl; (void)dfl;
    BinaryCrossEntropyLoss bce; (void)bce;
    FocalLoss focal; (void)focal;
    HuberLoss huber; (void)huber;

    // 手动注册 yolov8 损失函数
    AI::neural_network::registry::LossRegistry::register_loss("yolov8",
        []() -> std::unique_ptr<AI::neural_network::LossBase> {
            return std::make_unique<AI::neural_network::loss::Yolov8Loss>();
        });
}
}

static const std::string DEFAULT_NDJSON = "E:\\下载\\123.ndjson";

class yolov8_real_train_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        force_register();
        ndjson_path = DEFAULT_NDJSON;

        // 设置数据集配置（config.dataset 驱动）
        dataset_config.type = "ndjson";
        dataset_config.path = ndjson_path;
        dataset_config.img_size = 640;
        dataset_config.cache_size = 32;
        dataset_config.download_images = true;
    }
    std::string ndjson_path;
    AI::neural_network::data::DatasetConfig dataset_config;
};

// ── 测试 1: 加载数据集 ──
DEBUG_TEST_F(yolov8_real_train_fixture, load_dataset) {
    auto ds = AI::neural_network::registry::DatasetRegistry::create(dataset_config);
    DEBUG_EXPECT_TRUE(ds.ok());
    if (ds.ok()) {
        print(MES::_inf, "数据集加载成功，样本数: {}", ds.value()->size());
        auto sample = ds.value()->get(0);
        if (sample.ok()) {
            print(MES::_inf, "输入: [{}, {}, {}] 目标: [{}, {}]",
                sample.value().input.dim(0), sample.value().input.dim(1), sample.value().input.dim(2),
                sample.value().target.dim(0), sample.value().target.dim(1));
        }
    }
}

// ── 测试 2: 构建 DAG（通过 DAGTrainer 解析 auto num_classes）──
DEBUG_TEST_F(yolov8_real_train_fixture, build_dag) {
    auto ds = AI::neural_network::registry::DatasetRegistry::create(dataset_config);

    auto config = AI::neural_network::ConfigParser::parse_json(
        AI::neural_network::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config.ok());
    if (!config.ok()) {
        print(MES::_err, "parse_json 失败: {}", config.message());
        return;
    }

    // 使用 DAGTrainer 解析 auto num_classes
    AI::neural_network::training::DAGTrainer trainer;
    auto build_result = trainer.build(config.value(), ds.ok() ? ds.value().get() : nullptr);
    DEBUG_EXPECT_TRUE(build_result.ok());
    if (!build_result.ok()) {
        print(MES::_err, "DAG build 失败: {}", build_result.message());
    }
}

// ── 测试 3: 构建 DAGTrainer ──
DEBUG_TEST_F(yolov8_real_train_fixture, build_dag_trainer) {
    auto ds = AI::neural_network::registry::DatasetRegistry::create(dataset_config);

    auto config = AI::neural_network::ConfigParser::parse_json(
        AI::neural_network::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config.ok());
    if (!config.ok()) {
        print(MES::_err, "parse_json 失败: {}", config.message());
        return;
    }

    AI::neural_network::training::DAGTrainer trainer;
    auto build_result = trainer.build(config.value(), ds.ok() ? ds.value().get() : nullptr);
    DEBUG_EXPECT_TRUE(build_result.ok());
}

// ── 测试 4: YOLOv8n 完整模型训练 10 epoch ──
DEBUG_TEST_F(yolov8_real_train_fixture, train_1_epoch) {
    auto ds = AI::neural_network::registry::DatasetRegistry::create(dataset_config);
    DEBUG_EXPECT_TRUE(ds.ok());
    if (!ds.ok()) return;

    auto config = AI::neural_network::ConfigParser::parse_json(
        AI::neural_network::yolov8::presets::YOLOV8N_JSON);
    DEBUG_EXPECT_TRUE(config.ok());
    if (!config.ok()) {
        print(MES::_err, "parse_json 失败: {}", config.message());
        return;
    }

    // 将 dataset_config 注入 config（演示 config.dataset 驱动模式）
    config.value().dataset = dataset_config;

    AI::neural_network::training::DAGTrainer trainer;
    auto build_result = trainer.build(config.value(), ds.value().get());
    DEBUG_EXPECT_TRUE(build_result.ok());
    if (!build_result.ok()) {
        print(MES::_err, "DAGTrainer build 失败: {}", build_result.message());
        return;
    }

    AI::neural_network::training::TrainConfig train_cfg;
    train_cfg.epochs = 10;
    train_cfg.batch_size = 1;
    train_cfg.log_every = 1;
    train_cfg.learning_rate = 0.01f;
    train_cfg.seed = 42;
    train_cfg.visualize = true;
    train_cfg.visualize_every = 1;
    // 学习率调度：warmup 3 轮 + 余弦退火
    train_cfg.lr_scheduler_type = "cosine";
    train_cfg.warmup_epochs = 3;
    train_cfg.warmup_lr = 0.001f;
    train_cfg.final_lr = 0.0001f;
    // 验证间隔 + test 评估（数据集仅 1 张 train，val/test 为空，代码路径会被跳过但不崩溃）
    train_cfg.val_interval = 5;
    train_cfg.val_samples = 4;
    train_cfg.val_conf = 0.25f;
    train_cfg.test_on_finish = true;
    train_cfg.test_samples = 0;

    print(MES::_inf, "开始 YOLOv8n 10 轮训练（warmup=3, cosine, lr={}→{}）...",
        train_cfg.warmup_lr, train_cfg.final_lr);
    auto t0 = std::chrono::steady_clock::now();
    auto result = trainer.run(*ds.value(), train_cfg);
    auto t1 = std::chrono::steady_clock::now();
    float total_ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

    print(MES::_inf, "训练完成: ok={} final_loss={} losses={} time={:.0f}ms message={}",
        result.ok(), result.value().final_loss, result.value().losses.size(),
        total_ms, result.value().message);

    DEBUG_EXPECT_TRUE(result.ok());
    if (result.ok()) {
        for (size_t i = 0; i < result.value().losses.size(); ++i) {
            print(MES::_inf, "  Epoch {}: loss={:.6f}", i + 1, result.value().losses[i]);
        }
        if (result.value().losses.size() >= 2) {
            float first = result.value().losses.front();
            float last = result.value().losses.back();
            print(MES::_inf, "  损失趋势: {:.6f} → {:.6f} ({})",
                first, last, last <= first ? "收敛" : "未收敛");
        }
        // 验证 val/test 评估结果
        print(MES::_inf, "  val_losses: {} 个, test_loss: {:.6f}",
            result.value().val_losses.size(), result.value().test_loss);
        for (size_t i = 0; i < result.value().val_losses.size(); ++i) {
            print(MES::_inf, "  Epoch {}: val_loss={:.6f}",
                result.value().val_epochs[i], result.value().val_losses[i]);
        }
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
