// test_yolov8_multivis_probe.cpp - 多图过拟合「解码坐标 vs GT」数值裁决探针
//
// ── 目的 ──
// 用户肉眼观察：多图 val 拼接图上「左图红框 y 正确、x 错位；右图找不到框」。
// 单图过拟合却完美。到底是坐标/可视化 bug，还是模型（分配器/损失）真的偏？
// 本探针在仓内多图数据集 examples/yolov8_demo/res/datasets/4.ndjson（4 张图，
// 正是该症状数据集）上做 CPU 过拟合训练，最后一轮 val 可视化时由 DAGTrainer 的
// [VAL-VIS] 数值仪器化逐样本打印：
//   - GT 框（画布系归一化 ltrb）与解码 pred 框（归一化 ltrb + conf）
//   - 每个 GT 的 class-agnostic best IoU（含 best pred 的 cls/conf）
//   - 中心偏差 d = best_pred 中心 − GT 中心（归一化）
// 同时「逐样本原尺寸落 PNG」（文件名带 dataset idx），与拼图互为对照。
//
// ── 如何解读输出 ──
//   · [VAL-VIS] 里 meanBestIoU 高（如 >0.7）而拼图上框肉眼偏 → 可视化/坐标 bug，
//     去查 render_inference_cells / compose_grid / 解码归一化；
//   · [VAL-VIS] 里 meanBestIoU 低（如 <0.3）或 nPred=0 → 模型/分配真偏，
//     走 R3c 方向（分配器/损失侧）；
//   · dcx 系统性同号且大 → x 轴存在系统性平移（letterbox 归一化或 stride 对齐嫌疑）；
//   · 拼图与逐样本 PNG 不一致 → 拼图 compose_grid 的 offset 问题（test_batch_visualizer 钉）。
//
// ── 数据集划分说明 ──
// 4.ndjson 的 split 是 train/val/val/train，原生 val 划分只有 2 张；而本探针要
// 「4 张全进训练 + 4 张全进可视化」，故测试内派生 AllSplitDetectDataset 把
// train/val 两个 split 统一返回全量索引（仅本探针文件内使用，不改仓库数据集资产）。
//
// 训练参数：CPU / YOLOV8N / img_size 640 / batch 1 / 150 epoch（cosine+warmup，
// seed=42）。val_interval=epochs 只在最后一轮做 val 推理可视化，val_samples=4。
// 断言为结构性（run ok / losses 有限 / 拼图 PNG 存在 / 4 个逐样本 PNG 存在），
// 不断言任何 IoU 数值——训练有随机性。

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（见 clsneg 探针同款说明）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/detect_dataset.h"

#include "message/print.hpp"
#include "thread/pool.hpp"

#include <string>
#include <filesystem>
#include <cmath>
#include <numeric>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 150;
constexpr int kNumImages = 4;   // 4.ndjson 图像总数（断言逐样本 PNG 用）

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}

std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_dir() {
    return std::string(SOURCE_DIR) + "/build/_multivis_probe";
}

// 探针专用数据集：把 train / val 两个 split 统一返回全量索引
// （4.ndjson 原生 val 只有 2 张图，本探针需要 4 张全训练 + 4 张全可视化）
class AllSplitDetectDataset : public data::DetectDataset {
public:
    AllSplitDetectDataset(const std::filesystem::path& coco_path,
                          const std::filesystem::path& images_dir,
                          size_t img_size,
                          size_t cache_size)
        : data::DetectDataset(coco_path, images_dir, img_size, cache_size) {}

    std::vector<size_t> indices_by_split(const std::string& split) const override {
        if (split == "train" || split == "val") {
            std::vector<size_t> all(size());
            std::iota(all.begin(), all.end(), static_cast<size_t>(0));
            return all;
        }
        return {};   // test：保持空 → 训练器按既有逻辑回退
    }
};

struct ProbeRun {
    bool ok = false;
    std::string message;
    std::vector<float> losses;
    float final_loss = 0.0f;
    size_t val_loss_count = 0;
    std::string prefix;   // 拼图/逐样本 PNG 的公共路径前缀
};

// 单次训练 + val 推理可视化（数值 [VAL-VIS] 日志 + 拼图 + 逐样本原尺寸 PNG）
ProbeRun run_once() {
    ProbeRun pr;
    pr.prefix = out_dir() + "/val_epoch_" + std::to_string(kEpochs);

    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    // 再走注册表创建：仅验证 ndjson→COCO 转换链路并预热 <exe_dir> 缓存；
    // 训练真正用的是下方 SOURCE_DIR 路径直接构造的实例（本仓 examples 的
    // annotations/instances.json + 4 张真图已入库），不依赖此处「下载」——
    // 旧口径「确保本地缓存就绪」不成立（缓存命中时跳过下载，且其 images_dir
    // 指向 <exe_dir> 缓存目录，与训练所用目录并非同一处）。
    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    if (!ds_reg.ok()) {
        pr.message = "注册表数据集创建失败: " + ds_reg.message();
        print(MES::_err, "[multivis] {}", pr.message);
        return pr;
    }
    print(MES::_inf, "[multivis] 注册表数据集样本数={}", ds_reg.value()->size());

    // 再用探针专用子类重建（train/val = 全量索引）
    AllSplitDetectDataset ds(dataset_root() + "/annotations/instances.json",
                             dataset_root() + "/images",
                             static_cast<size_t>(ds_cfg.img_size),
                             static_cast<size_t>(ds_cfg.cache_size));
    print(MES::_inf, "[multivis] 探针数据集样本数={} train_idx={} val_idx={}",
          ds.size(), ds.indices_by_split("train").size(), ds.indices_by_split("val").size());

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        pr.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[multivis] {}", pr.message);
        return pr;
    }
    cfg.value().dataset = ds_cfg;

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), &ds);
    if (!built.ok()) {
        pr.message = "build 失败: " + built.message();
        print(MES::_err, "[multivis] {}", pr.message);
        return pr;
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
    tc.val_samples = kNumImages; // 4 张全进拼图 + 逐样本落盘
    tc.val_conf = 0.25f;
    tc.test_on_finish = false;
    tc.visualize = false;
    tc.vis_dir = out_dir();
    tc.model_name = "multivis_probe";

    std::error_code ec;
    std::filesystem::create_directories(tc.vis_dir, ec);
    // 开跑前清掉 vis_dir 旧 PNG：残留的上轮产物会让 exists 断言假通过（质量门瑕疵教训）
    for (const auto& entry : std::filesystem::directory_iterator(tc.vis_dir, ec)) {
        if (entry.path().extension() == ".png") std::filesystem::remove(entry.path(), ec);
    }

    print(MES::_inf, "[multivis] 开始训练 {} epoch（4 图过拟合，CPU）...", kEpochs);
    auto r = trainer.run(ds, tc);
    if (!r.ok()) {
        pr.message = "训练失败: " + r.message();
        print(MES::_err, "[multivis] {}", pr.message);
        return pr;
    }

    pr.ok = true;
    pr.losses = r.value().losses;
    pr.final_loss = r.value().final_loss;
    pr.val_loss_count = r.value().val_losses.size();
    print(MES::_inf, "[multivis] final_loss={:.6f} val_losses={} 输出目录={}",
          pr.final_loss, pr.val_loss_count, tc.vis_dir);
    return pr;
}

class multivis_probe_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(multivis_probe_fixture, train_and_vis_4_images) {
    ProbeRun pr = run_once();

    // 1) 训练跑通（结构断言，不断言任何 IoU 数值——训练有随机性）
    DEBUG_ASSERT_TRUE(pr.ok);
    DEBUG_EXPECT_GT(pr.losses.size(), static_cast<size_t>(0));

    // 2) losses 全部有限（+ 明显收敛方向由日志人工核对，此处不断言数值）
    for (size_t i = 0; i < pr.losses.size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(pr.losses[i]));
    }
    DEBUG_EXPECT_TRUE(std::isfinite(pr.final_loss));
    print(MES::_inf, "[multivis] losses.size={} first={:.6f} last={:.6f} val_losses={}",
          pr.losses.size(),
          pr.losses.empty() ? 0.0f : pr.losses.front(),
          pr.losses.empty() ? 0.0f : pr.losses.back(),
          pr.val_loss_count);

    // 3) 最终 val 拼图 PNG 存在
    DEBUG_EXPECT_TRUE(std::filesystem::exists(pr.prefix + ".png"));

    // 4) 4 个逐样本原尺寸 PNG 全部存在（文件名后缀 _s<dataset_idx>）
    for (int idx = 0; idx < kNumImages; ++idx) {
        const std::string p = pr.prefix + "_s" + std::to_string(idx) + ".png";
        DEBUG_EXPECT_TRUE(std::filesystem::exists(p));
    }
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
