// test_yolov8_clsneg_probe.cpp - YOLOv8 负样本分类梯度诊断探针
//
// 背景：yolov8_loss.cpp 的 cls 分支默认 cls_loss_on_negatives_=false（负样本不参与 BCE），
// 且开启时梯度又除以 na（全部 anchor 数）。两种模式都可能让推理输出未训练 anchor 的假框。
//
// 本探针用仓库内单图数据集（examples/yolov8_demo/res/datasets/123.ndjson，GT bbox
// [455.941,808.207,113.388,112.077] / 1024×1024）在 CPU 上训练，然后复用 DAGTrainer 的
// val 推理可视化落 PNG；由外部脚本做像素级量框（红=预测，绿=GT）。
//
// 两种模式各产出一张：
//   build/_clsneg_probe/neg_off/val_epoch_<N>.png   （cls_loss_on_negatives=false，当前默认）
//   build/_clsneg_probe/neg_on/val_epoch_<N>.png    （cls_loss_on_negatives=true）

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/detect_dataset.h"

#include "message/print.hpp"
#include "thread/pool.hpp"

#include <string>
#include <filesystem>
#include <any>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 200;

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/123.ndjson";
}

std::string out_dir() {
    return std::string(SOURCE_DIR) + "/build/_clsneg_probe";
}

// 单次训练 + val 可视化；neg_mode: -1=不传（走默认）, 0=显式 false, 1=显式 true
void run_once(int neg_mode, const std::string& tag) {
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    auto ds = registry::DatasetRegistry::create(ds_cfg);
    if (!ds.ok()) {
        print(MES::_err, "[probe:{}] 数据集创建失败: {}", tag, ds.message());
        return;
    }
    print(MES::_inf, "[probe:{}] 样本数={}", tag, ds.value()->size());

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        print(MES::_err, "[probe:{}] 预设解析失败: {}", tag, cfg.message());
        return;
    }
    cfg.value().dataset = ds_cfg;
    if (neg_mode >= 0) cfg.value().loss.params["cls_loss_on_negatives"] = (neg_mode != 0);

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds.value().get());
    if (!built.ok()) {
        print(MES::_err, "[probe:{}] build 失败: {}", tag, built.message());
        return;
    }

    TrainConfig tc;
    tc.epochs = kEpochs;
    tc.batch_size = 1;
    tc.device = compute::compute_device::CPU;
    tc.log_every = 1;
    tc.learning_rate = 0.01f;
    tc.seed = 42;
    tc.lr_scheduler_type = "cosine";
    tc.warmup_epochs = 3;
    tc.warmup_lr = 0.001f;
    tc.final_lr = 0.0001f;
    tc.val_interval = kEpochs;   // 仅最后一轮跑 val 推理可视化
    tc.val_samples = 1;
    tc.val_conf = 0.25f;         // 放宽：同时观察低分候选框
    tc.test_on_finish = false;
    tc.visualize = false;
    tc.vis_dir = out_dir() + "/" + tag;
    tc.model_name = "probe_" + tag;

    std::error_code ec;
    std::filesystem::create_directories(tc.vis_dir, ec);

    print(MES::_inf, "[probe:{}] 开始训练 {} epoch (cls_loss_on_negatives={}) ...", tag, kEpochs,
          neg_mode < 0 ? "默认" : (neg_mode ? "true" : "false"));
    auto r = trainer.run(*ds.value(), tc);
    if (!r.ok()) {
        print(MES::_err, "[probe:{}] 训练失败: {}", tag, r.message());
        return;
    }
    print(MES::_inf, "[probe:{}] final_loss={:.6f} val_losses={} 输出目录={}",
          tag, r.value().final_loss, r.value().val_losses.size(), tc.vis_dir);
}

class clsneg_probe_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(clsneg_probe_fixture, probe_both_modes) {
    run_once(-1, "default");        // 不传参数：走修复后的默认（应为负样本参与）
    run_once(0, "explicit_off");    // 显式关掉：对照旧行为
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
