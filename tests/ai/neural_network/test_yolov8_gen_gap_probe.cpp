// test_yolov8_gen_gap_probe.cpp - 双臂分配器泛化差距探针（cqglw_taa vs task_aligned）
//
// ── 回答哪两个疑点 ──
// 1. 拼图形态不匹配：上轮探针是 1 图（clsneg）或 4 图全训练全可视（multivis），
//    而用户验证场景是「4.ndjson 原生 split（train/val/val/train）+ val 2 张未见图」
//    的双图拼接。本探针直接用 DetectDataset 原生划分（train=2 训练 / val=2 未见），
//    每轮 val 拼图恰好是 2 张未见图，与用户场景同形态。
// 2. 魔改 TAA（cqglw_taa）是否过拟合、泛化差：同一进程内双臂同条件对照——
//    臂 A = cqglw_taa（当前默认），臂 B = 官方 task_aligned，其余超参/种子/数据全同。
//
// ── 怎么解读输出（只看数据，不断言数值）──
//   · 臂 A 最后一轮 [VAL-VIS] meanBestIoU 显著低于臂 B → cqglw_taa 泛化差坐实；
//   · 两臂都低 → 2 图训练本身泛化难，与分配器无关；
//   · 两臂都高 → 泛化无罪，回到用户数据/可视化问题。
//   以上解读口径的前提是「真图数据」——图缺失时 DetectDataset 会静默走
//   generate_placeholder 确定性占位噪声（在固定噪声上训两臂数字全部无效）；
//   本探针由「数据就绪结构性断言」（标注 file_name 在实际 images_dir 下全部
//   exists，先于任何 trainer.run）守护该前提，任一缺失即响亮红。
//   每臂结束打印 final train loss + val_loss 全曲线（val_interval=25，共 6 个点），
//   [VAL-VIS] 日志由 DAGTrainer 自然打印（含每轮 val 的 meanBestIoU summary）。
//   最后打印双臂对照表 + 臂隔离自证（两臂 loss 轨迹逐位对比）。
//
// ── 臂隔离说明 ──
//   分配器注入走 TrainConfig.assigner → DAGTrainer::run 显式写 assigner_type
//   （Yolov8Loss::setup 累积语义：params 显式带该键才更新）。两臂都显式设置。
//   DAGTrainer 未公开 loss_fn_ 访问器，无法程序化读取内部生效分配器实例；
//   故臂隔离自证采用三层证据：① 打印每臂传入的 tc.assigner；
//   ② 注册表按名创建并打印实例 type()（名→类映射自检）；
//   ③ 同种子同数据下两臂 loss 轨迹必须不同（若逐位相同 ⇒ 注入未生效 ⇒ 红）。
//   test_dag_trainer 的 run_injects_assigner_only_when_explicit 已钉住注入路径本身。
//
// ── 训练条件（双臂完全一致）──
//   YOLOV8N / img_size 640 / batch 1 / 150 epoch / CPU / seed 42 /
//   cosine + warmup(3) / val_interval=25（val_loss 曲线 + 6 次 vis，可接受）/
//   val_samples=0（val 全量 2 张进拼图）/ val_conf 0.25 / visualize=false /
//   test_on_finish=false / model_name 带臂名防 ModelManager 路径互写。
//   断言全部结构性（run ok / losses 有限 / val_losses 非空 / 末轮 vis 产物存在 /
//   两臂轨迹不同），不断言任何 IoU/loss 数值大小——训练有随机性。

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
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（见 clsneg 探针同款说明）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/data/detect_dataset.h"

#include "message/print.hpp"
#include "thread/pool.hpp"
#include "parser/json/json_value.h"

#include <string>
#include <filesystem>
#include <cmath>
#include <fstream>
#include <iterator>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 150;
constexpr int kValInterval = 25;   // 6 个 val 点（25/50/…/150），同时触发 6 次 vis

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}

// 数据集根目录（SOURCE_DIR 下 examples 仓内资产：COCO 标注 + 4 张真图）。
// 与 multivis 探针完全同源——不走 <exe_dir>/res/datasets/4 缓存（那里 images/
// 为空、缓存命中又跳过下载，图缺失会静默走占位噪声，上轮质量门教训）。
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_gen_gap_probe";
}

// 单臂运行结果（供末尾对照表与结构断言）
struct ArmRun {
    std::string arm;                 // 分配器类型名（cqglw_taa / task_aligned）
    bool ok = false;
    std::string message;
    std::vector<float> losses;       // 每 epoch train loss
    float final_loss = 0.0f;
    std::vector<float> val_losses;   // 每个 val_interval 的 val 平均损失
    std::vector<int> val_epochs;     // 与 val_losses 对应（1-based epoch）
    std::string vis_dir;             // 本臂可视化目录
    std::string prefix;              // 末轮拼图/逐样本 PNG 公共前缀
};

// 清掉目录里旧 PNG：残留上轮产物会让 exists 断言假通过（上轮质量门瑕疵教训）
void clean_old_png(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".png") std::filesystem::remove(entry.path(), ec);
    }
}

// 单臂：build + run（两臂顺序跑在同一进程，数据集共享只建一次）
ArmRun run_arm(const std::string& arm, const data::Dataset* ds) {
    ArmRun ar;
    ar.arm = arm;
    ar.vis_dir = out_root() + "/" + arm;
    ar.prefix = ar.vis_dir + "/val_epoch_" + std::to_string(kEpochs);

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        ar.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[gen-gap] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[gen-gap] 臂 {}: {}", arm, ar.message);
        return ar;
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
    tc.val_interval = kValInterval;
    tc.val_samples = 0;              // 0=不截断，val 全量 2 张进拼图
    tc.val_conf = 0.25f;
    tc.visualize = false;
    tc.test_on_finish = false;
    tc.vis_dir = ar.vis_dir;
    tc.model_name = "gen_gap_" + arm;   // 防 ModelManager 路径互写
    // 两臂都显式设置（Yolov8Loss::setup 累积语义：显式键才更新，缺键保留旧值）
    tc.assigner = arm;

    // 开跑前清掉本臂目录旧 PNG（exists 断言防假通过）
    clean_old_png(tc.vis_dir);

    print(MES::_inf,
          "[gen-gap] ========== 臂 {} 开始：tc.assigner={} epochs={} val_interval={} vis_dir={} ==========",
          arm, *tc.assigner, tc.epochs, tc.val_interval, tc.vis_dir);

    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[gen-gap] 臂 {}: {}", arm, ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[gen-gap] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    ar.ok = true;
    ar.losses = r.value().losses;
    ar.final_loss = r.value().final_loss;
    ar.val_losses = r.value().val_losses;
    ar.val_epochs = r.value().val_epochs;

    // ── 臂汇总：final train loss + val_loss 全曲线 ──
    print(MES::_inf, "[gen-gap] 臂 {} 汇总：final_train_loss={:.6f} epochs={}",
          arm, ar.final_loss, ar.losses.size());
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[gen-gap] 臂 {} val_loss 曲线：{}", arm, curve);
    return ar;
}

class gen_gap_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(gen_gap_fixture, dual_arm_generalization_gap) {
    // ── 0) 名→类映射自检：注册表按臂名创建，实例 type() 必须与请求一致 ──
    for (const char* arm : {"cqglw_taa", "task_aligned"}) {
        auto created = registry::AssignerRegistry::create(arm);
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), arm);
            print(MES::_inf, "[gen-gap] 分配器注册表自检：名 '{}' → 实例 type()='{}'",
                  arm, created.value()->type());
        }
    }

    // ── 1) 数据：与 multivis 探针完全同源的构造（照搬其两段式，保留原生 split）──
    //    ① 注册表创建：仅做 ndjson→COCO 转换链路自检 + <exe_dir> 缓存预热；
    //       旧口径「触发下载确保本地缓存就绪」不成立——缓存命中时直接返回、
    //       根本不下载，其 images_dir 固定指向 <exe_dir>/res/datasets/4/images
    //       （本机该目录为空），图缺失会静默走 generate_placeholder 占位噪声。
    //       故训练不取此实例，仅打印样本数作链路自检。
    //    ② 真正训练的数据集：直接从 SOURCE_DIR 下 examples 的 COCO 标注 +
    //       仓内真图目录构造（与 multivis 同源），保留 4.ndjson 原生 split
    //       （train=2 训练 / val=2 未见图），不加 split 覆盖子类。
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    if (!ds_reg.ok()) {
        print(MES::_err, "[gen-gap] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }
    print(MES::_inf, "[gen-gap] 注册表数据集样本数={}（仅链路自检，训练不取此实例）",
          ds_reg.value()->size());

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));   // 构造失败会静默清空 images_

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[gen-gap] 原生划分：size={} train={} val={}",
          ds.size(), train_idx.size(), val_idx.size());
    DEBUG_EXPECT_GT(train_idx.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_GT(val_idx.size(), static_cast<size_t>(0));   // val 生效（用户场景=2 张未见图）

    // ── 1b) 数据就绪结构性断言（防回归；先于任何 trainer.run）──
    //    解析实际生效的 COCO 标注拿全部 file_name，在数据集实际 images_dir
    //    （DetectDataset::images_dir() 只读访问器）下逐个 exists；任一缺失即
    //    响亮红。generate_placeholder 调用点附近无任何标志/统计可读（仅打印
    //    占位告警），故以「标注文件名在实际 images_dir 下全部存在」为判据：
    //    它直接覆盖 detect_dataset.cpp 的 exists 分支——上轮双臂占位噪声事故
    //    正是该分支 file_name 全部不存在所致。
    {
        std::ifstream ifs(coco_path, std::ios::binary);
        DEBUG_EXPECT_TRUE(ifs.is_open());
        std::string content((std::istreambuf_iterator<char>(ifs)),
                            std::istreambuf_iterator<char>());
        auto root = parser::json::json_value::parse(content);
        DEBUG_EXPECT_TRUE(root.is_object());

        std::vector<std::string> file_names;
        if (root.is_object() && root["images"].is_array()) {
            for (const auto& im : root["images"].as_array()) {
                if (im.is_object() && im["file_name"].is_string()) {
                    file_names.push_back(im["file_name"].as_string());
                }
            }
        }
        // 标注张数必须与数据集实际加载张数一致（防解析口径漂移）
        DEBUG_EXPECT_EQ(file_names.size(), ds.size());
        DEBUG_EXPECT_GT(file_names.size(), static_cast<size_t>(0));

        size_t n_exists = 0;
        for (const auto& fn : file_names) {
            const auto p = ds.images_dir() / fn;
            const bool ok = std::filesystem::exists(p);
            if (ok) {
                ++n_exists;
            } else {
                print(MES::_err,
                      "[gen-gap] 数据就绪断言失败：{} 在实际 images_dir 下不存在（将走占位噪声）",
                      p.string());
            }
            DEBUG_EXPECT_TRUE(ok);
        }
        print(MES::_inf, "[gen-gap] 数据就绪断言：images_dir={} 标注 {} 张，exists {}/{}",
              ds.images_dir().string(), file_names.size(), n_exists, file_names.size());
    }

    // ── 2) 双臂顺序跑（同进程、同数据集实例、同种子同超参，仅 tc.assigner 不同）──
    ArmRun arm_a = run_arm("cqglw_taa", &ds);      // 臂 A：魔改 TAA（当前默认）
    ArmRun arm_b = run_arm("task_aligned", &ds);   // 臂 B：官方 task_aligned

    // ── 3) 结构断言（不断言任何 IoU/loss 数值大小）──
    DEBUG_ASSERT_TRUE(arm_a.ok);
    DEBUG_ASSERT_TRUE(arm_b.ok);
    if (!arm_a.ok || !arm_b.ok) return;

    for (const ArmRun* ar : {&arm_a, &arm_b}) {
        // losses 有限非 NaN
        DEBUG_EXPECT_GT(ar->losses.size(), static_cast<size_t>(0));
        for (size_t i = 0; i < ar->losses.size(); ++i) {
            DEBUG_EXPECT_TRUE(std::isfinite(ar->losses[i]));
        }
        DEBUG_EXPECT_TRUE(std::isfinite(ar->final_loss));
        // val_losses 非空（val_interval=25 生效）
        DEBUG_EXPECT_GT(ar->val_losses.size(), static_cast<size_t>(0));
        for (size_t i = 0; i < ar->val_losses.size(); ++i) {
            DEBUG_EXPECT_TRUE(std::isfinite(ar->val_losses[i]));
        }
        // 末轮 vis 产物：拼图 1 张 + 每个 val 样本一张 _s<idx>.png（按实际 val 样本数动态推导）
        DEBUG_EXPECT_TRUE(std::filesystem::exists(ar->prefix + ".png"));
        for (size_t vi = 0; vi < val_idx.size(); ++vi) {
            const std::string sp = ar->prefix + "_s" + std::to_string(val_idx[vi]) + ".png";
            DEBUG_EXPECT_TRUE(std::filesystem::exists(sp));
        }
        print(MES::_inf, "[gen-gap] 臂 {} 末轮 vis 产物：拼图 {} + 逐样本 {} 张（val 样本数 {}）",
              ar->arm, std::filesystem::exists(ar->prefix + ".png"), val_idx.size(),
              val_idx.size());
    }

    // ── 4) 臂隔离自证：同种子同数据下两臂 loss 轨迹必须不同 ──
    //    （若逐位相同 ⇒ tc.assigner 注入未生效 ⇒ 两臂实际同一分配器 ⇒ 红）
    bool trajectories_identical =
        (arm_a.losses.size() == arm_b.losses.size());
    if (trajectories_identical) {
        for (size_t i = 0; i < arm_a.losses.size(); ++i) {
            if (arm_a.losses[i] != arm_b.losses[i]) { trajectories_identical = false; break; }
        }
    }
    DEBUG_EXPECT_TRUE(!trajectories_identical);

    // ── 5) 双臂对照表（数据呈现，判读口径见头注释）──
    print(MES::_inf, "[gen-gap] ==================== 双臂对照表 ====================");
    for (const ArmRun* ar : {&arm_a, &arm_b}) {
        std::string curve;
        for (size_t i = 0; i < ar->val_losses.size(); ++i) {
            if (i) curve += " ";
            curve += "e" + std::to_string(i < ar->val_epochs.size() ? ar->val_epochs[i] : 0)
                     + "=" + std::to_string(ar->val_losses[i]);
        }
        print(MES::_inf,
              "[gen-gap] 臂 {}（tc.assigner={}）：final_train={:.6f} val_curve=[{}] vis_dir={}",
              ar->arm, ar->arm, ar->final_loss, curve, ar->vis_dir);
    }
    print(MES::_inf, "[gen-gap] 两臂 loss 轨迹逐位相同={}（期望 false=注入生效）",
          trajectories_identical);
    print(MES::_inf, "[gen-gap] 注：DAGTrainer 未公开 loss_fn_ 访问器，生效分配器实例不可程序化读取；"
                     "臂隔离依据 = 上行 tc.assigner 传值 + 注册名自检 + 轨迹不同 + "
                     "test_dag_trainer::run_injects_assigner_only_when_explicit（注入路径）");
    print(MES::_inf, "[gen-gap] ==================== 对照结束 ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
