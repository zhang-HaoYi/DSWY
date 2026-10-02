// test_yolov8_lr_ablation.cpp - lr 放大器四臂消融探针（warmup 对照）
//                                lr 0.01/0.005/0.0025 × warmup 3、lr 0.01 × warmup 10
//
// ── 回答哪两个疑点 ──
// 1. 用户场景 e4（warmup=3 结束后的满 lr 首轮附近）nPred 崩点尚未解释；
//    P0（分配器记忆）与 P1（拼图索引）已排除/降权，本探针做 P2：
//    lr 放大器对照——把 lr 从官方口径 0.01 逐档下调（0.005 / 0.0025），
//    或把 warmup 从 3 拉长到 10（推迟「满 lr 首轮」），看 val 表
//    （meanBestIoU / val_loss / 每 val 点 nPred 与最高 conf / 末轮 dcy）
//    是否随 lr 或 warmup 系统性变化。
// 2. 判读口径（只看臂间对照，不断言数值大小）：
//    · lr 逐档下降的三臂（warmup 同为 3）val 表随 lr 单调改善 ⇒
//      lr 过大是泛化劣化/崩点嫌疑主因；
//    · lr001_w10（推迟满 lr 轮）优于 lr001_w3 ⇒ warmup 太短 / e4 满 lr
//      冲击是嫌疑；两者接近 ⇒ 与 warmup 时长关系弱；
//    · 四臂皆差 ⇒ 嫌疑继续转向数据/soft 分层/阶段机。
//
// ── 与旧基线的可比性（重要）──
//   本探针 val_interval=25（6 个 val 点 e25..e150，判最终收敛），
//   与 gen_gap / falloff 基线的 val_interval=25 相同；但四臂同进程先跑
//   其他臂，RNG 轨迹可能与 gen_gap 单独跑不同，故【不与旧基线做逐位
//   一致断言】，只做四臂同程序同数据同 seed 的臂间对照（四臂 val 时序
//   完全相同 ⇒ 对照有效）。
//
// ── 生效 lr/warmup 证据（每臂两行打印 + 结构断言）──
//   字段名（代码确认）：TrainConfig.learning_rate / warmup_epochs /
//   warmup_lr / final_lr / lr_scheduler_type（dag_trainer.h:53-60）；
//   注入路径：learning_rate → OptimizerConfig（dag_trainer.cpp:314）、
//   warmup_epochs/warmup_lr → LRSchedulerConfig（dag_trainer.cpp:335-336），
//   每 epoch lr_scheduler.step 后 optimizer.learning_rate() 记入
//   TrainResult.learning_rates（dag_trainer.cpp:1669）。证据四层：
//   ① 每臂开头打印 tc 传值（含 "生效 lr/warmup" 关键词行，可 rg 行号）；
//   ② run 后从 TrainResult.learning_rates 读回 trainer 内部实际生效值：
//      e1（warmup 第 0 步）必须 = warmup_lr、e(warmup+1)（退火第 0 步）
//      必须 = learning_rate（lr_scheduler.cpp:35-39,48-52 解析解），
//      打印读回行并结构断言（eps 1e-6）；
//   ③ 四臂生效 lr 各不相同（由 ② 数值直接可见）；
//   ④ 同种子同数据下四臂 loss 轨迹两两不同（若逐位相同 ⇒ 配置注入
//      未生效 ⇒ 红）。
//   注：DAGTrainer 每次 run 由 cfg.seed 重建全部 RNG ⇒ 臂位无关。
//
// ── 训练条件（四臂完全一致，仅 lr/warmup 不同）──
//   YOLOV8N / img_size 640 / batch 1 / 150 epoch / CPU / seed 42 /
//   cosine + warmup（3 或 10，warmup_lr 0.001 / final_lr 0.0001）/
//   val_interval=25（6 个 val 点 e25/e50/…/e150）/ val_samples=0（val 全量
//   2 张进拼图）/ val_conf 0.25 / visualize=false / test_on_finish=false /
//   assigner 显式 "cqglw_taa" 且不带 assigner_params（falloff 等默认
//   参数全不动）/ model_name 带臂名防 ModelManager 路径互写 /
//   产物 build/_lr_ablation/<arm>/。
//   断言全部结构性（run ok / losses 有限 / val_losses 恰 6 点 / 末轮 vis
//   产物存在 / 生效 lr 读回匹配 / 四臂轨迹两两不同），不断言任何
//   IoU/loss 数值大小。
//
// ── 运行产物 ──
//   控制台输出重定向 build/_lr_ablation_console_e150.txt（禁止裸刷屏）；
//   事后 rg 提取：四臂生效行、6 个 val 点 meanBestIoU 与 val_loss、
//   每 val 点 idx 行 nPred 与最高 conf、末轮 dcy、"阶段切换"计数。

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
#include <map>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 150;
constexpr int kValInterval = 25;   // 6 个 val 点（e25/e50/…/e150），与 gen_gap 基线 val_interval=25 对齐
constexpr float kWarmupLr = 0.001f;
constexpr float kFinalLr = 0.0001f;

// 四臂规格：仅 lr 与 warmup 不同，其余超参/数据/seed 全同
struct ArmSpec {
    const char* arm;      // 臂名（目录名、model_name 后缀）
    float lr;             // tc.learning_rate
    int warmup;           // tc.warmup_epochs
};

const ArmSpec kArms[] = {
    {"lr001_w3",   0.01f,   3},   // 当前官方口径基线
    {"lr0005_w3",  0.005f,  3},
    {"lr00025_w3", 0.0025f, 3},
    {"lr001_w10",  0.01f,  10},   // 满 lr 首轮推迟到 e11
};
constexpr int kArmCount = 4;

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}

// 数据集根目录（SOURCE_DIR 下 examples 仓内资产：COCO 标注 + 4 张真图）。
// 与 gen_gap / falloff 探针完全同源——不走 <exe_dir>/res/datasets/4 缓存
// （那里 images/ 为空、缓存命中又跳过下载，图缺失会静默走占位噪声）。
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_lr_ablation";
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

// 清掉目录里旧 PNG：残留上轮产物会让 exists 断言假通过（gen_gap 探针同款教训）
void clean_old_png(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".png") std::filesystem::remove(entry, ec);
    }
}

// 单臂：build + run（四臂顺序跑在同一进程，数据集共享只建一次）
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
        print(MES::_err, "[lr-ablation] 臂 {}: {}", spec.arm, ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[lr-ablation] 臂 {}: {}", spec.arm, ar.message);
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
    tc.model_name = "lr_ablation_" + std::string(spec.arm);   // 防 ModelManager 路径互写
    // 四臂都显式设置分配器（falloff 等 cqglw 默认参数一字不动，不带 assigner_params）
    tc.assigner = "cqglw_taa";

    // ── 生效证据①：每臂开头打印 tc 传值（"生效 lr/warmup" 行，1-based 可 rg）──
    print(MES::_inf,
          "[lr-ablation] 臂 {} 生效 lr/warmup：tc.learning_rate={:.6f} tc.warmup_epochs={} "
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
        print(MES::_err, "[lr-ablation] 臂 {}: {}", spec.arm, ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[lr-ablation] 臂 {}: {}", spec.arm, ar.message);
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
              "[lr-ablation] 臂 {} 生效 lr 读回（TrainResult.learning_rates）："
              "e1={:.6f}（期望 warmup_lr={:.6f}） e{}={:.6f}（期望 learning_rate={:.6f}） "
              "epochs_recorded={}",
              spec.arm, ar.eff_lr_e1, kWarmupLr,
              tc.warmup_epochs + 1, ar.eff_lr_at_warm, tc.learning_rate, ar.lrs.size());
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_e1, kWarmupLr, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_at_warm, tc.learning_rate, 1e-6f);
    } else {
        print(MES::_err, "[lr-ablation] 臂 {} learning_rates 读回失败：size={} warmup={}",
              spec.arm, ar.lrs.size(), tc.warmup_epochs);
        DEBUG_EXPECT_TRUE(false);
    }

    // ── 臂汇总：final train loss + val_loss 全曲线 ──
    print(MES::_inf, "[lr-ablation] 臂 {} 汇总：final_train_loss={:.6f} epochs={}",
          spec.arm, ar.final_loss, ar.losses.size());
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[lr-ablation] 臂 {} val_loss 曲线：{}", spec.arm, curve);
    return ar;
}

class lr_ablation_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(lr_ablation_fixture, quad_arm_lr_warmup_ablation) {
    // ── 0) 名→类映射自检：注册表按名创建，实例 type() 必须与请求一致 ──
    //    （四臂同为 cqglw_taa，差异只在 lr / warmup）
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
            print(MES::_inf, "[lr-ablation] 分配器注册表自检：名 'cqglw_taa' → 实例 type()='{}'",
                  created.value()->type());
        }
    }

    // ── 1) 数据：与 gen_gap / falloff 探针完全同源的两段式（保留原生 split）──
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
        print(MES::_err, "[lr-ablation] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }
    print(MES::_inf, "[lr-ablation] 注册表数据集样本数={}（仅链路自检，训练不取此实例）",
          ds_reg.value()->size());

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));   // 构造失败会静默清空 images_

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[lr-ablation] 原生划分：size={} train={} val={}",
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
                      "[lr-ablation] 数据就绪断言失败：{} 在实际 images_dir 下不存在（将走占位噪声）",
                      p.string());
            }
            DEBUG_EXPECT_TRUE(ok);
        }
        print(MES::_inf, "[lr-ablation] 数据就绪断言：images_dir={} 标注 {} 张，exists {}/{}",
              ds.images_dir().string(), file_names.size(), n_exists, file_names.size());
    }

    // ── 2) 四臂顺序跑（同进程、同数据集实例、同 seed 同超参，仅 lr/warmup 不同）──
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
        // val_losses 恰 6 点（epochs=150 / val_interval=25 生效 ⇒ e25..e150）
        DEBUG_EXPECT_EQ(ar.val_losses.size(), static_cast<size_t>(6));
        for (size_t j = 0; j < ar.val_losses.size(); ++j) {
            DEBUG_EXPECT_TRUE(std::isfinite(ar.val_losses[j]));
        }
        if (ar.val_epochs.size() == 6) {
            for (size_t j = 0; j < 6; ++j) {
                DEBUG_EXPECT_EQ(ar.val_epochs[j], static_cast<int>((j + 1) * kValInterval));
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
        print(MES::_inf, "[lr-ablation] 臂 {} 末轮 vis 产物：拼图 {} + 逐样本 {} 张（val 样本数 {}）",
              ar.arm, std::filesystem::exists(ar.prefix + ".png"), val_idx.size(),
              val_idx.size());
    }

    // ── 3b) 生效 lr 读回（run_arm 内已 EXPECT，此处再兜一层 0 号/3 号臂数值 ──
    //    lr001_w3：e1=0.001、e4=0.01；lr001_w10：e1=0.001、e11=0.01）
    DEBUG_EXPECT_FLOAT_EQ(runs[0].eff_lr_e1, kWarmupLr, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(runs[0].eff_lr_at_warm, 0.01f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(runs[3].eff_lr_e1, kWarmupLr, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(runs[3].eff_lr_at_warm, 0.01f, 1e-6f);
    // lr 不同臂之间：退火起点读回必须互不相同（0.01 vs 0.005 vs 0.0025）
    DEBUG_EXPECT_TRUE(std::fabs(runs[0].eff_lr_at_warm - runs[1].eff_lr_at_warm) > 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(runs[1].eff_lr_at_warm - runs[2].eff_lr_at_warm) > 1e-6f);

    // ── 4) 臂隔离自证：同种子同数据下四臂 loss 轨迹两两不同 ──
    //    （若某对逐位相同 ⇒ 该对配置注入未生效 ⇒ 实际同一配置 ⇒ 红；
    //     任务最低要求：lr 不同臂之间必须不同，此处对全部 6 对断言）
    int identical_pairs = 0;
    for (int a = 0; a < kArmCount; ++a) {
        for (int b = a + 1; b < kArmCount; ++b) {
            bool same = (runs[a].losses.size() == runs[b].losses.size());
            if (same) {
                for (size_t j = 0; j < runs[a].losses.size(); ++j) {
                    if (runs[a].losses[j] != runs[b].losses[j]) { same = false; break; }
                }
            }
            if (same) {
                ++identical_pairs;
                print(MES::_err, "[lr-ablation] 臂 {} 与 臂 {} loss 轨迹逐位相同（配置注入未生效？）",
                      runs[a].arm, runs[b].arm);
            }
            print(MES::_inf, "[lr-ablation] 轨迹对照 {} vs {} 逐位相同={}", runs[a].arm,
                  runs[b].arm, same);
        }
    }
    DEBUG_EXPECT_EQ(identical_pairs, 0);

    // ── 5) 四臂对照表（数据呈现，判读口径见头注释）──
    print(MES::_inf, "[lr-ablation] ==================== 四臂对照表 ====================");
    for (int i = 0; i < kArmCount; ++i) {
        const ArmRun& ar = runs[i];
        std::string curve;
        for (size_t j = 0; j < ar.val_losses.size(); ++j) {
            if (j) curve += " ";
            curve += "e" + std::to_string(j < ar.val_epochs.size() ? ar.val_epochs[j] : 0)
                     + "=" + std::to_string(ar.val_losses[j]);
        }
        std::string lr_curve;
        for (size_t j = 0; j < ar.lrs.size() && j < 12; ++j) {
            if (j) lr_curve += " ";
            lr_curve += std::to_string(ar.lrs[j]);
        }
        print(MES::_inf,
              "[lr-ablation] 臂 {}（lr={:.6f} warmup={} 生效读回 e1={:.6f} e{}={:.6f}）："
              "final_train={:.6f} val_curve=[{}] 生效lr前12轮=[{}] vis_dir={}",
              ar.arm, ar.lr, ar.warmup, ar.eff_lr_e1, ar.warmup + 1, ar.eff_lr_at_warm,
              ar.final_loss, curve, lr_curve, ar.vis_dir);
    }
    print(MES::_inf, "[lr-ablation] 四臂轨迹两两逐位相同对数={}（期望 0）", identical_pairs);
    print(MES::_inf, "[lr-ablation] ==================== 对照结束 ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
