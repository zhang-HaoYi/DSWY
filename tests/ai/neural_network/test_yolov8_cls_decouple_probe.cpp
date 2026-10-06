// test_yolov8_cls_decouple_probe.cpp - conf 动力学定责消融探针
//                                        （甲: soft 分层压正锚 t vs 乙: 负样本 cls ÷na 稀释）
//
// ── 背景（上轮 train_eval_diff 定性，本轮落到具体 loss 项）──
//   塌缩期 conf 与框质量脱钩：健康正锚（IoU 0.22-0.66）pred conf 0.017-0.064 全被
//   val_conf≥0.25 滤掉；废负锚（IoU≈0）conf≈0.99；MONITOR 显示分配侧 t 均 0.18-0.46。
//   两个嫌疑：
//     甲 —— 阶段A soft 分层 pow(iou/best, soft_gamma=6)×best + 下限 soft_floor=0.5×iou
//           把正锚 cls BCE target 压到低位 ⇒ conf 训练目标就是 0.2-0.4；
//     乙 —— 负样本 cls BCE ÷na≈8400 梯度稀释到极小 ⇒ 废锚历史高位 conf 降不下来。
//   本探针三臂消融定责（不改任何分配语义/loss 数学，只用现有白名单键组合）：
//     臂 base    —— 当前默认（soft_gamma=6.0 / soft_floor=0.5 / cls_loss_on_negatives=true）
//                   基线，预期复现 e15≈0.21 → e25≈0.02 塌缩 + 健康锚 conf<0.1；
//     臂 t_raise —— 抬高正锚 target：soft_gamma=0.001（γ≤0 被 configure 拒收，
//                   取最小合法正值 ⇒ (iou/best)^γ≈1 分层平坦化）+ soft_floor=1.0
//                   （上限合法值）⇒ 阶段A soft≈per-GT best_iou（全体正锚同值顶格）。
//                   实情：公式天花板 t=soft×w ≤ best_iou×w_geo < 1（无现有键能让阶段A
//                   soft=1；这是白名单内最激进合法组合）；
//     臂 neg_off —— cls_loss_on_negatives=false（关负样本 cls，分母同时切 ÷num_pos）
//                   看废锚 conf 是否掉。
//
// ── 机制（生产侧观测键，默认关）──
//   yolov8_loss 新增 cls_monitor_interval（白名单键，默认 0=零日志零行为变化；
//   ⚠ 口径更新 2026-10-05：白名单现为 19 键——其后又增 falloff_skip_starved_gt /
//   pos_cls_denom / neg_cls_denom / denom_scope（批级分母轮 +1）；cls 缺省分母亦由 ÷na 改为 ÷max(num_pos,1)
//   （91a1dcb7/954c691f）——本探针三臂消融结论属当时语境，跨期对拍注意）；
//   开启后每 N 次**训练态** loss 计算（compute 路径，eval 不计）打一条
//   [YOLO-CLS] MONITOR（_log 级）：健康正锚(iou≥0.4)/低质正锚(iou<0.4) 两组
//   n/t均/soft均/conf均/bce均 + 废负锚两口径（conf>0.5 与 对GT最大iou<0.2）
//   n/conf均/bce均/neg占比 + pos/neg cls BCE 总量与分母。
//   本探针注入 cls_monitor_interval=5 + monitor_interval=5（分配器侧对照）。
//
// ── 训练条件（三臂完全一致，抄 t_monitor 探针 lr0005_w3 臂）──
//   YOLOV8N / 4.ndjson 原生 2训2验 / img_size 640 / batch 1 / 60 epoch / CPU /
//   seed 42 / cosine + warmup 3（warmup_lr 0.001 / final_lr 0.0001）/
//   val_interval=5（12 个评估点）/ val_samples=0 / val_conf 0.25 / visualize=false /
//   test_on_finish=false / assigner="cqglw_taa" + cls_monitor_interval=5 +
//   monitor_interval=5 / model_name 带臂名防 ModelManager 路径互写 /
//   产物 build/_cls_decouple/<arm>/，console 重定向 build/_cls_decouple_console.txt。
//
// ── 生效证据（四层，抄 falloff_ablation 范式）──
//   ① 打印每臂 tc.assigner_params 传值；
//   ② 等价注入自检——复刻 DAGTrainer::run 的 p map 喂同一 Yolov8Loss::setup 白名单链，
//      dynamic_cast 读回 soft_gamma()/soft_floor() + 读回 cls_loss_on_negatives()/
//      cls_monitor_interval()：base 期望 6.0/0.5/true/5、t_raise 0.001/1.0、neg_off false；
//   ③ 注册表按名创建 + 实例 type() 自检；
//   ④ 同种子同数据下两两 loss 轨迹必须不同（注入未生效 ⇒ 轨迹逐位相同 ⇒ 红）。
//
// ── 断言全部结构性（不判 IoU/loss 数值大小）──
//   run ok / losses 有限 / val_losses 恰 12 点且 epochs=5..60 / 生效 lr 读回匹配 /
//   数据就绪 4/4（先于训练）/ 原生 2训2验 + 划分不相交 / 生效配置读回匹配 /
//   两两轨迹不同 / 每评估点 val 侧拼图+逐样本 PNG 存在。
//   判读数据（三臂 val meanBestIoU 12 点表、CLS MONITOR e10-e30 窗口表、
//   臂 A e15/e25 复现值）从 build/_cls_decouple_console.txt 事后提取。

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（见 t_monitor 探针同款说明）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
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
#include <map>
#include <any>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 60;
constexpr int kValInterval = 5;   // 12 个评估点（e5..e60），覆盖 e10-e30 关注窗口
constexpr int kValPoints = kEpochs / kValInterval;   // 12
constexpr float kWarmupLr = 0.001f;
constexpr float kFinalLr = 0.0001f;
constexpr float kArmLr = 0.005f;         // lr0005_w3 臂同款
constexpr int   kArmWarmup = 3;
constexpr int   kMonitorInterval = 5;      // 分配器 monitor_interval（对照）
constexpr int   kClsMonitorInterval = 5;   // loss cls_monitor_interval（本轮主角）
constexpr float kArmBGamma = 0.001f;       // 臂 t_raise：γ 最小合法正值（分层平坦化）
constexpr float kArmBFloor = 1.0f;         // 臂 t_raise：floor 上限合法值

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}

// 数据集根目录（SOURCE_DIR 下 examples 仓内资产：COCO 标注 + 4 张真图）。
// 与 t_monitor / falloff 探针完全同源——不走 <exe_dir>/res/datasets/4 缓存。
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_cls_decouple";
}

// 单臂运行结果（供末尾对照、生效读回与结构断言）
struct ArmRun {
    std::string arm;                 // base / t_raise / neg_off
    bool ok = false;
    std::string message;
    std::vector<float> losses;       // 每 epoch train loss
    float final_loss = 0.0f;
    std::vector<float> val_losses;   // 每评估点评估平均损失
    std::vector<int> val_epochs;     // 与 val_losses 对应（1-based epoch）
    std::vector<float> lrs;          // trainer 内部实际生效 lr/epoch
    float eff_lr_e1 = -1.0f;
    float eff_lr_at_warm = -1.0f;
    // 等价注入自检修回（同一 Yolov8Loss::setup 白名单链）
    std::string eff_assigner;
    float eff_gamma = -1.0f;
    float eff_floor = -1.0f;
    bool eff_clsneg = false;
    int eff_clsmon = -1;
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

// assigner_params 值打印（int/bool/double/float 全类型；其余记 ?）
std::string params_to_str(const std::map<std::string, std::any>& pm) {
    if (pm.empty()) return "<空>";
    std::string s;
    for (const auto& kv : pm) {
        if (!s.empty()) s += ",";
        s += kv.first + "=";
        if (auto d = std::any_cast<double>(&kv.second)) s += std::to_string(*d);
        else if (auto f = std::any_cast<float>(&kv.second)) s += std::to_string(*f);
        else if (auto i = std::any_cast<int>(&kv.second)) s += std::to_string(*i);
        else if (auto b = std::any_cast<bool>(&kv.second)) s += (*b ? "true" : "false");
        else s += "?";
    }
    return s;
}

// 等价注入自检：复刻 DAGTrainer::run 的 p map 构造（assigner_type + assigner_params），
// 喂同一 Yolov8Loss::setup 白名单链，读回生效配置。
bool readback_effective(const std::map<std::string, std::any>& p, ArmRun& ar) {
    loss::Yolov8Loss yl;
    if (!yl.setup(p).ok()) return false;
    if (!yl.assigner()) return false;
    ar.eff_assigner = yl.assigner()->type();
    auto cq = std::dynamic_pointer_cast<CqglwTaaAssigner>(yl.assigner());
    if (cq) {
        ar.eff_gamma = cq->soft_gamma();
        ar.eff_floor = cq->soft_floor();
    }
    ar.eff_clsneg = yl.cls_loss_on_negatives();
    ar.eff_clsmon = yl.cls_monitor_interval();
    return true;
}

// 单臂：build + run（三臂顺序跑同一进程，数据集共享只建一次）
// extra = 该臂差异键（并入 tc.assigner_params；公共键 monitor_interval/
// cls_monitor_interval 在此统一注入）。
ArmRun run_arm(const std::string& arm,
               const std::map<std::string, std::any>& extra,
               const data::Dataset* ds) {
    ArmRun ar;
    ar.arm = arm;
    ar.vis_dir = out_root() + "/" + arm;

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        ar.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[cls-decouple] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[cls-decouple] 臂 {}: {}", arm, ar.message);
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
    tc.model_name = "cls_decouple_" + arm;   // 防 ModelManager 路径互写
    // 三臂公共：显式分配器 + 两观测键（累积语义：显式键才更新）
    tc.assigner = "cqglw_taa";
    tc.assigner_params["monitor_interval"] = kMonitorInterval;
    tc.assigner_params["cls_monitor_interval"] = kClsMonitorInterval;
    // 臂差异键
    for (const auto& kv : extra) tc.assigner_params[kv.first] = kv.second;

    // ── 生效证据①：tc 传值打印 ──
    print(MES::_inf,
          "[cls-decouple] ========== 臂 {} 开始：tc.assigner={} tc.assigner_params=[{}] "
          "lr={} warmup={} epochs={} val_interval={} seed={} vis_dir={} ==========",
          arm, *tc.assigner, params_to_str(tc.assigner_params),
          tc.learning_rate, tc.warmup_epochs, tc.epochs, tc.val_interval,
          tc.seed, tc.vis_dir);

    // ── 生效证据②：等价注入自检（同一 Yolov8Loss::setup 白名单链读回）──
    {
        std::map<std::string, std::any> p;
        if (tc.assigner) p["assigner_type"] = *tc.assigner;
        for (const auto& kv : tc.assigner_params) p[kv.first] = kv.second;
        const bool rb_ok = readback_effective(p, ar);
        print(MES::_inf,
              "[cls-decouple] 臂 {} 等价注入自检：setup_ok={} assigner='{}' "
              "soft_gamma={:.6f} soft_floor={:.6f} cls_loss_on_negatives={} cls_monitor_interval={}",
              arm, rb_ok, ar.eff_assigner, ar.eff_gamma, ar.eff_floor,
              ar.eff_clsneg, ar.eff_clsmon);
        DEBUG_EXPECT_TRUE(rb_ok);
        DEBUG_EXPECT_STREQ(ar.eff_assigner.c_str(), "cqglw_taa");
        DEBUG_EXPECT_EQ(ar.eff_clsmon, kClsMonitorInterval);
        if (arm == "base") {
            DEBUG_EXPECT_TRUE(std::fabs(ar.eff_gamma - 6.0f) < 1e-6f);
            DEBUG_EXPECT_TRUE(std::fabs(ar.eff_floor - 0.5f) < 1e-6f);
            DEBUG_EXPECT_TRUE(ar.eff_clsneg);
        } else if (arm == "t_raise") {
            DEBUG_EXPECT_TRUE(std::fabs(ar.eff_gamma - kArmBGamma) < 1e-6f);
            DEBUG_EXPECT_TRUE(std::fabs(ar.eff_floor - kArmBFloor) < 1e-6f);
            DEBUG_EXPECT_TRUE(ar.eff_clsneg);
        } else if (arm == "neg_off") {
            DEBUG_EXPECT_TRUE(!ar.eff_clsneg);
        }
    }

    clean_old_png(tc.vis_dir);

    print(MES::_inf, "[cls-decouple] 臂 {} ==================== 训练开始 ====================", arm);
    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[cls-decouple] 臂 {}: {}", arm, ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[cls-decouple] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    ar.ok = true;
    ar.losses = r.value().losses;
    ar.final_loss = r.value().final_loss;
    ar.val_losses = r.value().val_losses;
    ar.val_epochs = r.value().val_epochs;
    ar.lrs = r.value().learning_rates;

    // ── 生效证据：从 TrainResult.learning_rates 读回 trainer 内部实际生效值 ──
    if (ar.lrs.size() >= static_cast<size_t>(tc.warmup_epochs) + 1 && !ar.lrs.empty()) {
        ar.eff_lr_e1 = ar.lrs[0];
        ar.eff_lr_at_warm = ar.lrs[tc.warmup_epochs];
        print(MES::_inf,
              "[cls-decouple] 臂 {} 生效 lr 读回：e1={:.6f}（期望 {:.6f}） e{}={:.6f}（期望 {:.6f}）",
              arm, ar.eff_lr_e1, kWarmupLr, tc.warmup_epochs + 1,
              ar.eff_lr_at_warm, tc.learning_rate);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_e1, kWarmupLr, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_at_warm, kArmLr, 1e-6f);
    } else {
        print(MES::_err, "[cls-decouple] 臂 {} learning_rates 读回失败：size={} warmup={}",
              arm, ar.lrs.size(), tc.warmup_epochs);
        DEBUG_EXPECT_TRUE(false);
    }

    // ── 臂汇总：final train loss + val_loss 全曲线（meanBestIoU 由 [VAL-VIS] 事后提取）──
    print(MES::_inf, "[cls-decouple] 臂 {} 汇总：final_train_loss={:.6f} epochs={}",
          arm, ar.final_loss, ar.losses.size());
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[cls-decouple] 臂 {} 评估损失曲线（val 侧）：{}", arm, curve);
    return ar;
}

class cls_decouple_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(cls_decouple_fixture, triple_arm_cls_decouple_ablation) {
    // ── 0) 名→类映射自检 ──
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
        }
    }

    // ── 1) 数据：与 t_monitor 探针同源的两段式（保留原生 split）──
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    if (!ds_reg.ok()) {
        print(MES::_err, "[cls-decouple] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }
    print(MES::_inf, "[cls-decouple] 注册表数据集样本数={}（仅链路自检，训练不取此实例）",
          ds_reg.value()->size());

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[cls-decouple] 原生划分：size={} train={} val={}",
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
                      "[cls-decouple] 数据就绪断言失败：{} 在实际 images_dir 下不存在",
                      p.string());
            }
            DEBUG_EXPECT_TRUE(ok);
        }
        print(MES::_inf, "[cls-decouple] 数据就绪断言：images_dir={} 标注 {} 张，exists {}/{}",
              ds.images_dir().string(), file_names.size(), n_exists, file_names.size());
        DEBUG_EXPECT_EQ(n_exists, static_cast<size_t>(4));
    }

    // ── 2) 三臂顺序跑（同进程、同数据集实例、同种子同超参，仅消融键不同）──
    std::map<std::string, std::any> extra_base;    // 公共键已在 run_arm 注入；基线无差异键
    std::map<std::string, std::any> extra_tr;
    extra_tr["soft_gamma"] = kArmBGamma;           // γ≤0 被拒收 → 最小合法正值平坦化
    extra_tr["soft_floor"] = kArmBFloor;           // 下限顶格（合法上界 1.0）
    std::map<std::string, std::any> extra_no;
    extra_no["cls_loss_on_negatives"] = false;     // 关负样本 cls（分母同时切 ÷num_pos）

    ArmRun arm_a  = run_arm("base",    extra_base, &ds);
    ArmRun arm_b  = run_arm("t_raise", extra_tr,   &ds);
    ArmRun arm_c  = run_arm("neg_off", extra_no,   &ds);

    // ── 3) 结构断言（不断言任何 IoU/loss 数值大小）──
    DEBUG_ASSERT_TRUE(arm_a.ok);
    DEBUG_ASSERT_TRUE(arm_b.ok);
    DEBUG_ASSERT_TRUE(arm_c.ok);
    if (!arm_a.ok || !arm_b.ok || !arm_c.ok) return;

    for (const ArmRun* ar : {&arm_a, &arm_b, &arm_c}) {
        DEBUG_EXPECT_GT(ar->losses.size(), static_cast<size_t>(0));
        for (size_t j = 0; j < ar->losses.size(); ++j) {
            DEBUG_EXPECT_TRUE(std::isfinite(ar->losses[j]));
        }
        DEBUG_EXPECT_TRUE(std::isfinite(ar->final_loss));
        DEBUG_EXPECT_EQ(ar->val_losses.size(), static_cast<size_t>(kValPoints));
        for (size_t j = 0; j < ar->val_losses.size(); ++j) {
            DEBUG_EXPECT_TRUE(std::isfinite(ar->val_losses[j]));
        }
        if (ar->val_epochs.size() == static_cast<size_t>(kValPoints)) {
            for (size_t j = 0; j < static_cast<size_t>(kValPoints); ++j) {
                DEBUG_EXPECT_EQ(ar->val_epochs[j], static_cast<int>((j + 1) * kValInterval));
            }
        } else {
            DEBUG_EXPECT_TRUE(false);
        }
        // 每评估点 val 侧拼图 + 逐样本 PNG 存在
        int png_ok = 0;
        for (int ep = kValInterval; ep <= kEpochs; ep += kValInterval) {
            const std::string base = ar->vis_dir + "/val_epoch_" + std::to_string(ep);
            DEBUG_EXPECT_TRUE(std::filesystem::exists(base + ".png"));
            if (std::filesystem::exists(base + ".png")) ++png_ok;
            for (size_t v : val_idx) {
                DEBUG_EXPECT_TRUE(std::filesystem::exists(base + "_s" + std::to_string(v) + ".png"));
            }
        }
        print(MES::_inf, "[cls-decouple] 臂 {} 产物：val 拼图 {}/{}，逐样本每点 {} 张",
              ar->arm, png_ok, kValPoints, val_idx.size());
    }

    // ── 4) 臂隔离自证：同种子同数据下两两 loss 轨迹必须不同 ──
    //    （若逐位相同 ⇒ 消融键注入未生效 ⇒ 两臂实际同一配置 ⇒ 红）
    auto traj_identical = [](const ArmRun& x, const ArmRun& y) {
        if (x.losses.size() != y.losses.size()) return false;
        for (size_t i = 0; i < x.losses.size(); ++i) {
            if (x.losses[i] != y.losses[i]) return false;
        }
        return true;
    };
    const bool id_ab = traj_identical(arm_a, arm_b);
    const bool id_ac = traj_identical(arm_a, arm_c);
    const bool id_bc = traj_identical(arm_b, arm_c);
    DEBUG_EXPECT_TRUE(!id_ab);
    DEBUG_EXPECT_TRUE(!id_ac);
    DEBUG_EXPECT_TRUE(!id_bc);

    // ── 5) 三臂对照表（数据呈现；meanBestIoU 12 点表与 CLS MONITOR 窗口表事后提取）──
    print(MES::_inf, "[cls-decouple] ==================== 三臂对照表 ====================");
    for (const ArmRun* ar : {&arm_a, &arm_b, &arm_c}) {
        std::string curve;
        for (size_t i = 0; i < ar->val_losses.size(); ++i) {
            if (i) curve += " ";
            curve += "e" + std::to_string(i < ar->val_epochs.size() ? ar->val_epochs[i] : 0)
                     + "=" + std::to_string(ar->val_losses[i]);
        }
        print(MES::_inf,
              "[cls-decouple] 臂 {}（gamma={:.4f} floor={:.2f} neg={} clsmon={}）："
              "final_train={:.6f} val_curve=[{}]",
              ar->arm, ar->eff_gamma, ar->eff_floor, ar->eff_clsneg, ar->eff_clsmon,
              ar->final_loss, curve);
    }
    print(MES::_inf,
          "[cls-decouple] 两两 loss 轨迹逐位相同：base/t_raise={} base/neg_off={} "
          "t_raise/neg_off={}（期望全 false = 注入生效）",
          id_ab, id_ac, id_bc);
    print(MES::_inf,
          "[cls-decouple] ==================== 对照结束（val meanBestIoU 表与 "
          "[YOLO-CLS] MONITOR 行见 console 重定向） ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
