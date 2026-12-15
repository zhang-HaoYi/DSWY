// test_vis_per_sample_dump.cpp - C11 逐样本 PNG 落盘开关（vis_cfg.per_sample_dump）双取值钉住
//
// ── 背景（方案 C11，用户裁定）──
//   model 训练不得产出 val_epoch_N_s<idx>.png 类逐样本探针图片（val_epoch_N.png
//   拼图与曲线保留）。机制为库侧开关 TrainConfig::VisualizationConfig::
//   per_sample_dump，缺省 true 保持现状——依赖该文件名的既有测试
//   （test_yolov8_train_side_probe 等）不破。model 侧 TrainAppConfig::
//   vis_per_sample_enabled=false 经 build_train_config 接到该开关。
//
// ── 本测试按 STANDARDS §4.1 钉住两种取值的落盘行为 ──
//   1) 缺省值断言：TrainConfig{}.vis_cfg.per_sample_dump == true（现状口径）；
//   2) false 臂：val_epoch_1.png 拼图存在、val_epoch_1_s*.png 一个都不存在；
//   3) true  臂：val_epoch_1.png 拼图存在、val_epoch_1_s*.png 至少一张存在。
//   两臂同进程同数据集同 seed（epochs=1 / val_interval=1，单个 val 评估点），
//   断言全部结构性（存在性/缺省值），不判任何 IoU/loss 数值。
//
// ── 数据与产物 ──
//   数据源：examples/model/res/datasets/4.ndjson + 仓内真图（C6 复制到 model 侧
//   的 res，T3 摘除 examples/yolov8_demo 后本测试不受影响）；
//   产物：build/_vis_per_sample/<arm>/（开跑前清旧 PNG，防残留假通过）。

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（同 test_yolov8_train_side_probe）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/data/detect_dataset.h"

#include "message/print.hpp"
#include "thread/pool.hpp"

#include <filesystem>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 1;
constexpr int kValInterval = 1;

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/model/res/datasets/4.ndjson";
}

std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/model/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_vis_per_sample";
}

// 清掉目录里旧 PNG：残留上轮产物会让 exists 断言假通过（同 side_probe 教训）
void clean_old_png(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".png") std::filesystem::remove(entry, ec);
    }
}

// 数出目录里 val_epoch_N_s*.png 逐样本文件（前缀匹配 + .png 后缀）
int count_per_sample_png(const std::string& dir, const std::string& prefix) {
    int n = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::string fn = entry.path().filename().string();
        if (fn.compare(0, prefix.size(), prefix) == 0 &&
            entry.path().extension() == ".png") {
            ++n;
        }
    }
    return n;
}

struct ArmRun {
    std::string arm;
    bool ok = false;
    std::string message;
    std::string vis_dir;            // 本臂可视化目录
    bool collage_exists = false;    // val_epoch_1.png 拼图
    int per_sample_count = 0;       // val_epoch_1_s*.png 张数
};

// 单臂：build + run（epochs=1，单个 val 评估点）
ArmRun run_arm(const char* arm, bool per_sample_dump, const data::Dataset* ds) {
    ArmRun ar;
    ar.arm = arm;
    ar.vis_dir = out_root() + "/" + arm;

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        ar.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[vis-per-sample] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[vis-per-sample] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    TrainConfig tc;
    tc.epochs = kEpochs;
    tc.batch_size = 1;
    tc.device = compute::compute_device::CPU;
    tc.log_every = 1;
    tc.seed = 42;
    tc.val_interval = kValInterval;
    tc.val_samples = 0;
    tc.val_conf = 0.25f;
    tc.visualize = false;
    tc.test_on_finish = false;
    tc.vis_dir = ar.vis_dir;
    tc.model_name = std::string("vis_ps_") + arm;   // 防 ModelManager 路径互写
    tc.assigner = "cqglw_taa";
    // 本测试的被测开关：off 臂关闭逐样本落盘，on 臂显式开启（与缺省一致）
    tc.vis_cfg.per_sample_dump = per_sample_dump;

    // 开跑前清掉本臂目录旧 PNG（exists 断言防假通过）
    clean_old_png(ar.vis_dir);

    print(MES::_inf, "[vis-per-sample] 臂 {} 开跑：per_sample_dump={} vis_dir={}",
          arm, per_sample_dump, ar.vis_dir);
    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[vis-per-sample] 臂 {}: {}", arm, ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[vis-per-sample] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    ar.ok = true;
    ar.collage_exists = std::filesystem::exists(ar.vis_dir + "/val_epoch_1.png");
    ar.per_sample_count = count_per_sample_png(ar.vis_dir, "val_epoch_1_s");
    return ar;
}

class vis_dump_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(vis_dump_fixture, per_sample_dump_switch) {
    // ── 1) 缺省值钉住：新开关必须缺省开启（既有测试口径不回退）──
    {
        TrainConfig tc_default;
        DEBUG_EXPECT_TRUE(tc_default.vis_cfg.per_sample_dump);
        print(MES::_inf, "[vis-per-sample] 缺省值：vis_cfg.per_sample_dump={}（期望 true）",
              tc_default.vis_cfg.per_sample_dump);
    }

    // ── 2) 数据就绪（与 side_probe 同源的直接构造，保留原生 split）──
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;
    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    DEBUG_ASSERT_TRUE(ds_reg.ok());
    if (!ds_reg.ok()) return;

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_GT(ds.indices_by_split("val").size(), static_cast<size_t>(0));
    print(MES::_inf, "[vis-per-sample] 数据集：size={} val={}",
          ds.size(), ds.indices_by_split("val").size());

    // ── 3) 两臂顺序跑（同进程同 seed，仅 per_sample_dump 不同）──
    ArmRun arms[2] = {run_arm("off", false, &ds), run_arm("on", true, &ds)};

    for (auto& ar : arms) {
        DEBUG_ASSERT_TRUE(ar.ok);
    }
    if (!arms[0].ok || !arms[1].ok) return;

    // ── 4) 结构断言：false 臂无逐样本、true 臂有逐样本；两臂拼图都在 ──
    DEBUG_EXPECT_TRUE(arms[0].collage_exists);
    DEBUG_EXPECT_TRUE(arms[1].collage_exists);
    DEBUG_EXPECT_EQ(arms[0].per_sample_count, 0);
    DEBUG_EXPECT_GT(arms[1].per_sample_count, 0);
    print(MES::_inf,
          "[vis-per-sample] 结果：off 臂 拼图={} 逐样本={} | on 臂 拼图={} 逐样本={}",
          arms[0].collage_exists, arms[0].per_sample_count,
          arms[1].collage_exists, arms[1].per_sample_count);
}

}  // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
