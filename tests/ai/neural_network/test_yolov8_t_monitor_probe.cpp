// test_yolov8_t_monitor_probe.cpp - 分配时刻聚合监控探针（塌缩臂 lr0005_w3 单臂）
//
// ── 背景 ──
//   塌缩窗口排查关键矛盾：e15-e25（lr0005 臂）train/val IoU 同步归零、conf≈1.0、
//   nPred 温和、dcx/dcy 跳走，但 train loss（box/cls/dfl）完全平滑。唯一符合
//   「loss 平滑、IoU 崩」的候选是被门控的目标权重 soft×w_geo（t）——分配时刻把
//   目标拉走但不体现在表面 loss。本探针给 CqglwTaaAssigner 的分配时刻聚合插桩
//   （monitor_interval 配置键，默认 0=完全关闭）开窗抓三叉判据：
//     · t 均值塌 + 锚点集合不变 → soft/w_geo 正反馈坐实（根因找到）；
//     · 锚点集合变 → 选样排序问题；
//     · 都不变 → 回到 DFL。
//
// ── 机制 ──
//   生产侧：cqglw_taa_assigner 新增 monitor_interval（白名单 +1 键，默认 0 零日志
//   零行为变化）；开启后每 N 次 assign 打一条 [CQGLW-TAA] MONITOR，字段：num_pos /
//   分配时刻 IoU 均 / soft 均 / w_geo 均 / t=soft×w 均 / 前 5 正锚索引+归一化网格
//   中心 / iou<0.2 废框数，含「第N次 assign」定位。
//   本探针：assigner_params 注入 monitor_interval=5，重定向 build/_t_monitor_console.txt
//   后按 MONITOR 行全集整理 e10-e30 窗口表（assign 序号按时间顺序对 epoch）。
//
// ── 训练条件（与 train_side 探针 lr0005 塌缩臂完全同条件，seed 同为 42）──
//   YOLOV8N / 4.ndjson 原生 2训2验 / img_size 640 / batch 1 / 60 epoch / CPU /
//   seed 42 / cosine + warmup 3（warmup_lr 0.001 / final_lr 0.0001）/
//   val_interval=5（12 个评估点）/ val_samples=0 / val_conf 0.25 / visualize=false /
//   test_on_finish=false / assigner="cqglw_taa" + assigner_params monitor_interval=5 /
//   model_name 带探针名防 ModelManager 路径互写 / 产物 build/_t_monitor/。
//
// ── 断言全部结构性（不判 IoU/loss 数值大小）──
//   run ok / losses 有限 / val_losses 恰 12 点且 epochs=5..60 / 生效 lr 读回匹配 /
//   数据就绪 4/4（先于训练）/ 原生 2训2验 + 划分不相交 / monitor_interval 生效
//   证据（tc 传值打印）/ 每评估点 val 侧拼图+逐样本 PNG 存在。
//   不做 train 侧扩全评估（val 侧即可）。

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（见 collapse 探针同款说明）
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
constexpr int kValInterval = 5;   // 12 个评估点（e5..e60），覆盖 e10-e30 关注窗口
constexpr int kValPoints = kEpochs / kValInterval;   // 12
constexpr float kWarmupLr = 0.001f;
constexpr float kFinalLr = 0.0001f;
constexpr float kArmLr = 0.005f;         // 塌缩臂 lr（与 train_side lr0005_w3 同）
constexpr int   kArmWarmup = 3;
constexpr int   kMonitorInterval = 5;    // 分配聚合监控节流（生产键 monitor_interval）

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}

// 数据集根目录（SOURCE_DIR 下 examples 仓内资产：COCO 标注 + 4 张真图）。
// 与 collapse_window / train_side 探针完全同源——不走 <exe_dir>/res/datasets/4 缓存。
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_t_monitor";
}

// 单臂运行结果（供末尾对照与结构断言）
struct ArmRun {
    bool ok = false;
    std::string message;
    std::vector<float> losses;       // 每 epoch train loss
    float final_loss = 0.0f;
    std::vector<float> val_losses;   // 每评估点评估平均损失
    std::vector<int> val_epochs;     // 与 val_losses 对应（1-based epoch）
    std::vector<float> lrs;          // trainer 内部实际生效 lr/epoch
    float eff_lr_e1 = -1.0f;
    float eff_lr_at_warm = -1.0f;
    std::string vis_dir;
};

// 清掉目录里旧 PNG：残留上轮产物会让 exists 断言假通过（既有探针同款教训）
void clean_old_png(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".png") std::filesystem::remove(entry, ec);
    }
}

// 单臂：build + run（与 train_side 探针 run_arm 同骨架，单臂、注入 monitor_interval）
ArmRun run_arm(const data::Dataset* ds) {
    ArmRun ar;
    ar.vis_dir = out_root();

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        ar.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[t-monitor-probe] {}", ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[t-monitor-probe] {}", ar.message);
        return ar;
    }

    TrainConfig tc;
    tc.epochs = kEpochs;
    tc.batch_size = 1;
    tc.device = compute::compute_device::CPU;
    tc.log_every = 1;
    tc.learning_rate = kArmLr;
    tc.seed = 42;
    tc.lr_scheduler_type = "cosine";
    tc.warmup_epochs = kArmWarmup;
    tc.warmup_lr = kWarmupLr;
    tc.final_lr = kFinalLr;
    tc.val_interval = kValInterval;
    tc.val_samples = 0;              // 0=不截断，每评估点全量 val 样本进评估
    tc.val_conf = 0.25f;
    tc.visualize = false;
    tc.test_on_finish = false;
    tc.vis_dir = ar.vis_dir;
    tc.model_name = "t_monitor_probe";   // 防 ModelManager 路径互写
    // 塌缩臂同款分配器 + 生产监控键（白名单 +1 后经 dag_trainer→yolov8_loss 透传）
    tc.assigner = "cqglw_taa";
    tc.assigner_params["monitor_interval"] = kMonitorInterval;

    // ── 生效证据①：tc 传值打印（含 monitor_interval，可 rg 行号）──
    print(MES::_inf,
          "[t-monitor-probe] 生效配置：tc.learning_rate={:.6f} tc.warmup_epochs={} "
          "tc.warmup_lr={:.6f} tc.final_lr={:.6f} tc.lr_scheduler_type={} tc.assigner={} "
          "tc.assigner_params[monitor_interval]={} epochs={} val_interval={} seed={} vis_dir={}",
          tc.learning_rate, tc.warmup_epochs, tc.warmup_lr, tc.final_lr,
          tc.lr_scheduler_type, *tc.assigner,
          std::any_cast<int>(tc.assigner_params["monitor_interval"]),
          tc.epochs, tc.val_interval, tc.seed, tc.vis_dir);

    clean_old_png(tc.vis_dir);

    print(MES::_inf, "[t-monitor-probe] ==================== 训练开始 ====================");
    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[t-monitor-probe] {}", ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[t-monitor-probe] {}", ar.message);
        return ar;
    }

    ar.ok = true;
    ar.losses = r.value().losses;
    ar.final_loss = r.value().final_loss;
    ar.val_losses = r.value().val_losses;
    ar.val_epochs = r.value().val_epochs;
    ar.lrs = r.value().learning_rates;

    // ── 生效证据②：从 TrainResult.learning_rates 读回 trainer 内部实际生效值 ──
    if (ar.lrs.size() >= static_cast<size_t>(tc.warmup_epochs) + 1 && !ar.lrs.empty()) {
        ar.eff_lr_e1 = ar.lrs[0];
        ar.eff_lr_at_warm = ar.lrs[tc.warmup_epochs];
        print(MES::_inf,
              "[t-monitor-probe] 生效 lr 读回（TrainResult.learning_rates）："
              "e1={:.6f}（期望 warmup_lr={:.6f}） e{}={:.6f}（期望 learning_rate={:.6f}） "
              "epochs_recorded={}",
              ar.eff_lr_e1, kWarmupLr,
              tc.warmup_epochs + 1, ar.eff_lr_at_warm, tc.learning_rate, ar.lrs.size());
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_e1, kWarmupLr, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_at_warm, kArmLr, 1e-6f);
    } else {
        print(MES::_err, "[t-monitor-probe] learning_rates 读回失败：size={} warmup={}",
              ar.lrs.size(), tc.warmup_epochs);
        DEBUG_EXPECT_TRUE(false);
    }

    // ── 臂汇总：final train loss + val_loss 全曲线（val 侧 IoU 对照用 [VAL-VIS] 行）──
    print(MES::_inf, "[t-monitor-probe] 汇总：final_train_loss={:.6f} epochs={}",
          ar.final_loss, ar.losses.size());
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[t-monitor-probe] 评估损失曲线（val 侧）：{}", curve);
    return ar;
}

class t_monitor_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(t_monitor_fixture, monitor_arm_probe) {
    // ── 0) 名→类映射自检 ──
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
        }
    }

    // ── 1) 数据：与 train_side 探针同源的两段式（保留原生 split）──
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    if (!ds_reg.ok()) {
        print(MES::_err, "[t-monitor-probe] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }
    print(MES::_inf, "[t-monitor-probe] 注册表数据集样本数={}（仅链路自检，训练不取此实例）",
          ds_reg.value()->size());

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[t-monitor-probe] 原生划分：size={} train={} val={}",
          ds.size(), train_idx.size(), val_idx.size());
    DEBUG_EXPECT_GT(train_idx.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_GT(val_idx.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(ds.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(train_idx.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(val_idx.size(), static_cast<size_t>(2));
    for (size_t t : train_idx) {
        bool disjoint = true;
        for (size_t v : val_idx) if (v == t) disjoint = false;
        DEBUG_EXPECT_TRUE(disjoint);
    }

    // ── 1b) 数据就绪结构性断言（先于任何 trainer.run）──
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
                      "[t-monitor-probe] 数据就绪断言失败：{} 在实际 images_dir 下不存在",
                      p.string());
            }
            DEBUG_EXPECT_TRUE(ok);
        }
        print(MES::_inf, "[t-monitor-probe] 数据就绪断言：images_dir={} 标注 {} 张，exists {}/{}",
              ds.images_dir().string(), file_names.size(), n_exists, file_names.size());
        DEBUG_EXPECT_EQ(n_exists, static_cast<size_t>(4));
    }

    // ── 2) 单臂跑（monitor_interval=5 注入）──
    ArmRun ar = run_arm(&ds);
    DEBUG_ASSERT_TRUE(ar.ok);
    if (!ar.ok) return;

    // ── 3) 结构断言 ──
    DEBUG_EXPECT_GT(ar.losses.size(), static_cast<size_t>(0));
    for (size_t j = 0; j < ar.losses.size(); ++j) {
        DEBUG_EXPECT_TRUE(std::isfinite(ar.losses[j]));
    }
    DEBUG_EXPECT_TRUE(std::isfinite(ar.final_loss));
    DEBUG_EXPECT_EQ(ar.val_losses.size(), static_cast<size_t>(kValPoints));
    for (size_t j = 0; j < ar.val_losses.size(); ++j) {
        DEBUG_EXPECT_TRUE(std::isfinite(ar.val_losses[j]));
    }
    if (ar.val_epochs.size() == static_cast<size_t>(kValPoints)) {
        for (size_t j = 0; j < static_cast<size_t>(kValPoints); ++j) {
            DEBUG_EXPECT_EQ(ar.val_epochs[j], static_cast<int>((j + 1) * kValInterval));
        }
    } else {
        DEBUG_EXPECT_TRUE(false);
    }
    // 每评估点 val 侧拼图 + 逐样本 PNG 存在（val 侧即可，不扩 train 侧）
    int png_ok = 0;
    for (int ep = kValInterval; ep <= kEpochs; ep += kValInterval) {
        const std::string base = ar.vis_dir + "/val_epoch_" + std::to_string(ep);
        DEBUG_EXPECT_TRUE(std::filesystem::exists(base + ".png"));
        if (std::filesystem::exists(base + ".png")) ++png_ok;
        for (size_t v : val_idx) {
            DEBUG_EXPECT_TRUE(std::filesystem::exists(base + "_s" + std::to_string(v) + ".png"));
        }
    }
    print(MES::_inf, "[t-monitor-probe] 产物：val 拼图 {}/{}，逐样本每点 2 张",
          png_ok, kValPoints);

    // ── 4) MONITOR 行存在性：从重定向 console 事后提取（此处只断言训练跑完；
    //    MONITOR 全集由外部从 build/_t_monitor_console.txt 提取整理窗口表）──
    print(MES::_inf,
          "[t-monitor-probe] ==================== 监控探针结束（MONITOR 行见 console 重定向） ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
