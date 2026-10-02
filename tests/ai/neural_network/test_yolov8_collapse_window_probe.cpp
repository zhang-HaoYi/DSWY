// test_yolov8_collapse_window_probe.cpp - 塌缩窗口双臂细粒度探针（val_interval=5）
//
// ── 背景 ──
//   同型「曾好后崩」塌缩事件已复现两例：
//   · lr0005_w3 臂 e25=0.3332 → e50=0.0000（150 轮 lr 探针，val_interval=25）
//   · lr001_w10 臂 e15=0.1465 → e20=0
//   用户场景「9 轮框越来越少、仅一次打中」与此同型，崩点随满 lr 计时平移。
//   旧 val_interval=25 的 val 点太稀，塌缩瞬间落在盲区内。
//
// ── 本探针回答什么 ──
//   epochs=60 / val_interval=5 ⇒ 12 个 val 点 e5..e60 完整覆盖 e25-e50 窗口，
//   在 lr0005_w3 塌缩臂上定位「IoU 从高到崩」的具体相邻 val 点对，并列出
//   该对之间每点的 nPred / maxConf / best IoU / dcx / dcy 演变，判别塌缩型态：
//   ① conf 整体跌（预测框置信度全面崩）
//   ② nPred 收缩（框数锐减）
//   ③ conf 仍高但框位跳走（dcx/dcy 突变、IoU 归零）
//   同时做 train 侧对照（e20-e60 每 epoch 两 batch 的 negMax 是否在窗口内
//   突变）与分配器日志核对（阶段切换 / 心跳 / 兜底）。
//
// ── 双臂（同进程同 seed 42，其余条件完全一致，仅 lr 不同）──
//   · lr001_w3  ：lr=0.01  warmup=3（锚臂，不塌，预期 e25 后 IoU 爬升）
//   · lr0005_w3 ：lr=0.005 warmup=3（塌缩臂，重点观测 e25-e50）
//   均 assigner="cqglw_taa" 且不带 assigner_params（默认参数一字不动）。
//
// ── 训练条件 ──
//   YOLOV8N / 4.ndjson 原生 2训2验 / img_size 640 / batch 1 / 60 epoch /
//   CPU / seed 42 / cosine + warmup 3（warmup_lr 0.001 / final_lr 0.0001）/
//   val_interval=5（12 个 val 点 e5..e60）/ val_samples=0（val 全量 2 张进拼图）/
//   val_conf 0.25 / visualize=false / test_on_finish=false /
//   model_name 带臂名防 ModelManager 路径互写 / 产物 build/_collapse_window/<arm>/。
//
// ── 断言全部结构性（不判 IoU/loss 数值大小）──
//   run ok / losses 有限 / val_losses 恰 12 点且 epochs=5..60 /
//   生效 lr 读回匹配（e1=warmup_lr、e4=learning_rate）/
//   两臂退火起点读回互不相同 / 两臂 loss 轨迹两两不同（轨迹不同断言）/
//   末轮 vis 产物存在。
//
// ── 运行产物 ──
//   控制台输出重定向 build/_collapse_window_console.txt（禁止裸刷屏）；
//   事后从重定向文件提取：两臂生效行、12 个 val 点 meanBestIoU 与 val_loss、
//   每 val 点 idx 行 nPred / maxConf / best IoU / dcx / dcy（按 idx= 配对，
//   同点两 idx 行可能乱序）、e20-e60 Epoch 行 negMax、
//   build/tests/Release/neural_network/log/ 当日最新 log 的 CQGLW 记录。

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
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（见 gen_gap 探针同款说明）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/loss/yolov8_loss.h"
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

constexpr int kEpochs = 60;
constexpr int kValInterval = 5;   // 12 个 val 点（e5..e60），完整覆盖 e25-e50 塌缩窗口
constexpr int kValPoints = kEpochs / kValInterval;   // 12
constexpr float kWarmupLr = 0.001f;
constexpr float kFinalLr = 0.0001f;

// 双臂规格：仅 lr 不同（warmup 同为 3），其余超参/数据/seed 全同
struct ArmSpec {
    const char* arm;      // 臂名（目录名、model_name 后缀）
    float lr;             // tc.learning_rate
    int warmup;           // tc.warmup_epochs
};

const ArmSpec kArms[] = {
    {"lr001_w3",   0.01f,  3},   // 锚臂：不塌，预期 e25 后 IoU 爬升
    {"lr0005_w3",  0.005f, 3},   // 塌缩臂：重点观测 e25-e50
};
constexpr int kArmCount = 2;

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}

// 数据集根目录（SOURCE_DIR 下 examples 仓内资产：COCO 标注 + 4 张真图）。
// 与 lr_ablation / gen_gap 探针完全同源——不走 <exe_dir>/res/datasets/4 缓存
// （那里 images/ 为空、缓存命中又跳过下载，图缺失会静默走占位噪声）。
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_collapse_window";
}

// 单臂运行结果（供末尾对照表与结构断言）
struct ArmRun {
    std::string arm;                 // 臂名
    float lr = 0.0f;                 // 传入的 tc.learning_rate
    int warmup = 0;                  // 传入的 tc.warmup_epochs
    bool ok = false;
    std::string message;
    std::vector<float> losses;       // 每 epoch train loss
    float final_loss = 0.0f;
    std::vector<float> val_losses;   // 每个 val 点的 val 平均损失
    std::vector<int> val_epochs;     // 与 val_losses 对应（1-based epoch）
    std::vector<float> lrs;          // TrainResult.learning_rates：trainer 内部实际生效 lr/epoch
    float eff_lr_e1 = -1.0f;         // lrs[0]：warmup 第 0 步，期望 = warmup_lr
    float eff_lr_at_warm = -1.0f;    // lrs[warmup]：退火第 0 步，期望 = learning_rate
    std::string vis_dir;             // 本臂可视化目录
    std::string prefix;              // 末轮拼图/逐样本 PNG 公共前缀
};

// 清掉目录里旧 PNG：残留上轮产物会让 exists 断言假通过（lr_ablation 探针同款教训）
void clean_old_png(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".png") std::filesystem::remove(entry, ec);
    }
}

// 单臂：build + run（双臂顺序跑在同一进程，数据集共享只建一次）
ArmRun run_arm(const ArmSpec& spec, const data::Dataset* ds) {
    ArmRun ar;
    ar.arm = spec.arm;
    ar.lr = spec.lr;
    ar.warmup = spec.warmup;
    ar.vis_dir = out_root() + "/" + spec.arm;
    ar.prefix = ar.vis_dir + "/val_epoch_" + std::to_string(kEpochs);

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        ar.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[collapse-probe] 臂 {}: {}", spec.arm, ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[collapse-probe] 臂 {}: {}", spec.arm, ar.message);
        return ar;
    }

    TrainConfig tc;
    tc.epochs = kEpochs;
    tc.batch_size = 1;
    tc.device = compute::compute_device::CPU;
    tc.log_every = 1;
    tc.learning_rate = spec.lr;
    tc.seed = 42;
    tc.lr_scheduler_type = "cosine";
    tc.warmup_epochs = spec.warmup;
    tc.warmup_lr = kWarmupLr;
    tc.final_lr = kFinalLr;
    tc.val_interval = kValInterval;
    tc.val_samples = 0;              // 0=不截断，val 全量 2 张进拼图
    tc.val_conf = 0.25f;
    tc.visualize = false;
    tc.test_on_finish = false;
    tc.vis_dir = ar.vis_dir;
    tc.model_name = "collapse_window_" + std::string(spec.arm);   // 防 ModelManager 路径互写
    // 双臂都显式设置分配器（cqglw 默认参数一字不动，不带 assigner_params）
    tc.assigner = "cqglw_taa";

    // ── 生效证据①：每臂开头打印 tc 传值（"生效 lr/warmup" 行，可 rg 行号）──
    print(MES::_inf,
          "[collapse-probe] 臂 {} 生效 lr/warmup：tc.learning_rate={:.6f} tc.warmup_epochs={} "
          "tc.warmup_lr={:.6f} tc.final_lr={:.6f} tc.lr_scheduler_type={} tc.assigner={} "
          "epochs={} val_interval={} seed={} vis_dir={}",
          spec.arm, tc.learning_rate, tc.warmup_epochs, tc.warmup_lr, tc.final_lr,
          tc.lr_scheduler_type, *tc.assigner, tc.epochs, tc.val_interval, tc.seed,
          tc.vis_dir);

    // 开跑前清掉本臂目录旧 PNG（exists 断言防假通过）
    clean_old_png(tc.vis_dir);

    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[collapse-probe] 臂 {}: {}", spec.arm, ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[collapse-probe] 臂 {}: {}", spec.arm, ar.message);
        return ar;
    }

    ar.ok = true;
    ar.losses = r.value().losses;
    ar.final_loss = r.value().final_loss;
    ar.val_losses = r.value().val_losses;
    ar.val_epochs = r.value().val_epochs;
    ar.lrs = r.value().learning_rates;

    // ── 生效证据②：从 TrainResult.learning_rates 读回 trainer 内部实际生效值 ──
    //    lr_scheduler.cpp 解析解：epoch0（warmup 步 0）= warmup_lr；
    //    epoch=warmup（退火步 0）= initial_lr（cosine e=0 ⇒ final+0.5·(init-final)·2）。
    if (ar.lrs.size() >= static_cast<size_t>(tc.warmup_epochs) + 1 && !ar.lrs.empty()) {
        ar.eff_lr_e1 = ar.lrs[0];
        ar.eff_lr_at_warm = ar.lrs[tc.warmup_epochs];
        print(MES::_inf,
              "[collapse-probe] 臂 {} 生效 lr 读回（TrainResult.learning_rates）："
              "e1={:.6f}（期望 warmup_lr={:.6f}） e{}={:.6f}（期望 learning_rate={:.6f}） "
              "epochs_recorded={}",
              spec.arm, ar.eff_lr_e1, kWarmupLr,
              tc.warmup_epochs + 1, ar.eff_lr_at_warm, tc.learning_rate, ar.lrs.size());
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_e1, kWarmupLr, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_at_warm, tc.learning_rate, 1e-6f);
    } else {
        print(MES::_err, "[collapse-probe] 臂 {} learning_rates 读回失败：size={} warmup={}",
              spec.arm, ar.lrs.size(), tc.warmup_epochs);
        DEBUG_EXPECT_TRUE(false);
    }

    // ── 臂汇总：final train loss + val_loss 全曲线 ──
    print(MES::_inf, "[collapse-probe] 臂 {} 汇总：final_train_loss={:.6f} epochs={}",
          spec.arm, ar.final_loss, ar.losses.size());
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[collapse-probe] 臂 {} val_loss 曲线：{}", spec.arm, curve);
    return ar;
}

class collapse_window_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(collapse_window_fixture, dual_arm_collapse_window_probe) {
    // ── 0) 名→类映射自检：注册表按名创建，实例 type() 必须与请求一致 ──
    //    （双臂同为 cqglw_taa，差异只在 lr）
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
            print(MES::_inf, "[collapse-probe] 分配器注册表自检：名 'cqglw_taa' → 实例 type()='{}'",
                  created.value()->type());
        }
    }

    // ── 1) 数据：与 lr_ablation 探针完全同源的两段式（保留原生 split）──
    //    ① 注册表创建：仅做 ndjson→COCO 转换链路自检 + <exe_dir> 缓存预热；
    //       缓存命中时直接返回、根本不下载，其 images_dir 图缺失会静默走
    //       generate_placeholder 占位噪声。故训练不取此实例，仅打印样本数。
    //    ② 真正训练的数据集：直接从 SOURCE_DIR 下 examples 的 COCO 标注 +
    //       仓内真图目录构造，保留 4.ndjson 原生 split（train=2 训练 / val=2 未见图）。
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    if (!ds_reg.ok()) {
        print(MES::_err, "[collapse-probe] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }
    print(MES::_inf, "[collapse-probe] 注册表数据集样本数={}（仅链路自检，训练不取此实例）",
          ds_reg.value()->size());

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));   // 构造失败会静默清空 images_

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[collapse-probe] 原生划分：size={} train={} val={}",
          ds.size(), train_idx.size(), val_idx.size());
    DEBUG_EXPECT_GT(train_idx.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_GT(val_idx.size(), static_cast<size_t>(0));   // val 生效（用户场景=2 张未见图）

    // ── 1b) 数据就绪结构性断言（防回归；先于任何 trainer.run）──
    //    解析实际生效的 COCO 标注拿全部 file_name，在数据集实际 images_dir
    //    （DetectDataset::images_dir() 只读访问器）下逐个 exists；任一缺失即
    //    响亮红。generate_placeholder 调用点附近无任何标志/统计可读，故以
    //    「标注文件名在实际 images_dir 下全部存在」为判据。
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
                      "[collapse-probe] 数据就绪断言失败：{} 在实际 images_dir 下不存在（将走占位噪声）",
                      p.string());
            }
            DEBUG_EXPECT_TRUE(ok);
        }
        print(MES::_inf, "[collapse-probe] 数据就绪断言：images_dir={} 标注 {} 张，exists {}/{}",
              ds.images_dir().string(), file_names.size(), n_exists, file_names.size());
    }

    // ── 2) 双臂顺序跑（同进程、同数据集实例、同 seed 同超参，仅 lr 不同）──
    ArmRun runs[kArmCount];
    for (int i = 0; i < kArmCount; ++i) {
        runs[i] = run_arm(kArms[i], &ds);
    }

    // ── 3) 结构断言（不断言任何 IoU/loss 数值大小）──
    for (int i = 0; i < kArmCount; ++i) {
        DEBUG_ASSERT_TRUE(runs[i].ok);
    }
    bool all_ok = true;
    for (int i = 0; i < kArmCount; ++i) all_ok = all_ok && runs[i].ok;
    if (!all_ok) return;

    for (int i = 0; i < kArmCount; ++i) {
        const ArmRun& ar = runs[i];
        // losses 有限非 NaN
        DEBUG_EXPECT_GT(ar.losses.size(), static_cast<size_t>(0));
        for (size_t j = 0; j < ar.losses.size(); ++j) {
            DEBUG_EXPECT_TRUE(std::isfinite(ar.losses[j]));
        }
        DEBUG_EXPECT_TRUE(std::isfinite(ar.final_loss));
        // val_losses 恰 12 点（epochs=60 / val_interval=5 生效 ⇒ e5..e60）
        DEBUG_EXPECT_EQ(ar.val_losses.size(), static_cast<size_t>(kValPoints));
        for (size_t j = 0; j < ar.val_losses.size(); ++j) {
            DEBUG_EXPECT_TRUE(std::isfinite(ar.val_losses[j]));
        }
        if (ar.val_epochs.size() == static_cast<size_t>(kValPoints)) {
            for (size_t j = 0; j < static_cast<size_t>(kValPoints); ++j) {
                DEBUG_EXPECT_EQ(ar.val_epochs[j],
                                static_cast<int>((j + 1) * kValInterval));
            }
        } else {
            DEBUG_EXPECT_TRUE(false);
        }
        // 末轮 vis 产物：拼图 1 张 + 每个 val 样本一张 _s<idx>.png（按实际 val 样本数动态推导）
        DEBUG_EXPECT_TRUE(std::filesystem::exists(ar.prefix + ".png"));
        for (size_t vi = 0; vi < val_idx.size(); ++vi) {
            const std::string sp = ar.prefix + "_s" + std::to_string(val_idx[vi]) + ".png";
            DEBUG_EXPECT_TRUE(std::filesystem::exists(sp));
        }
        print(MES::_inf, "[collapse-probe] 臂 {} 末轮 vis 产物：拼图 {} + 逐样本 {} 张（val 样本数 {}）",
              ar.arm, std::filesystem::exists(ar.prefix + ".png"), val_idx.size(),
              val_idx.size());
    }

    // ── 3b) 生效 lr 读回：每臂在 run_arm 内已 EXPECT，此处再兜一层双臂数值 ──
    //    lr001_w3：e1=0.001、e4=0.01；lr0005_w3：e1=0.001、e4=0.005
    DEBUG_EXPECT_FLOAT_EQ(runs[0].eff_lr_e1, kWarmupLr, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(runs[0].eff_lr_at_warm, 0.01f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(runs[1].eff_lr_e1, kWarmupLr, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(runs[1].eff_lr_at_warm, 0.005f, 1e-6f);
    // 双臂退火起点读回必须不同（0.01 vs 0.005）
    DEBUG_EXPECT_TRUE(std::fabs(runs[0].eff_lr_at_warm - runs[1].eff_lr_at_warm) > 1e-6f);

    // ── 4) 轨迹不同断言：同种子同数据下双臂 loss 轨迹两两不同 ──
    //    （若逐位相同 ⇒ 配置注入未生效 ⇒ 实际同一配置 ⇒ 红）
    bool same_traj = (runs[0].losses.size() == runs[1].losses.size());
    if (same_traj) {
        for (size_t j = 0; j < runs[0].losses.size(); ++j) {
            if (runs[0].losses[j] != runs[1].losses[j]) { same_traj = false; break; }
        }
    }
    if (same_traj) {
        print(MES::_err, "[collapse-probe] 臂 {} 与 臂 {} loss 轨迹逐位相同（配置注入未生效？）",
              runs[0].arm, runs[1].arm);
    }
    print(MES::_inf, "[collapse-probe] 轨迹对照 {} vs {} 逐位相同={}",
          runs[0].arm, runs[1].arm, same_traj);
    DEBUG_EXPECT_FALSE(same_traj);

    // ── 5) 双臂对照表（数据呈现；塌缩定位从重定向文件事后提取）──
    print(MES::_inf, "[collapse-probe] ==================== 双臂对照表 ====================");
    for (int i = 0; i < kArmCount; ++i) {
        const ArmRun& ar = runs[i];
        std::string curve;
        for (size_t j = 0; j < ar.val_losses.size(); ++j) {
            if (j) curve += " ";
            curve += "e" + std::to_string(j < ar.val_epochs.size() ? ar.val_epochs[j] : 0)
                     + "=" + std::to_string(ar.val_losses[j]);
        }
        print(MES::_inf,
              "[collapse-probe] 臂 {}（lr={:.6f} warmup={} 生效读回 e1={:.6f} e{}={:.6f}）："
              "final_train={:.6f} val_curve=[{}] vis_dir={}",
              ar.arm, ar.lr, ar.warmup, ar.eff_lr_e1, ar.warmup + 1, ar.eff_lr_at_warm,
              ar.final_loss, curve, ar.vis_dir);
    }
    print(MES::_inf, "[collapse-probe] 双臂轨迹逐位相同={}（期望 false）", same_traj);
    print(MES::_inf, "[collapse-probe] ==================== 对照结束 ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
