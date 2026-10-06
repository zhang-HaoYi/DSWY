// test_yolov8_pos_denom_fix_probe.cpp - R1 修复验证探针（pos_cls_denom 正锚分母解耦）
//
// ── 背景（T9 三臂消融定责，commit cb7c22b7）──
//   多图泛化崩坏主因：cls_loss_on_negatives=true 时正锚 cls 梯度也 ÷na≈8400
//   （d_cls=(p−t)/cls_denom，denom=neg?na:num_pos）⇒ 正锚梯度被稀释 646×，
//   健康锚 conf 卡 0.02-0.09 到不了 val_conf=0.25 阈值；T9 C 臂（neg 关 → ÷13）
//   conf 冲到 0.37-0.46、e50-e60 meanBestIoU 0.3482/0.3501/0.3519。
//   该开关是双变量（负项开关 + 正锚梯度增益），归因混杂 ⇒ R1 修复：拆独立白名单键
//   pos_cls_denom（⚠ 口径更新 2026-10-05：白名单现 19 键，其后增 falloff_skip_starved_gt、
//   neg_cls_denom 与 denom_scope（批级分母轮 +1）；pos 缺省 0 自 91a1dcb7 起 = ÷max(num_pos,1) 非「位级不变」，
//   neg 缺省自 954c691f 起亦 = ÷max(num_pos,1)——臂 D「负锚仍÷na」系旧口径，本场景
//   num_pos=13 下负锚缺省恰÷13），>0=正锚 cls 固定分母。
//   辅因（本轮不动）：阶段A soft 分层 t 天花板 best×w_geo<1（R2 另论）。
//   遗留教训：B 臂（抬 t）e40+ 归零 ⇒ 修复臂必须跑 150 轮验证持久性，60 轮不定案。
//
// ── 三臂（仅消融键不同，其余完全一致）──
//   臂 A —— 基线：neg 开、pos_cls_denom 不设。预期复现 T9 base 量级
//           （T9 e15≈0.2137 / e25≈0.0181 meanBestIoU + 健康锚 conf<0.1）；
//   臂 D —— **修复臂**：neg 开 + pos_cls_denom=13（正锚梯度÷13、负锚仍÷na）；
//   臂 C —— 参照：neg 关（T9 C 曲线 .3482/.3501/.3519 三方锚，同 seed 跨进程对拍）。
//
// ── 判读（数字判据，事后从 console/日志提取，不肉眼读图）──
//   a. D e50-e150 meanBestIoU ≥0.3 且 e100-e150 不归零（B 教训）；
//   b. D 健康锚 conf（[YOLO-CLS] MONITOR conf均）>0.25 可见、贴 t；
//   c. D 废锚 conf/组数 vs A 下降（neg 项保留是否仍在压尾）；
//   d. D vs A 全程 30 点表。
//
// ── 训练条件（三臂一致，抄 T9 lr0005_w3 臂）──
//   YOLOV8N / 4.ndjson 原生 2训2验 / img_size 640 / batch 1 / **150 epoch** / CPU /
//   seed 42 / cosine + warmup 3（warmup_lr 0.001 / final_lr 0.0001）/
//   **val_interval=5（30 点：e5..e150，与 T9 同口径；e15/e25 恰为 val 点可对拍）** / val_samples=0 /
//   val_conf 0.25 / visualize=false / test_on_finish=false / assigner="cqglw_taa" +
//   cls_monitor_interval=5 + monitor_interval=5 / model_name 带臂名防路径互写 /
//   产物 build/_pos_denom_fix/<arm>/，console 重定向 build/_pos_denom_fix_console.txt。
//
// ── T9 对拍注意（如实报告口径）──
//   T9 为 60ep×val_interval=5；本探针 150ep ⇒ cosine total_epochs=150（lr_scheduler
//   分母=cfg.epochs），post-warmup lr 轨迹与 T9 不同 ⇒ 位级复现 T9 曲线在 150ep 下
//   不可行（先于 val_interval 影响）。A/C 对拍按「量级/形状」判读并如实报告偏差。
//
// ── 生效证据（四层，抄 cls_decouple 探针范式）──
//   ① 打印每臂 tc.assigner_params 传值；
//   ② 等价注入自检——复刻 DAGTrainer::run 的 p map 喂同一 Yolov8Loss::setup 白名单链，
//      读回 pos_cls_denom()/cls_loss_on_negatives()/cls_monitor_interval()：
//      A 期望 0/true/5、D 期望 13/true/5、C 期望 0/false/5；
//   ③ 注册表按名创建 + 实例 type() 自检；
//   ④ 轨迹对拍（2026-10-05 口径）：A/D 逐位相同=正确（91a1dcb7 后缺省=÷max(num_pos,1)，
//      num_pos=13 场景缺省≡显式13，注入生效由 eff_posdenom 断言钉住）；
//      A/C、D/C 必须不同（neg 开关注入生效 ⇒ 逐位相同 ⇒ 红）。
//
// ── 断言全部结构性（不判 IoU/loss 数值大小）──
//   run ok / losses 有限 / val_losses 恰 30 点且 epochs=5..150 / 生效 lr 读回匹配 /
//   数据就绪 4/4（先于训练）/ 原生 2训2验 + 划分不相交 / 生效配置读回匹配 /
//   两两轨迹不同 / 每评估点 val 侧拼图+逐样本 PNG 存在。
//   判读数据（三臂 val meanBestIoU 30 点表、CLS MONITOR 窗口表、T9 对拍值）
//   从 build/_pos_denom_fix_console.txt 与 exe 目录 log 文件事后提取。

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

constexpr int kEpochs = 150;            // B 教训：60 轮不定案，修复臂须验持久性
constexpr int kValInterval = 5;         // 30 个评估点（e5..e150）——任务口径 val_interval=5
                                         // 与 T9 同款；e15/e25 恰为 val 点可对拍基线量级
constexpr int kValPoints = kEpochs / kValInterval;   // 30
constexpr float kWarmupLr = 0.001f;
constexpr float kFinalLr = 0.0001f;
constexpr float kArmLr = 0.005f;         // lr0005_w3 臂同款
constexpr int   kArmWarmup = 3;
constexpr int   kMonitorInterval = 5;      // 分配器 monitor_interval（对照）
constexpr int   kClsMonitorInterval = 5;   // loss cls_monitor_interval（观测键）
constexpr int   kArmPosDenom = 13;         // 臂 D：正锚 cls 固定分母（=本数据 num_pos）

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}

// 数据集根目录（SOURCE_DIR 下 examples 仓内资产：COCO 标注 + 4 张真图）。
// 与 T9/cls_decouple 探针完全同源——不走 <exe_dir>/res/datasets/4 缓存。
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_pos_denom_fix";
}

// 单臂运行结果（供末尾对照、生效读回与结构断言）
struct ArmRun {
    std::string arm;                 // A / D / C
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
    float eff_posdenom = -1.0f;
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
    ar.eff_posdenom = yl.pos_cls_denom();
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
        print(MES::_err, "[pos-denom] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[pos-denom] 臂 {}: {}", arm, ar.message);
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
    tc.model_name = "posdenom_" + arm;   // 防 ModelManager 路径互写
    // 三臂公共：显式分配器 + 两观测键（累积语义：显式键才更新）
    tc.assigner = "cqglw_taa";
    tc.assigner_params["monitor_interval"] = kMonitorInterval;
    tc.assigner_params["cls_monitor_interval"] = kClsMonitorInterval;
    // 臂差异键
    for (const auto& kv : extra) tc.assigner_params[kv.first] = kv.second;

    // ── 生效证据①：tc 传值打印 ──
    print(MES::_inf,
          "[pos-denom] ========== 臂 {} 开始：tc.assigner={} tc.assigner_params=[{}] "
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
              "[pos-denom] 臂 {} 等价注入自检：setup_ok={} assigner='{}' "
              "pos_cls_denom={:.1f} cls_loss_on_negatives={} cls_monitor_interval={}",
              arm, rb_ok, ar.eff_assigner, ar.eff_posdenom, ar.eff_clsneg, ar.eff_clsmon);
        DEBUG_EXPECT_TRUE(rb_ok);
        DEBUG_EXPECT_STREQ(ar.eff_assigner.c_str(), "cqglw_taa");
        DEBUG_EXPECT_EQ(ar.eff_clsmon, kClsMonitorInterval);
        if (arm == "A") {
            // 基线：键不设 → 读回 0（现行为）；neg 默认开
            DEBUG_EXPECT_TRUE(std::fabs(ar.eff_posdenom - 0.0f) < 1e-6f);
            DEBUG_EXPECT_TRUE(ar.eff_clsneg);
        } else if (arm == "D") {
            DEBUG_EXPECT_TRUE(std::fabs(ar.eff_posdenom - static_cast<float>(kArmPosDenom)) < 1e-6f);
            DEBUG_EXPECT_TRUE(ar.eff_clsneg);
        } else if (arm == "C") {
            DEBUG_EXPECT_TRUE(std::fabs(ar.eff_posdenom - 0.0f) < 1e-6f);
            DEBUG_EXPECT_TRUE(!ar.eff_clsneg);
        }
    }

    clean_old_png(tc.vis_dir);

    print(MES::_inf, "[pos-denom] 臂 {} ==================== 训练开始 ====================", arm);
    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[pos-denom] 臂 {}: {}", arm, ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[pos-denom] 臂 {}: {}", arm, ar.message);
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
              "[pos-denom] 臂 {} 生效 lr 读回：e1={:.6f}（期望 {:.6f}） e{}={:.6f}（期望 {:.6f}）",
              arm, ar.eff_lr_e1, kWarmupLr, tc.warmup_epochs + 1,
              ar.eff_lr_at_warm, tc.learning_rate);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_e1, kWarmupLr, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_at_warm, kArmLr, 1e-6f);
    } else {
        print(MES::_err, "[pos-denom] 臂 {} learning_rates 读回失败：size={} warmup={}",
              arm, ar.lrs.size(), tc.warmup_epochs);
        DEBUG_EXPECT_TRUE(false);
    }

    // ── 臂汇总：final train loss + val_loss 全曲线（meanBestIoU 由 [VAL-VIS] 事后提取）──
    print(MES::_inf, "[pos-denom] 臂 {} 汇总：final_train_loss={:.6f} epochs={}",
          arm, ar.final_loss, ar.losses.size());
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[pos-denom] 臂 {} 评估损失曲线（val 侧）：{}", arm, curve);
    return ar;
}

class pos_denom_fix_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(pos_denom_fix_fixture, triple_arm_pos_denom_fix) {
    // ── 0) 名→类映射自检 ──
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
        }
    }

    // ── 1) 数据：与 T9/cls_decouple 探针同源的两段式（保留原生 split）──
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    if (!ds_reg.ok()) {
        print(MES::_err, "[pos-denom] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }
    print(MES::_inf, "[pos-denom] 注册表数据集样本数={}（仅链路自检，训练不取此实例）",
          ds_reg.value()->size());

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[pos-denom] 原生划分：size={} train={} val={}",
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
                      "[pos-denom] 数据就绪断言失败：{} 在实际 images_dir 下不存在",
                      p.string());
            }
            DEBUG_EXPECT_TRUE(ok);
        }
        print(MES::_inf, "[pos-denom] 数据就绪断言：images_dir={} 标注 {} 张，exists {}/{}",
              ds.images_dir().string(), file_names.size(), n_exists, file_names.size());
        DEBUG_EXPECT_EQ(n_exists, static_cast<size_t>(4));
    }

    // ── 2) 三臂顺序跑（同进程、同数据集实例、同种子同超参，仅消融键不同）──
    std::map<std::string, std::any> extra_a;    // 公共键已在 run_arm 注入；基线无差异键
    std::map<std::string, std::any> extra_d;
    extra_d["pos_cls_denom"] = kArmPosDenom;    // 修复臂：正锚 cls 固定分母 13（neg 仍开）
    std::map<std::string, std::any> extra_c;
    extra_c["cls_loss_on_negatives"] = false;   // 参照臂：关负样本 cls（分母同时切 ÷num_pos）

    ArmRun arm_a = run_arm("A", extra_a, &ds);
    ArmRun arm_d = run_arm("D", extra_d, &ds);
    ArmRun arm_c = run_arm("C", extra_c, &ds);

    // ── 3) 结构断言（不断言任何 IoU/loss 数值大小）──
    DEBUG_ASSERT_TRUE(arm_a.ok);
    DEBUG_ASSERT_TRUE(arm_d.ok);
    DEBUG_ASSERT_TRUE(arm_c.ok);
    if (!arm_a.ok || !arm_d.ok || !arm_c.ok) return;

    for (const ArmRun* ar : {&arm_a, &arm_d, &arm_c}) {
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
        print(MES::_inf, "[pos-denom] 臂 {} 产物：val 拼图 {}/{}，逐样本每点 {} 张",
              ar->arm, png_ok, kValPoints, val_idx.size());
    }

    // ── 4) 臂隔离自证：轨迹对拍（2026-10-05 口径更新）──
    //    A≡D（逐位相同=正确）：91a1dcb7 起 pos_cls_denom 缺省=÷max(num_pos,1)，
    //    本场景 num_pos=13 ⇒ 缺省与显式 13 消费端完全等价；「注入生效」由上方
    //    eff_posdenom 断言（A=0 / D=13）钉住，轨迹相同验证的是等价性而非未注入。
    //    A/C、D/C 必须不同（C 臂 neg 关 ⇒ loss 少负锚项，注入生效）。
    auto traj_identical = [](const ArmRun& x, const ArmRun& y) {
        if (x.losses.size() != y.losses.size()) return false;
        for (size_t i = 0; i < x.losses.size(); ++i) {
            if (x.losses[i] != y.losses[i]) return false;
        }
        return true;
    };
    const bool id_ad = traj_identical(arm_a, arm_d);
    const bool id_ac = traj_identical(arm_a, arm_c);
    const bool id_dc = traj_identical(arm_d, arm_c);
    DEBUG_EXPECT_TRUE(id_ad);
    DEBUG_EXPECT_TRUE(!id_ac);
    DEBUG_EXPECT_TRUE(!id_dc);

    // ── 5) 三臂对照表（数据呈现；meanBestIoU 30 点表与 CLS MONITOR 窗口表事后提取）──
    print(MES::_inf, "[pos-denom] ==================== 三臂对照表 ====================");
    for (const ArmRun* ar : {&arm_a, &arm_d, &arm_c}) {
        std::string curve;
        for (size_t i = 0; i < ar->val_losses.size(); ++i) {
            if (i) curve += " ";
            curve += "e" + std::to_string(i < ar->val_epochs.size() ? ar->val_epochs[i] : 0)
                     + "=" + std::to_string(ar->val_losses[i]);
        }
        print(MES::_inf,
              "[pos-denom] 臂 {}（posdenom={:.1f} neg={} clsmon={}）："
              "final_train={:.6f} val_curve=[{}]",
              ar->arm, ar->eff_posdenom, ar->eff_clsneg, ar->eff_clsmon,
              ar->final_loss, curve);
    }
    print(MES::_inf,
          "[pos-denom] 两两 loss 轨迹逐位相同：A/D={}（期望 true=num_pos13 等价） "
          "A/C={} D/C={}（期望 false=neg 开关注入生效）",
          id_ad, id_ac, id_dc);
    print(MES::_inf,
          "[pos-denom] ==================== 对照结束（val meanBestIoU 表与 "
          "[YOLO-CLS] MONITOR 行见 console 重定向 / exe 目录 log） ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
