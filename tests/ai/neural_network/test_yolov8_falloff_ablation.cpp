// test_yolov8_falloff_ablation.cpp - falloff_boost（R6 特性C）双臂消融探针
//                                    （cqglw_taa k=1 关闭 vs 默认 k=5）
//
// ── 回答哪两个疑点 ──
// 1. CqglwTaaAssigner 的 q_ema 跨样本持久记忆经负样本权重
//    w = 1 + (k−1)·q_ema（falloff_boost，阶段A/阶段B 都生效）是否污染
//    4.ndjson 2训2验多图训练——gen_gap 基线 cqglw 臂 val_loss 21→28 上扬
//    的头号嫌疑即此特性（q_ema 记忆 + 局部负样本加权的组合）。
// 2. 只关掉该特性（k=1 ⇒ w≡1，其余 cqglw 状态机/soft 分层/门控一字不动）
//    后 val 曲线是否改善：改善 ⇒ falloff 污染坐实；与基线基本重合 ⇒
//    嫌疑排除，回到 soft 分层 / 阶段机 / 数据本身。
//
// ── 怎么解读输出（只看数据，不断言数值）──
//   · 臂 falloff_k1 的 val_loss / meanBestIoU 显著优于臂 falloff_k5 →
//     falloff_boost 负样本加权是泛化劣化主因；
//   · 两臂基本重合 → 与该特性无关（w 在 q_ema≈0 的锚上本来就≈1）；
//   · 臂 falloff_k5 应与 gen_gap 基线 cqglw 臂逐位交叉验证（seed/数据/超参
//     全同；DAGTrainer 每次 run 由 cfg.seed 重建全部 RNG ⇒ 臂位无关）：
//     基线 val_curve = e25=21.256851 … e150=27.937561、final=2.925664、
//     meanBestIoU 0.0369/0.0204/0.3506/0.3550/0.3584/0.3591。
//   前提仍是「真图数据」——图缺失会静默走 generate_placeholder 占位噪声，
//   由「数据就绪结构性断言」（标注 file_name 在实际 images_dir 下全部
//   exists，先于任何 trainer.run）守护，任一缺失即响亮红。
//   每臂结束打印 final train loss + val_loss 全曲线（val_interval=25，6 个点），
//   [VAL-VIS] 日志由 DAGTrainer 自然打印（含每轮 val 的 meanBestIoU summary）。
//
// ── 臂隔离 / falloff_boost 生效证据 ──
//   注入路径（代码确认）：TrainConfig.assigner_params（程序最高优先）>
//   TrainConfig falloff_boost optional > 网络 JSON loss.params > 模块默认 5.0；
//   DAGTrainer::run 组 p map → Yolov8Loss::setup 白名单键（13+1：…align_ema,
//   falloff_boost, falloff_skip_starved_gt）累积 → AssignerRegistry 新建
//   CqglwTaaAssigner::configure。两臂都显式设 tc.assigner="cqglw_taa"
//   （Yolov8Loss setup 累积语义：params 显式带键才更新）。
//   DAGTrainer 未公开 loss_fn_ 访问器，无法读 trainer 内部生效实例；故证据四层：
//   ① 打印每臂 tc.assigner + tc.assigner_params 传值；
//   ② 等价注入自检——复刻 DAGTrainer::run 的 p map 构造喂给同一
//      Yolov8Loss::setup 白名单链，dynamic_cast 读回 falloff_boost()：
//      臂 A 期望 1.0、臂 B 期望 5.0（模块默认；JSON 预设不含该键），
//      即日志中的「生效 assigner 参数」；
//   ③ 注册表按名创建 + 实例 type() 自检；
//   ④ 同种子同数据下两臂 loss 轨迹必须不同（q_ema>0 的锚从第 2 epoch 起
//      k=1 与 k=5 的 w 开始分叉；若逐位相同 ⇒ 注入未生效 ⇒ 红）。
//
// ── 训练条件（双臂完全一致）──
//   YOLOV8N / img_size 640 / batch 1 / 150 epoch / CPU / seed 42 /
//   cosine + warmup(3) / val_interval=25（val_loss 曲线 + 6 次 vis）/
//   val_samples=0（val 全量 2 张进拼图）/ val_conf 0.25 / visualize=false /
//   test_on_finish=false / model_name 带臂名防 ModelManager 路径互写 /
//   产物 build/_falloff_ablation/<arm>/。
//   断言全部结构性（run ok / losses 有限 / val_losses 非空 / 末轮 vis 产物
//   存在 / 生效 k 读回 1 与 5 / 两臂轨迹不同），不断言任何 IoU/loss 数值大小。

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
#include <map>
#include <any>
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
// 与 gen_gap 探针完全同源——不走 <exe_dir>/res/datasets/4 缓存（那里 images/
// 为空、缓存命中又跳过下载，图缺失会静默走占位噪声）。
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}

std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_falloff_ablation";
}

// 单臂运行结果（供末尾对照表与结构断言）
struct ArmRun {
    std::string arm;                 // 臂名（falloff_k1 / falloff_k5，目录名）
    bool ok = false;
    std::string message;
    float effective_k = -1.0f;       // 等价注入自检修回的生效 falloff_boost
    std::vector<float> losses;       // 每 epoch train loss
    float final_loss = 0.0f;
    std::vector<float> val_losses;   // 每个 val_interval 的 val 平均损失
    std::vector<int> val_epochs;     // 与 val_losses 对应（1-based epoch）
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

// 等价注入自检：复刻 DAGTrainer::run 的 p map 构造（本探针只用
// assigner + assigner_params 两个键；run 里可选 optional 字段本探针不设），
// 喂给同一 Yolov8Loss::setup 白名单链，dynamic_cast 读回生效的 falloff_boost。
// 返回读回的 k（失败返回负值），type_out 回传生效分配器实例 type()。
float effective_falloff_after_setup(const std::map<std::string, std::any>& p,
                                    std::string& type_out) {
    type_out.clear();
    loss::Yolov8Loss yl;
    auto sr = yl.setup(p);
    if (!sr.ok()) return -1.0f;
    if (!yl.assigner()) return -2.0f;
    type_out = yl.assigner()->type();
    auto cq = std::dynamic_pointer_cast<CqglwTaaAssigner>(yl.assigner());
    if (!cq) return -3.0f;
    return cq->falloff_boost();
}

// 单臂：build + run（两臂顺序跑在同一进程，数据集共享只建一次）
// inject_k1=true ⇒ tc.assigner_params 注入 falloff_boost=1（关闭 R6 特性C）；
// inject_k1=false ⇒ 不带该键（模块默认 k=5，与 gen_gap 基线 cqglw 臂同配置）。
ArmRun run_arm(const std::string& arm, bool inject_k1, const data::Dataset* ds) {
    ArmRun ar;
    ar.arm = arm;
    ar.vis_dir = out_root() + "/" + arm;
    ar.prefix = ar.vis_dir + "/val_epoch_" + std::to_string(kEpochs);

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        ar.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[falloff-ablation] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[falloff-ablation] 臂 {}: {}", arm, ar.message);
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
    tc.model_name = "falloff_ablation_" + arm;   // 防 ModelManager 路径互写
    // 两臂都显式设置（Yolov8Loss::setup 累积语义：显式键才更新，缺键保留旧值）
    tc.assigner = "cqglw_taa";
    if (inject_k1) tc.assigner_params["falloff_boost"] = 1.0f;   // k=1 ⇒ w 恒 1

    // ── 生效参数证据①：打印每臂传值 ──
    std::string params_str = "<空>";
    if (!tc.assigner_params.empty()) {
        params_str.clear();
        for (const auto& kv : tc.assigner_params) {
            if (!params_str.empty()) params_str += ",";
            params_str += kv.first + "=";
            if (auto d = std::any_cast<double>(&kv.second)) {
                params_str += std::to_string(*d);
            } else if (auto f = std::any_cast<float>(&kv.second)) {
                params_str += std::to_string(*f);
            } else {
                params_str += "?";
            }
        }
    }
    print(MES::_inf,
          "[falloff-ablation] ========== 臂 {} 开始：tc.assigner={} tc.assigner_params=[{}] "
          "epochs={} val_interval={} vis_dir={} ==========",
          arm, *tc.assigner, params_str, tc.epochs, tc.val_interval, tc.vis_dir);

    // ── 生效参数证据②：等价注入自检（同一 setup 白名单链读回生效 k）──
    {
        std::map<std::string, std::any> p;
        if (tc.assigner) p["assigner_type"] = *tc.assigner;
        for (const auto& kv : tc.assigner_params) p[kv.first] = kv.second;
        std::string eff_type;
        ar.effective_k = effective_falloff_after_setup(p, eff_type);
        print(MES::_inf,
              "[falloff-ablation] 臂 {} 等价注入自检：p 含 assigner_type='{}' {} → "
              "Yolov8Loss::setup 后生效分配器 type='{}' falloff_boost()={:.6f}"
              "（k=1 ⇒ w=1+(k−1)·q_ema≡1 关闭；k=5 为模块默认）",
              arm, *tc.assigner,
              inject_k1 ? std::string("且 falloff_boost=1.0") : std::string("不含 falloff_boost 键"),
              eff_type, ar.effective_k);
        DEBUG_EXPECT_STREQ(eff_type.c_str(), "cqglw_taa");
        DEBUG_EXPECT_TRUE(std::fabs(ar.effective_k - (inject_k1 ? 1.0f : 5.0f)) < 1e-6f);
    }

    // 开跑前清掉本臂目录旧 PNG（exists 断言防假通过）
    clean_old_png(tc.vis_dir);

    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[falloff-ablation] 臂 {}: {}", arm, ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[falloff-ablation] 臂 {}: {}", arm, ar.message);
        return ar;
    }

    ar.ok = true;
    ar.losses = r.value().losses;
    ar.final_loss = r.value().final_loss;
    ar.val_losses = r.value().val_losses;
    ar.val_epochs = r.value().val_epochs;

    // ── 臂汇总：final train loss + val_loss 全曲线 ──
    print(MES::_inf, "[falloff-ablation] 臂 {} 汇总：final_train_loss={:.6f} epochs={}",
          arm, ar.final_loss, ar.losses.size());
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[falloff-ablation] 臂 {} val_loss 曲线：{}", arm, curve);
    return ar;
}

class falloff_ablation_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(falloff_ablation_fixture, dual_arm_falloff_boost_ablation) {
    // ── 0) 名→类映射自检：注册表按名创建，实例 type() 必须与请求一致 ──
    //    （两臂同为 cqglw_taa，差异只在 falloff_boost 配置键）
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        if (created.ok()) {
            DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "cqglw_taa");
            print(MES::_inf, "[falloff-ablation] 分配器注册表自检：名 'cqglw_taa' → 实例 type()='{}'",
                  created.value()->type());
        }
    }

    // ── 1) 数据：与 gen_gap 探针完全同源的构造（照搬其两段式，保留原生 split）──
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
        print(MES::_err, "[falloff-ablation] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }
    print(MES::_inf, "[falloff-ablation] 注册表数据集样本数={}（仅链路自检，训练不取此实例）",
          ds_reg.value()->size());

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));   // 构造失败会静默清空 images_

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[falloff-ablation] 原生划分：size={} train={} val={}",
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
                      "[falloff-ablation] 数据就绪断言失败：{} 在实际 images_dir 下不存在（将走占位噪声）",
                      p.string());
            }
            DEBUG_EXPECT_TRUE(ok);
        }
        print(MES::_inf, "[falloff-ablation] 数据就绪断言：images_dir={} 标注 {} 张，exists {}/{}",
              ds.images_dir().string(), file_names.size(), n_exists, file_names.size());
    }

    // ── 2) 双臂顺序跑（同进程、同数据集实例、同种子同超参，仅 falloff_boost 键不同）──
    ArmRun arm_a = run_arm("falloff_k1", /*inject_k1=*/true,  &ds);  // 臂 A：k=1 关闭 R6 特性C
    ArmRun arm_b = run_arm("falloff_k5", /*inject_k1=*/false, &ds);  // 臂 B：默认 k=5（对照基线）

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
        print(MES::_inf, "[falloff-ablation] 臂 {} 末轮 vis 产物：拼图 {} + 逐样本 {} 张（val 样本数 {}）",
              ar->arm, std::filesystem::exists(ar->prefix + ".png"), val_idx.size(),
              val_idx.size());
    }

    // ── 3b) falloff_boost 生效读回（run 前等价注入自检的结果）──
    DEBUG_EXPECT_TRUE(std::fabs(arm_a.effective_k - 1.0f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(arm_b.effective_k - 5.0f) < 1e-6f);

    // ── 4) 臂隔离自证：同种子同数据下两臂 loss 轨迹必须不同 ──
    //    （若逐位相同 ⇒ falloff_boost 注入未生效 ⇒ 两臂实际同一配置 ⇒ 红）
    bool trajectories_identical =
        (arm_a.losses.size() == arm_b.losses.size());
    if (trajectories_identical) {
        for (size_t i = 0; i < arm_a.losses.size(); ++i) {
            if (arm_a.losses[i] != arm_b.losses[i]) { trajectories_identical = false; break; }
        }
    }
    DEBUG_EXPECT_TRUE(!trajectories_identical);

    // ── 5) 双臂对照表（数据呈现，判读口径见头注释）──
    print(MES::_inf, "[falloff-ablation] ==================== 双臂对照表 ====================");
    for (const ArmRun* ar : {&arm_a, &arm_b}) {
        std::string curve;
        for (size_t i = 0; i < ar->val_losses.size(); ++i) {
            if (i) curve += " ";
            curve += "e" + std::to_string(i < ar->val_epochs.size() ? ar->val_epochs[i] : 0)
                     + "=" + std::to_string(ar->val_losses[i]);
        }
        print(MES::_inf,
              "[falloff-ablation] 臂 {}（tc.assigner=cqglw_taa 生效 k={:.1f}）：final_train={:.6f} "
              "val_curve=[{}] vis_dir={}",
              ar->arm, ar->effective_k, ar->final_loss, curve, ar->vis_dir);
    }
    print(MES::_inf, "[falloff-ablation] 两臂 loss 轨迹逐位相同={}（期望 false=注入生效）",
          trajectories_identical);
    print(MES::_inf, "[falloff-ablation] 注：DAGTrainer 未公开 loss_fn_ 访问器，trainer 内部生效"
                     "分配器实例不可程序化读取；falloff_boost 生效依据 = 上行 tc.assigner_params 传值 + "
                     "等价注入自检读回 falloff_boost()（同一 Yolov8Loss::setup 白名单链）+ "
                     "注册名自检 + 轨迹不同 + test_dag_trainer::run_injects_assigner_only_when_explicit（注入路径）");
    print(MES::_inf, "[falloff-ablation] ==================== 对照结束 ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
