// test_yolov8_train_eval_diff_probe.cpp - train/eval 双路径前向+解码差异探针（塌缩臂 lr0005_w3 单臂）
//
// ── 背景 ──
//   MONITOR 插桩（test_yolov8_t_monitor_probe）显示塌缩窗口 e15-e25：
//   train 分配时刻 pred vs GT IoU 持续上升（样本0 0.47→0.59→0.64），而同模型同图
//   的评估侧 [VAL-VIS] meanBestIoU 归 0（高 conf 框全部打偏，conf≈0.99+iou=0）。
//   两数不可能同时为真 ⇒ 分配用的框与评估用的框不是同一批。三嫌疑：
//     ① eval 前向模式与 train 不同（BN running stats / train-eval 切换 bug）
//     ② 评估框解码/后处理与训练解码不同（DFL/anchor/坐标反算）
//     ③ 评估坐标映射错位（最早 P1 双图拼接「左图 y 对 x 错位」）
//
// ── 路径调研结论（本探针实验的代码依据）──
//   训练前向：dag_trainer.cpp:371 forward_once（run 内 lambda，inference_mode_=false
//     → 每次 router.clear()）→ :1519 loss_fn_->compute(pred, target)
//     → yolov8_loss.cpp:1068 compute → :480 compute_loss_impl 内部解码：
//     scale_sizes 元数据（:1083 自动推断 input=sqrt(anchors*1024/21)）、
//     S_px=scale_sizes.back().first*32（:498）、stride=round(S_px/H)（:506）、
//     anchor (w+0.5)*stride（:515）、DFL×stride → 绝对像素框（:539-544）、
//     GT×S_px（:575-578）→ 分配器（绝对像素系）。
//   评估前向：dag_trainer.cpp:2120 run_inference_vis_ → :1855 forward_impl_
//     （inference_mode_=true → 不清 router）→ :2173 PostProcessorRegistry
//     "yolov8_decode" = post_processor.cpp:249 DetectDflNmsDecoder：
//     fill_detect_config（post_processor.cpp:26）取 feat_h/w（从 router 实际张量）
//     与 input_h/w，conf≥0.25 + NMS(0.45) → 归一化框。
//   train/eval 切换点：**全 src 无 DAGTrainer 侧 set_training 调用**（set_training
//     仅存在于 inference_engine.cpp:214 与 composite_operator.cpp:120 级联实现）；
//     BatchNormOperator::training_ 默认 true（batch_norm_operator.h:135）。
//     ⇒ 生产训练与生产评估前向的 BN 均为 training 态（batch stats），结构上不存在
//     「eval 切 running stats」——嫌疑①在生产中的形态是「根本没切」。
//   检查点：dag_trainer.cpp:1684 save_every → CheckpointIO::save；checkpoint_io.cpp:187
//     **只保存 parameters()（BN gamma/beta），不保存 running_mean/var**
//     （batch_norm.cpp:69-70 allocate 为 0/1 初始值）⇒ 恢复态跑 set_training(false)
//     前向会用未训练的 running stats——本探针量化该差异。
//
// ── 实验设计（单臂 lr0005_w3，与 collapse/train_side 同条件：seed42 / bs=1 /
//    60ep cosine warmup3 / val_interval=5 原生 2训2验 / cqglw 默认）──
//   Phase1 训练：save_every=5 落盘 epoch_*.json（e15 保存点 = val e15 同权重，
//     顺序：dag_trainer.cpp:1684 保存先于 :1709 val 评估），val 曲线对拍
//     已知 e15=0.2137 / e25=0.0181。
//   Phase2 探针（ckpt ∈ {e15,e20,e25} × 图 ∈ {2 train + 2 val}）：
//     · DAGBuilder::build(resolved cfg) + CheckpointIO::load_into 恢复权重
//       （测试文件内封装；同 build 函数 ⇒ 与训练 DAG 同构，load 参数元数校验把关）
//     · F1 = set_training(true) 前向（= 生产训练/评估的实际 BN 状态）
//       F2 = set_training(false) 前向（名义 eval；running stats 为 ckpt 未含的初始值，
//            专门量化嫌疑①「若真按标准 eval 切模式会差多少」）
//       F1' = F1 重复前向（确定性基线，diff 应≈0）
//     · 训练侧解码：Yolov8Loss + 测试内注册的 probe_capture 分配器（包装 cqglw_taa，
//       记录 assign() 入参 pred_boxes/anchor_centers/pred_scores/gt 后原样委托）
//       ⇒ 拿到**生产训练路径**解码出的全部 8400 框（绝对像素）+ last_train_assign 正锚
//     · 评估侧解码：fill_detect_config + "yolov8_decode"（与 run_inference_vis_ 同参）
//       两档：生产口径 conf=0.25+NMS0.45；全量口径 conf=0+NMS1.0（不抑制，按 conf
//       降序与训练侧全量框配对 → 同 raw 同 anchor 集的纯解码 diff）
//     · 中间量：letterbox scale/pad（COCO w/h 复算）、loss 侧 S_px/scale_sizes/stride、
//       eval 侧 input_h/input_w（注意 fill_detect_config 对 4D 输入取 dim(1)=3，
//       数学上被 stride 抵消——原样打印供判读）、feat_h/w、block_order、raw 形状
//   判据（数字回答）：
//     ① max|F1-F2|（前向模式差）+ 生产不切模式的代码证据（头注释行号）
//     ② 同 raw 全量配对 max|Δbox|（解码差）；若≈0 ⇒ 解码等价，差异不在此
//     ③ 评估框 vs GT IoU 复算（dag_trainer 同款 per-GT best 公式）：
//        框相交而复算/生产 meanBestIoU=0 ⇒ 匹配/统计 bug；复算>0 且框打偏 ⇒ 解码/坐标
//     ④ val 图复算与同 run [VAL-VIS] 行对照（checkpoint 恢复忠实性 + 统计口径）
//
// ── 断言全部结构性（不判 IoU/loss 数值大小）──
//   run ok / losses 有限 / val 恰 12 点且 epochs=5..60 / e15、e25 val 宽松区间对拍 /
//   ckpt 15/20/25 存在 / 探针 DAG build+load ok / raw 大小 =8400*(nc+64) /
//   F1 两次前向确定性（容差）/ capture 计数 = 8400 / 双侧解码 result.ok /
//   关键打印行由 console（build/_train_eval_diff_console.txt）事后提取。
//
// ── 运行产物 ──
//   build/_train_eval_diff_console.txt（重定向）；build/_te_diff/{vis,ckpt}/。

#include "debug/test.hpp"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
// 注意顺序坑：registry 头必须在 dag_builder.h 之前 include（collapse 探针同款说明）
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/training/dag_trainer.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/data/detect_dataset.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/training/confusion_matrix_calculator.h"

#include "message/print.hpp"
#include "thread/pool.hpp"
#include "parser/json/json_value.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::training;

namespace {

constexpr int kEpochs = 60;
constexpr int kValInterval = 5;
constexpr int kValPoints = kEpochs / kValInterval;   // 12
constexpr float kWarmupLr = 0.001f;
constexpr float kFinalLr = 0.0001f;
constexpr float kArmLr = 0.005f;         // 塌缩臂 lr（同 train_side lr0005_w3）
constexpr int   kArmWarmup = 3;
constexpr int   kSaveEvery = 5;          // ckpt: epoch_5..60；保留 15/20/25
constexpr int   kKeepCkpts[3] = {15, 20, 25};
constexpr int   kTopK = 10;              // 每侧打印 top-conf 框数
constexpr size_t kExpectedAnchors = 8400; // 80*80+40*40+20*20（640 输入）

std::string ndjson_path() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4.ndjson";
}
// 与 collapse/train_side 同源：SOURCE_DIR 下 COCO 标注 + 真图（不走 exe 缓存）
std::string dataset_root() {
    return std::string(SOURCE_DIR) + "/examples/yolov8_demo/res/datasets/4";
}
std::string out_root() {
    return std::string(SOURCE_DIR) + "/build/_te_diff";
}
std::string ckpt_root() { return out_root() + "/ckpt"; }

// ═════════════════════════════════════════════════════════════════════════════
// 测试内捕获分配器：注册为 "probe_capture"，包装真实 cqglw_taa。
// assign() 记录训练路径解码产物（pred_boxes 绝对像素 / anchor 中心 / cls logits /
// GT）后原样委托 inner ⇒ 损失与分配行为与生产完全一致，仅旁路读数。
// ═════════════════════════════════════════════════════════════════════════════
struct CaptureData {
    std::vector<std::array<float, 4>> pred_boxes;              // 绝对像素 ltrb
    std::vector<std::pair<float, float>> anchor_centers;       // 绝对像素
    std::vector<std::vector<float>> pred_scores;               // cls logits / anchor
    std::vector<AI::neural_network::training::Target> gts;     // GT（绝对像素）
    void clear() {
        pred_boxes.clear(); anchor_centers.clear();
        pred_scores.clear(); gts.clear();
    }
};
CaptureData g_cap;   // 单线程探针

class ProbeCaptureAssigner : public AI::neural_network::training::AssignerBase {
public:
    // 注意：不可在构造函数里嵌套 AssignerRegistry::create —— TypeRegistry::create
    // 是持锁调用工厂，嵌套 create 同一注册表会死锁（resource deadlock）。
    // 改为首次 configure/assign 时惰性创建 inner（此时已不在 registry 锁内）。

    mylib::result<AI::neural_network::training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>& anchor_centers,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>& pred_scores,
        const std::vector<AI::neural_network::training::Target>& gt_targets) const override
    {
        // 记录训练路径喂给分配器的解码框（= 生产训练侧 pred_boxes）
        g_cap.anchor_centers = anchor_centers;
        g_cap.pred_boxes = pred_boxes;
        g_cap.pred_scores = pred_scores;
        g_cap.gts = gt_targets;
        ensure_inner();
        if (!inner_) {
            return mylib::result<AI::neural_network::training::AssignerResult>::failure(
                mylib::error_code::internal_error, "probe_capture: inner cqglw_taa 为空");
        }
        if (!inner_configured_) {
            inner_->configure(pending_params_);
            inner_configured_ = true;
        }
        return inner_->assign(anchor_centers, pred_boxes, pred_scores, gt_targets);
    }

    void configure(const std::map<std::string, std::any>& params) override {
        pending_params_ = params;
        inner_configured_ = false;   // 新参数待转发
        ensure_inner();
        if (inner_) {
            inner_->configure(params);
            inner_configured_ = true;
        }
    }

    std::string type() const override { return "probe_capture"; }

private:
    void ensure_inner() const {
        if (inner_) return;
        auto inner = AI::neural_network::registry::AssignerRegistry::create("cqglw_taa");
        if (inner.ok()) inner_ = inner.value();
    }

    mutable std::shared_ptr<AI::neural_network::training::AssignerBase> inner_;
    mutable bool inner_configured_ = false;
    std::map<std::string, std::any> pending_params_;
};

void ensure_probe_assigner_registered() {
    using namespace AI::neural_network::registry;
    if (!AssignerRegistry::has_assigner("probe_capture")) {
        auto r = AssignerRegistry::register_assigner(
            "probe_capture",
            []() -> std::unique_ptr<AI::neural_network::training::AssignerBase> {
                return std::make_unique<ProbeCaptureAssigner>();
            });
        if (!r.ok()) {
            print(MES::_err, "[te-diff] probe_capture 注册失败: {}", r.message());
        }
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// config 解析（复刻 DAGTrainer::build 的 num_classes auto → 数据集 nc 替换，
// 保证探针 DAG 与训练 DAG 同构 ⇒ CheckpointIO 按位回填成立）
// ═════════════════════════════════════════════════════════════════════════════
NetworkConfig resolve_config(const NetworkConfig& in, int actual_nc) {
    NetworkConfig cfg = in;
    for (auto& op : cfg.operators) {
        if (op.type != "detect_head") continue;
        auto it = op.params.find("num_classes");
        if (it == op.params.end()) continue;
        bool is_auto = false;
        if (auto* i = std::any_cast<int>(&it->second))       is_auto = (*i == -1);
        else if (auto* s = std::any_cast<std::string>(&it->second)) is_auto = (*s == "auto");
        else if (auto* d = std::any_cast<double>(&it->second)) is_auto = (*d < 0);
        if (is_auto) it->second = actual_nc;
    }
    return cfg;
}

// 从 resolved config 提取 detect 元数据（复刻 DAGTrainer::build:211-228 注入逻辑）
struct DetectMeta {
    int num_classes = 0;
    int reg_max = 16;
    std::string block_order = "cls_first";
    bool found = false;
};
DetectMeta detect_meta_of(const NetworkConfig& cfg) {
    DetectMeta m;
    for (const auto& op : cfg.operators) {
        if (op.type != "detect_head") continue;
        m.found = true;
        if (auto it = op.params.find("num_classes"); it != op.params.end()) {
            try { m.num_classes = std::any_cast<int>(it->second); } catch (...) {}
        }
        if (auto it = op.params.find("reg_max"); it != op.params.end()) {
            try { m.reg_max = std::any_cast<int>(it->second); } catch (...) {}
        }
        if (auto it = op.params.find("block_order"); it != op.params.end()) {
            try { if (auto s = std::any_cast<std::string>(&it->second)) m.block_order = *s; }
            catch (...) {}
        }
        break;
    }
    return m;
}

// ═════════════════════════════════════════════════════════════════════════════
// 探针前向：复刻 forward_impl_（dag_trainer.cpp:1855-1989）CPU 路径——
// 拓扑序、deps>1 → forward_multi、source → forward(input)、单输入 → forward(dep)。
// 设备恒 CPU（训练同款）。
// ═════════════════════════════════════════════════════════════════════════════
bool forward_cpu(AI::neural_network::runtime::DAGBuildResult& dag,
                 const Tensor& input_4d,
                 std::string& out_last)
{
    dag.router.clear();
    for (size_t oi = 0; oi < dag.operators.size(); ++oi) {
        const std::string& name = dag.operator_names[oi];
        auto& op = dag.operators[oi];
        auto deps = AI::neural_network::runtime::DAGBuilder::get_dependencies(name, dag.connections);
        if (deps.size() > 1) {
            std::vector<Tensor> inputs;
            inputs.reserve(deps.size());
            for (const auto& d : deps) {
                if (!dag.router.has(d)) {
                    print(MES::_err, "[te-diff] forward: 算子 {} 依赖 {} 缺失", name, d);
                    return false;
                }
                inputs.push_back(dag.router.get(d));
            }
            auto r = op->forward_multi(inputs);
            if (!r.ok()) {
                print(MES::_err, "[te-diff] forward_multi {} 失败: {}", name, r.message());
                return false;
            }
            dag.router.store(name, r.value());
        } else if (deps.empty()) {
            auto r = op->forward(input_4d);
            if (!r.ok()) {
                print(MES::_err, "[te-diff] source forward {} 失败: {}", name, r.message());
                return false;
            }
            dag.router.store(name, r.value());
        } else {
            if (!dag.router.has(deps[0])) {
                print(MES::_err, "[te-diff] forward: 算子 {} 依赖 {} 缺失", name, deps[0]);
                return false;
            }
            auto r = op->forward(dag.router.get(deps[0]));
            if (!r.ok()) {
                print(MES::_err, "[te-diff] forward {} 失败: {}", name, r.message());
                return false;
            }
            dag.router.store(name, r.value());
        }
    }
    out_last = dag.operator_names.back();
    return dag.router.has(out_last);
}

void set_all_training(AI::neural_network::runtime::DAGBuildResult& dag, bool training) {
    for (auto& op : dag.operators) {
        if (op) op->set_training(training);   // CompositeOperator 级联到子算子/融合算子内 bn
    }
}

// 递归找第一个 BatchNorm（融合算子内），打印 training 态与 running stats
const operators::BatchNormOperator* find_first_bn(
    const std::vector<std::shared_ptr<OperatorBase>>& ops)
{
    for (const auto& op : ops) {
        if (!op) continue;
        if (auto* bn = dynamic_cast<const operators::BatchNormOperator*>(op.get())) return bn;
        if (auto* comp = dynamic_cast<const operators::CompositeOperator*>(op.get())) {
            if (auto* bn = find_first_bn(comp->sub_operators())) return bn;
        }
    }
    return nullptr;
}

// ═════════════════════════════════════════════════════════════════════════════
// 小工具：sigmoid / IoU / meanBestIoU 复算（公式同 dag_trainer.cpp:2288-2352
// per-GT class-agnostic best + 无 det 记 0 计入分母）
// ═════════════════════════════════════════════════════════════════════════════
float sigmoid_f(float x) {
    x = std::min(std::max(x, -100.0f), 100.0f);
    return 1.0f / (1.0f + std::exp(-x));
}

float iou_ltrb(float al, float at, float ar, float ab,
               float bl, float bt, float br, float bb)
{
    return ConfusionMatrixCalculator::compute_iou(al, at, ar, ab, bl, bt, br, bb);
}

// dets: {l,t,r,b,cls,conf}（归一化）；target: [N,5]（cls,l,t,r,b 归一化）
// 返回 per-GT best IoU 均值；det 空 → 每 GT 记 0（与 VAL-VIS no_pred 分支同口径）
float mean_best_iou(const std::vector<float>& target,
                    const std::vector<std::array<float, 6>>& dets)
{
    const size_t num_gt = target.size() / 5;
    if (num_gt == 0) return -1.0f;   // 无 GT 标 "-"
    double sum = 0.0;
    for (size_t g = 0; g < num_gt; ++g) {
        const float gl = target[g * 5 + 1], gt = target[g * 5 + 2];
        const float gr = target[g * 5 + 3], gb = target[g * 5 + 4];
        if (dets.empty()) { sum += 0.0; continue; }
        float best = 0.0f;
        for (const auto& d : dets) {
            best = std::max(best, iou_ltrb(gl, gt, gr, gb, d[0], d[1], d[2], d[3]));
        }
        sum += best;
    }
    return static_cast<float>(sum / static_cast<double>(num_gt));
}

std::string fmt4(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    return buf;
}

// ═════════════════════════════════════════════════════════════════════════════
// 训练臂：单臂 lr0005_w3（与 collapse lr0005 臂完全同条件），save_every=5 落 ckpt
// ═════════════════════════════════════════════════════════════════════════════
struct ArmRun {
    bool ok = false;
    std::string message;
    std::vector<float> losses;
    float final_loss = 0.0f;
    std::vector<float> val_losses;
    std::vector<int> val_epochs;
    std::vector<float> lrs;
    float eff_lr_e1 = -1.0f;
    float eff_lr_at_warm = -1.0f;
    float val_e15 = -1.0f;
    float val_e25 = -1.0f;
};

ArmRun run_arm(const data::Dataset* ds) {
    ArmRun ar;

    auto cfg = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg.ok()) {
        ar.message = "预设解析失败: " + cfg.message();
        print(MES::_err, "[te-diff] {}", ar.message);
        return ar;
    }

    DAGTrainer trainer;
    auto built = trainer.build(cfg.value(), ds);
    if (!built.ok()) {
        ar.message = "build 失败: " + built.message();
        print(MES::_err, "[te-diff] {}", ar.message);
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
    tc.val_samples = 0;
    tc.val_conf = 0.25f;
    tc.visualize = false;
    tc.test_on_finish = false;
    tc.vis_dir = out_root();
    tc.model_name = "te_diff_probe";              // 防 ModelManager 路径互写
    tc.save_every = kSaveEvery;                   // ckpt e5..e60
    tc.checkpoint_dir = ckpt_root();
    tc.assigner = "cqglw_taa";                    // 默认参数（同 collapse lr0005 臂）

    print(MES::_inf,
          "[te-diff] 生效配置：tc.learning_rate={:.6f} tc.warmup_epochs={} "
          "tc.warmup_lr={:.6f} tc.final_lr={:.6f} tc.lr_scheduler_type={} tc.assigner={} "
          "epochs={} val_interval={} save_every={} checkpoint_dir={} seed={} vis_dir={}",
          tc.learning_rate, tc.warmup_epochs, tc.warmup_lr, tc.final_lr,
          tc.lr_scheduler_type, *tc.assigner, tc.epochs, tc.val_interval,
          tc.save_every, tc.checkpoint_dir, tc.seed, tc.vis_dir);

    std::error_code ec;
    std::filesystem::create_directories(ckpt_root(), ec);

    print(MES::_inf, "[te-diff] ==================== 训练开始 ====================");
    auto r = trainer.run(*ds, tc);
    if (!r.ok()) {
        ar.message = "训练失败: " + r.message();
        print(MES::_err, "[te-diff] {}", ar.message);
        return ar;
    }
    if (!r.value().ok) {
        ar.message = "训练未成功: " + r.value().message;
        print(MES::_err, "[te-diff] {}", ar.message);
        return ar;
    }

    ar.ok = true;
    ar.losses = r.value().losses;
    ar.final_loss = r.value().final_loss;
    ar.val_losses = r.value().val_losses;
    ar.val_epochs = r.value().val_epochs;
    ar.lrs = r.value().learning_rates;

    // 生效证据：lr 读回
    if (ar.lrs.size() >= static_cast<size_t>(tc.warmup_epochs) + 1 && !ar.lrs.empty()) {
        ar.eff_lr_e1 = ar.lrs[0];
        ar.eff_lr_at_warm = ar.lrs[tc.warmup_epochs];
        print(MES::_inf,
              "[te-diff] 生效 lr 读回：e1={:.6f}（期望 warmup_lr={:.6f}） "
              "e{}={:.6f}（期望 learning_rate={:.6f}） epochs_recorded={}",
              ar.eff_lr_e1, kWarmupLr, tc.warmup_epochs + 1, ar.eff_lr_at_warm,
              tc.learning_rate, ar.lrs.size());
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_e1, kWarmupLr, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(ar.eff_lr_at_warm, kArmLr, 1e-6f);
    } else {
        print(MES::_err, "[te-diff] learning_rates 读回失败：size={}", ar.lrs.size());
        DEBUG_EXPECT_TRUE(false);
    }

    // val 对拍：注意两套口径——
    //  ① val_loss（evaluate_loss）：与 collapse 探针 lr0005 臂逐位一致（同 dag_trainer
    //    同守卫口径；注：21.612371/21.560305 是 2026-10-05 训练态口径历史值，
    //    第四轮切 eval 口径后两探针同变，窗口以本轮实测重标见下方断言注释）
    //  ② [VAL-VIS] meanBestIoU：已知 e15=0.2137 / e25=0.0181（collapse console
    //    的 summary 行）——该值是 val 侧评估口径，测试内无法读自己的 stdout，
    //    留给 console（build/_train_eval_diff_console.txt）事后提取对拍。
    for (size_t i = 0; i < ar.val_epochs.size(); ++i) {
        if (ar.val_epochs[i] == 15) ar.val_e15 = ar.val_losses[i];
        if (ar.val_epochs[i] == 25) ar.val_e25 = ar.val_losses[i];
    }
    std::string curve;
    for (size_t i = 0; i < ar.val_losses.size(); ++i) {
        if (i) curve += " ";
        curve += "e" + std::to_string(i < ar.val_epochs.size() ? ar.val_epochs[i] : 0)
                 + "=" + std::to_string(ar.val_losses[i]);
    }
    print(MES::_inf, "[te-diff] 评估损失曲线（val 原生 2 样本）：{}", curve);
    print(MES::_inf,
          "[te-diff] VAL 对拍①val_loss：e15={:.6f}（collapse 21.612371） "
          "e25={:.6f}（collapse 21.560305） | 口径②[VAL-VIS] meanBestIoU 已知 "
          "e15=0.2137/e25=0.0181 见 console summary 行",
          ar.val_e15, ar.val_e25);

    // 清理非保留 ckpt（只留 e15/e20/e25，控制磁盘）
    int kept = 0, removed = 0;
    for (int e = kSaveEvery; e <= kEpochs; e += kSaveEvery) {
        bool keep = false;
        for (int k : kKeepCkpts) if (e == k) keep = true;
        auto p = std::filesystem::path(ckpt_root()) / ("epoch_" + std::to_string(e) + ".json");
        if (!keep && std::filesystem::exists(p, ec)) {
            std::filesystem::remove(p, ec);
            ++removed;
        } else if (keep && std::filesystem::exists(p, ec)) {
            ++kept;
        }
    }
    print(MES::_inf, "[te-diff] checkpoint 清理：保留 {} 个（15/20/25），删除 {} 个",
          kept, removed);
    return ar;
}

// ═════════════════════════════════════════════════════════════════════════════
// 单 ckpt × 单图探针
// ═════════════════════════════════════════════════════════════════════════════
void probe_one(AI::neural_network::runtime::DAGBuildResult& dag,
               const NetworkConfig& cfg,
               const DetectMeta& meta,
               const data::DetectDataset& ds,
               size_t img_idx,
               int epoch_tag,
               const std::string& split_tag)
{
    auto sample_r = ds.get(img_idx);
    if (!sample_r.ok()) {
        print(MES::_err, "[te-diff] ds.get({}) 失败: {}", img_idx, sample_r.message());
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    const Tensor input_4d = sample_r.value().input.unsqueeze(0);
    const Tensor& target = sample_r.value().target;   // [N,5] 归一化 ltrb

    print(MES::_inf,
          "[te-diff] ==== ckpt=e{} img={} split={} raw_expected={} ====",
          epoch_tag, img_idx, split_tag,
          kExpectedAnchors * static_cast<size_t>(meta.num_classes + meta.reg_max * 4));

    // ── 前向 F1（training=true，生产训练/评估实际状态）──
    // BN running stats 初值必须在任何前向之前打印（training 态前向会更新 running stats）
    if (const auto* bn0 = find_first_bn(dag.operators)) {
        const auto& rm0 = bn0->running_mean();
        const auto& rv0 = bn0->running_var();
        print(MES::_inf,
              "[te-diff] BN初值(前向前): training={} running_mean[0..2]={:.4f},{:.4f},{:.4f} "
              "running_var[0..2]={:.4f},{:.4f},{:.4f}",
              bn0->training(),
              rm0.size() > 0 ? rm0[0] : 0.f, rm0.size() > 1 ? rm0[1] : 0.f, rm0.size() > 2 ? rm0[2] : 0.f,
              rv0.size() > 0 ? rv0[0] : 0.f, rv0.size() > 1 ? rv0[1] : 0.f, rv0.size() > 2 ? rv0[2] : 0.f);
    }
    set_all_training(dag, true);
    std::string out_name;
    if (!forward_cpu(dag, input_4d, out_name)) { DEBUG_EXPECT_TRUE(false); return; }
    const Tensor raw_f1 = dag.router.get(out_name);

    // F1 确定性重复（基线：diff 应≈0，否则前向非确定 ⇒ 所有结论失效）
    if (!forward_cpu(dag, input_4d, out_name)) { DEBUG_EXPECT_TRUE(false); return; }
    const Tensor raw_f1b = dag.router.get(out_name);
    double det_max = 0.0;
    {
        const auto& a = raw_f1.values();
        const auto& b = raw_f1b.values();
        DEBUG_EXPECT_EQ(a.size(), b.size());
        for (size_t i = 0; i < a.size() && i < b.size(); ++i)
            det_max = std::max(det_max, static_cast<double>(std::fabs(a[i] - b[i])));
    }

    // ── 前向 F2（set_training(false)，名义 eval 模式；ckpt 不含 running stats）──
    set_all_training(dag, false);
    if (!forward_cpu(dag, input_4d, out_name)) { DEBUG_EXPECT_TRUE(false); return; }
    const Tensor raw_f2 = dag.router.get(out_name);
    set_all_training(dag, true);   // 恢复

    DEBUG_EXPECT_EQ(raw_f1.size(), raw_f2.size());
    double f_max = 0.0, f_sum = 0.0;
    {
        const auto& a = raw_f1.values();
        const auto& b = raw_f2.values();
        for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
            const double d = std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i]));
            f_max = std::max(f_max, d);
            f_sum += d;
        }
    }
    const double f_mean = raw_f1.size() > 0 ? f_sum / static_cast<double>(raw_f1.size()) : 0.0;

    print(MES::_inf,
          "[te-diff] RAW fwd: size={} rawName={} F1_repeat_maxdiff={:.3e} "
          "F1_vs_F2(training=false) maxdiff={:.6f} meandiff={:.3e}",
          raw_f1.size(), out_name, det_max, f_max, f_mean);
    // 判据①打印：前向模式差（若 F1 重复不为 0 先暴露非确定性）
    // caveat：F2 的 running stats = ckpt 未保存 + 被 F1 两次前向滚动过的值（非训练末态）
    // 口径变更记录（2026-10-18 第四轮）：生产评估已切 eval——evaluate_loss/
    // run_inference_vis_ 入口套 eval_training_guard（dag_trainer.cpp）整表
    // set_training(false)；本 F1/F2 对照保留，量化「训练态 vs eval 态」前向差。
    print(MES::_inf, "[te-diff] VERDICT_F1 F1_vs_F2_maxdiff={:.6f} "
          "(F1_repeat≈0 ⇒ 前向确定；生产评估已同 eval 口径切 BN 模式（eval_training_guard），"
          "此 diff 量化「训练态 vs eval 态」差——且 F2 的 running stats 非训练末态，偏大)",
          f_max);

    // BN 状态证据（此处在 F1/F2 前向之后：running stats 已被 training 态前向更新过，
    // 与「BN初值(前向前)」行对照可确认 checkpoint 不含 running stats、且前向会滚动它）
    if (const auto* bn = find_first_bn(dag.operators)) {
        const auto& rm = bn->running_mean();
        const auto& rv = bn->running_var();
        print(MES::_inf,
              "[te-diff] BN证据(前向后): training={} running_mean[0..2]={:.4f},{:.4f},{:.4f} "
              "running_var[0..2]={:.4f},{:.4f},{:.4f}",
              bn->training(),
              rm.size() > 0 ? rm[0] : 0.f, rm.size() > 1 ? rm[1] : 0.f, rm.size() > 2 ? rm[2] : 0.f,
              rv.size() > 0 ? rv[0] : 0.f, rv.size() > 1 ? rv[1] : 0.f, rv.size() > 2 ? rv[2] : 0.f);
    }

    // ── 训练侧解码（Yolov8Loss 生产路径 + probe_capture 记录）──
    auto loss_r = registry::LossRegistry::create("yolov8");
    DEBUG_EXPECT_TRUE(loss_r.ok());
    if (!loss_r.ok()) return;
    auto loss = loss_r.value();

    std::map<std::string, std::any> lp = cfg.loss.params;   // {assigner_type:cqglw_taa, beta:2}
    lp["assigner_type"] = std::string("probe_capture");     // 捕获包装（inner 仍 cqglw_taa）
    lp["num_classes"] = meta.num_classes;
    lp["reg_max"] = meta.reg_max;
    // block_order / scale_sizes 不注入 ⇒ 与生产 build() 同路径（默认 cls_first + 自动推断）
    auto setup_r = loss->setup(lp);
    DEBUG_EXPECT_TRUE(setup_r.ok());

    g_cap.clear();
    auto lv = loss->compute(raw_f1, target);
    DEBUG_EXPECT_TRUE(lv.ok());
    const size_t n_cap = g_cap.pred_boxes.size();
    print(MES::_inf,
          "[te-diff] LOSS解码: captured={} loss={:.6f}（生产 compute 路径，assigner=probe_capture→cqglw_taa）",
          n_cap, lv.ok() ? lv.value() : -1.0f);
    DEBUG_EXPECT_EQ(n_cap, kExpectedAnchors);

    // loss 侧元数据（复刻 yolov8_loss.cpp:497-506 打印）
    const double per_anchor = static_cast<double>(meta.num_classes) +
                              static_cast<double>(meta.reg_max) * 4.0;
    const double total_anchors = static_cast<double>(raw_f1.size()) / per_anchor;
    const float inferred_input = total_anchors > 0
        ? static_cast<float>(std::sqrt(total_anchors * 1024.0 / 21.0)) : 0.0f;
    print(MES::_inf,
          "[te-diff] LOSS_meta: nc={} reg_max={} block_order={} total_anchors={:.0f} "
          "inferred_input={:.1f} S_px={:.1f} scale_sizes={80,40,20} stride={{8,16,32}}",
          meta.num_classes, meta.reg_max, meta.block_order, total_anchors,
          inferred_input, std::floor(inferred_input / 32.0f) * 32.0f);

    // top-conf 训练侧框（conf = sigmoid(max cls logit)）+ 与 GT IoU（像素系：GT×640）
    struct BoxC { float conf; std::array<float, 4> box; size_t idx; };
    std::vector<BoxC> loss_top;
    loss_top.reserve(n_cap);
    for (size_t i = 0; i < n_cap; ++i) {
        float mx = -1e30f;
        for (float v : g_cap.pred_scores[i]) mx = std::max(mx, v);
        loss_top.push_back({sigmoid_f(mx), g_cap.pred_boxes[i], i});
    }
    std::sort(loss_top.begin(), loss_top.end(),
              [](const BoxC& a, const BoxC& b) { return a.conf > b.conf; });

    const size_t num_gt = target.size() / 5;
    auto gt_px = [&](size_t g, int k) {
        return target.values()[g * 5 + 1 + k] * 640.0f;
    };

    for (size_t k = 0; k < kTopK && k < loss_top.size(); ++k) {
        const auto& b = loss_top[k].box;   // 像素 ltrb
        float best = 0.0f;
        for (size_t g = 0; g < num_gt; ++g) {
            best = std::max(best, iou_ltrb(gt_px(g, 0), gt_px(g, 1), gt_px(g, 2), gt_px(g, 3),
                                           b[0], b[1], b[2], b[3]));
        }
        print(MES::_inf,
              "[te-diff] LOSS_TOP[{}] anchor={} conf={:.4f} box_px=[{:.1f},{:.1f},{:.1f},{:.1f}] "
              "box_norm=[{},{},{},{}] iouGT={:.4f}",
              k, loss_top[k].idx, loss_top[k].conf, b[0], b[1], b[2], b[3],
              fmt4(b[0] / 640.0f), fmt4(b[1] / 640.0f), fmt4(b[2] / 640.0f), fmt4(b[3] / 640.0f),
              best);
    }

    // 分配正锚的框（last_train_assign：compute 后 cache 有效）
    if (auto* yl = dynamic_cast<loss::Yolov8Loss*>(loss.get())) {
        if (const auto* ar = yl->last_train_assign()) {
            int shown = 0;
            int npos = 0;
            for (size_t i = 0; i < ar->target_gt_inds.size(); ++i) {
                if (ar->target_gt_inds[i] < 0) continue;
                ++npos;
                if (shown >= 3) continue;
                const auto& b = g_cap.pred_boxes[i];
                const int gi = ar->target_gt_inds[i];
                float iou = 0.0f;
                if (gi >= 0 && static_cast<size_t>(gi) < num_gt) {
                    iou = iou_ltrb(gt_px(static_cast<size_t>(gi), 0), gt_px(static_cast<size_t>(gi), 1),
                                   gt_px(static_cast<size_t>(gi), 2), gt_px(static_cast<size_t>(gi), 3),
                                   b[0], b[1], b[2], b[3]);
                }
                // 正锚 conf：判定「健康框是否 conf<0.25 被评估阈值过滤」的关键数字
                float conf_pos = 0.0f;
                if (i < g_cap.pred_scores.size()) {
                    float mx = -1e30f;
                    for (float v : g_cap.pred_scores[i]) mx = std::max(mx, v);
                    conf_pos = sigmoid_f(mx);
                }
                print(MES::_inf,
                      "[te-diff] LOSS_POS[{}] anchor={} gt={} conf={:.4f} "
                      "box_px=[{:.1f},{:.1f},{:.1f},{:.1f}] iouGT={:.4f}{}",
                      shown, i, gi, conf_pos, b[0], b[1], b[2], b[3], iou,
                      conf_pos < 0.25f ? " ←conf<0.25 被评估阈值过滤" : "");
                ++shown;
            }
            print(MES::_inf, "[te-diff] LOSS_POS total={}（分配正锚数，num_pos）", npos);
        }
    }

    // 训练侧 meanBestIoU 复算（全量框 conf 不过滤，按 VAL-VIS 同公式）——与 MONITOR 口径呼应
    {
        std::vector<std::array<float, 6>> ndets;
        ndets.reserve(loss_top.size());
        for (const auto& c : loss_top) {
            ndets.push_back({c.box[0] / 640.0f, c.box[1] / 640.0f,
                             c.box[2] / 640.0f, c.box[3] / 640.0f, 0.0f, c.conf});
        }
        const float mb = mean_best_iou(
            [&]() { std::vector<float> t(target.values().begin(), target.values().end()); return t; }(),
            ndets);
        print(MES::_inf, "[te-diff] LOSS_meanBestIoU_all={:.4f}（全量 8400 框复算）", mb);

        // ── 判据④：conf 与框质量的联合分布（钉死「分配健康 vs 评估归 0」的口径机制）──
        //   · good 框 = IoU≥0.4：它们的 max conf 是否 <0.25（被评估阈值过滤）
        //   · hot 框  = conf≥0.99：它们的 best IoU 是否 ≈0（高 conf 全打偏）
        float good_max_conf = -1.0f; size_t n_good = 0;
        float hot_best_iou = 0.0f;   size_t n_hot = 0;
        float thresh25_best = 0.0f;  size_t n_t25 = 0;
        for (const auto& c : loss_top) {
            float best = 0.0f;
            for (size_t g = 0; g < num_gt; ++g) {
                best = std::max(best, iou_ltrb(gt_px(g, 0), gt_px(g, 1), gt_px(g, 2), gt_px(g, 3),
                                               c.box[0], c.box[1], c.box[2], c.box[3]));
            }
            if (best >= 0.4f) { ++n_good; good_max_conf = std::max(good_max_conf, c.conf); }
            if (c.conf >= 0.99f) { ++n_hot; hot_best_iou = std::max(hot_best_iou, best); }
            if (c.conf >= 0.25f) { ++n_t25; thresh25_best = std::max(thresh25_best, best); }
        }
        print(MES::_inf,
              "[te-diff] VERDICT_G4 conf-IoU耦合: good(IoU>=0.4)={} 其max_conf={:.4f} | "
              "hot(conf>=0.99)={} 其bestIoU={:.4f} | conf>=0.25 框数={} 其bestIoU={:.4f}",
              n_good, good_max_conf, n_hot, hot_best_iou, n_t25, thresh25_best);
        print(MES::_inf,
              "[te-diff] VERDICT_G4 解读: 若 good.max_conf<0.25 ⇒ 健康框被评估 conf 阈值"
              "过滤（分配不设阈值故健康）⇒ 矛盾=口径选择效应；hot.bestIoU≈0 ⇒ "
              "conf≈1 的框本身打偏（conf 与框质量脱钩）");
    }

    // ── 评估侧解码（fill_detect_config + yolov8_decode，与 run_inference_vis_:2163-2176 同参）──
    auto eval_decode = [&](float conf_thr, float iou_thr, int max_det,
                           std::vector<std::array<float, 6>>& out,
                           inference::PostProcessConfig* pcfg_out) -> bool {
        inference::PostProcessConfig pcfg;
        pcfg.decoder = "yolov8_decode";
        pcfg.conf_threshold = conf_thr;
        pcfg.iou_threshold = iou_thr;
        pcfg.max_detections = max_det;
        pcfg.batch_size = 1;
        auto get_tensor = [&](const std::string& n, Tensor& t) -> bool {
            if (!dag.router.has(n)) return false;
            t = dag.router.get(n);
            return true;
        };
        inference::fill_detect_config(pcfg, cfg, dag.operators, dag.operator_names,
                                      get_tensor, {input_4d});
        if (pcfg_out) *pcfg_out = pcfg;
        auto dec = inference::PostProcessorRegistry::instance().create("yolov8_decode", pcfg);
        if (!dec.ok()) {
            print(MES::_err, "[te-diff] eval 解码器创建失败: {}", dec.message());
            return false;
        }
        auto res = dec.value()->decode({raw_f1}, pcfg);
        if (!res.ok()) {
            print(MES::_err, "[te-diff] eval decode 失败: {}", res.message());
            return false;
        }
        out.clear();
        if (!res.value().detections.empty()) {
            for (const auto& d : res.value().detections[0]) {
                out.push_back({d.l, d.t, d.r, d.b,
                               static_cast<float>(d.class_id), d.confidence});
            }
        }
        return true;
    };

    // eval 元数据打印（嫌疑③中间量：注意 input_h 来自 4D 输入 dim(1)=通道=3，
    // 数学上被 stride=input_h/H 抵消——原样打印供判读）
    inference::PostProcessConfig pcfg_prod;
    std::vector<std::array<float, 6>> eval_prod;
    const bool ok_prod = eval_decode(0.25f, 0.45f, 300, eval_prod, &pcfg_prod);
    DEBUG_EXPECT_TRUE(ok_prod);
    if (ok_prod) {
        std::string fh, fw;
        for (size_t i = 0; i < pcfg_prod.feat_h_list.size(); ++i) {
            if (i) { fh += ","; fw += ","; }
            fh += std::to_string(pcfg_prod.feat_h_list[i]);
            fw += std::to_string(pcfg_prod.feat_w_list[i]);
        }
        print(MES::_inf,
              "[te-diff] EVAL_meta: input_h={} input_w={} feat_h=[{}] feat_w=[{}] "
              "block_order={} nc={} reg_max={} batch={} "
              "（input_h=dim(1) 对 4D[1,C,H,W] 取到通道数；t=stride_h*(…)/input_h 数学抵消）",
              pcfg_prod.input_h, pcfg_prod.input_w, fh, fw, pcfg_prod.block_order,
              pcfg_prod.num_classes, pcfg_prod.reg_max, pcfg_prod.batch_size);

        std::vector<std::array<float, 6>> ndets = eval_prod;
        std::sort(ndets.begin(), ndets.end(),
                  [](const auto& a, const auto& b) { return a[5] > b[5]; });
        for (size_t k = 0; k < kTopK && k < ndets.size(); ++k) {
            const auto& d = ndets[k];
            float best = 0.0f;
            for (size_t g = 0; g < num_gt; ++g) {
                best = std::max(best, iou_ltrb(gt_px(g, 0), gt_px(g, 1), gt_px(g, 2), gt_px(g, 3),
                                               d[0] * 640.0f, d[1] * 640.0f,
                                               d[2] * 640.0f, d[3] * 640.0f));
            }
            print(MES::_inf,
                  "[te-diff] EVAL_TOP[{}] conf={:.4f} box_norm=[{},{},{},{}] iouGT={:.4f}",
                  k, d[5], fmt4(d[0]), fmt4(d[1]), fmt4(d[2]), fmt4(d[3]), best);
        }
        const float mb = mean_best_iou(
            [&]() { std::vector<float> t(target.values().begin(), target.values().end()); return t; }(),
            eval_prod);
        print(MES::_inf,
              "[te-diff] EVAL_n={} meanBestIoU_prod={:.4f}（conf0.25+NMS0.45，VAL-VIS 同口径复算）",
              eval_prod.size(), mb);
        print(MES::_inf, "[te-diff] VERDICT_G3 eval_meanBestIoU={:.4f}（>0 且 VAL-VIS 打 0 ⇒ 统计 bug；"
              "=0 ⇒ 框真不相交 ⇒ 解码/坐标）", mb);
    }

    // 全量解码（conf=0 + NMS1.0 不抑制）→ 与训练侧按 conf 降序全量配对 ⇒ 纯解码 diff
    std::vector<std::array<float, 6>> eval_full;
    const bool ok_full = eval_decode(0.0f, 1.0f, 100000, eval_full, nullptr);
    DEBUG_EXPECT_TRUE(ok_full);
    if (ok_full && !loss_top.empty() && !eval_full.empty()) {
        std::vector<BoxC> loss_sorted = loss_top;   // 已按 conf 降序（全量 8400）
        std::vector<std::array<float, 6>> ev_sorted = eval_full;
        std::sort(ev_sorted.begin(), ev_sorted.end(),
                  [](const auto& a, const auto& b) { return a[5] > b[5]; });
        const size_t npair = std::min(loss_sorted.size(), ev_sorted.size());
        double max_box = 0.0, max_conf = 0.0;
        for (size_t k = 0; k < npair; ++k) {
            max_conf = std::max(max_conf,
                static_cast<double>(std::fabs(loss_sorted[k].conf - ev_sorted[k][5])));
            for (int c = 0; c < 4; ++c) {
                max_box = std::max(max_box, static_cast<double>(std::fabs(
                    loss_sorted[k].box[c] / 640.0f - ev_sorted[k][c])));
            }
        }
        print(MES::_inf,
              "[te-diff] PAIR 全量配对: nL={} nE={} npair={} max|dconf|={:.3e} max|dbox|={:.6f}",
              loss_sorted.size(), ev_sorted.size(), npair, max_conf, max_box);
        for (size_t k = 0; k < kTopK && k < npair; ++k) {
            const auto& L = loss_sorted[k];
            const auto& E = ev_sorted[k];
            print(MES::_inf,
                  "[te-diff] PAIR[{}] dconf={:.3e} dbox=[{:.5f},{:.5f},{:.5f},{:.5f}] "
                  "L=({},{}) E=({},{},{},{})",
                  k, std::fabs(L.conf - E[5]),
                  std::fabs(L.box[0] / 640.0f - E[0]), std::fabs(L.box[1] / 640.0f - E[1]),
                  std::fabs(L.box[2] / 640.0f - E[2]), std::fabs(L.box[3] / 640.0f - E[3]),
                  fmt4(L.box[0] / 640.0f), fmt4(L.box[1] / 640.0f),
                  fmt4(E[0]), fmt4(E[1]), fmt4(E[2]), fmt4(E[3]));
        }
        print(MES::_inf,
              "[te-diff] VERDICT_G2 decode_pair_maxbox={:.6f} "
              "(≈0 ⇒ 同 raw 双解码等价，嫌疑②排除；>0 ⇒ 解码差异，看 PAIR[0] 哪个分量)",
              max_box);
    }
}

// ═════════════════════════════════════════════════════════════════════════════
class te_diff_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
        ensure_built_in_registered();
        ensure_probe_assigner_registered();
    }
    void tear_down() override {}
};

DEBUG_TEST_F(te_diff_fixture, train_eval_diff_probe) {
    // ── 0) 名→类映射自检 ──
    {
        auto created = registry::AssignerRegistry::create("cqglw_taa");
        DEBUG_EXPECT_TRUE(created.ok());
        auto cap = registry::AssignerRegistry::create("probe_capture");
        DEBUG_EXPECT_TRUE(cap.ok());
        if (cap.ok()) {
            DEBUG_EXPECT_STREQ(cap.value()->type().c_str(), "probe_capture");
        }
    }

    // ── 1) 数据：原生 2训2验（同 collapse 探针两段式）──
    data::DatasetConfig ds_cfg;
    ds_cfg.type = "ndjson";
    ds_cfg.path = ndjson_path();
    ds_cfg.img_size = 640;
    ds_cfg.cache_size = 32;
    ds_cfg.download_images = true;

    auto ds_reg = registry::DatasetRegistry::create(ds_cfg);
    if (!ds_reg.ok()) {
        print(MES::_err, "[te-diff] 注册表数据集创建失败: {}", ds_reg.message());
        DEBUG_ASSERT_TRUE(ds_reg.ok());
        return;
    }

    const std::string coco_path = dataset_root() + "/annotations/instances.json";
    data::DetectDataset ds(coco_path, dataset_root() + "/images",
                           static_cast<size_t>(ds_cfg.img_size),
                           static_cast<size_t>(ds_cfg.cache_size));
    DEBUG_EXPECT_GT(ds.size(), static_cast<size_t>(0));

    const auto train_idx = ds.indices_by_split("train");
    const auto val_idx = ds.indices_by_split("val");
    print(MES::_inf, "[te-diff] 原生划分：size={} train={} val={} nc={}",
          ds.size(), train_idx.size(), val_idx.size(), ds.num_classes());
    DEBUG_EXPECT_EQ(ds.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(train_idx.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(val_idx.size(), static_cast<size_t>(2));

    // 数据就绪断言（防占位噪声图）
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
        size_t n_exists = 0;
        for (const auto& fn : file_names) {
            if (std::filesystem::exists(ds.images_dir() / fn)) ++n_exists;
        }
        print(MES::_inf, "[te-diff] 数据就绪：exists {}/{}", n_exists, file_names.size());
        DEBUG_EXPECT_EQ(n_exists, static_cast<size_t>(4));
    }

    // ── 2) Phase1 训练臂（lr0005_w3 单臂 + save_every=5）──
    ArmRun ar = run_arm(&ds);
    DEBUG_ASSERT_TRUE(ar.ok);
    if (!ar.ok) return;

    // 结构断言
    DEBUG_EXPECT_GT(ar.losses.size(), static_cast<size_t>(0));
    for (float v : ar.losses) DEBUG_EXPECT_TRUE(std::isfinite(v));
    DEBUG_EXPECT_TRUE(std::isfinite(ar.final_loss));
    DEBUG_EXPECT_EQ(ar.val_losses.size(), static_cast<size_t>(kValPoints));
    for (size_t j = 0; j < ar.val_epochs.size(); ++j) {
        DEBUG_EXPECT_EQ(ar.val_epochs[j], static_cast<int>((j + 1) * kValInterval));
    }
    // val_loss 对拍窗口（2026-10-18 第四轮更新：evaluate_loss/run_inference_vis_ 切
    // eval 口径——eval_training_guard 整表 set_training(false)、用 running 统计，
    // 与生产推理同口径）。同 seed 同条件单机前后对照：
    //   改前（BN training 态 + batch=1 统计，含 10-05→今存量漂移：窗口在改前就已红，
    //         e15=22.1218 / e25=24.6481）；
    //   改后（eval 口径 + running 暖机：momentum=0.1 洗初值需数十轮 ⇒ 早期 e5~e20
    //         反而偏高，曲线由「起伏 26→21」变为「e15 峰后单调降至 ~22.7」）
    //         e15=26.2138 / e25=24.8924，窗口 = 实测 ±0.9 轨迹合理性护栏。
    // 若需严格跨进程逐位对拍，应以 collapse 探针（同守卫口径）重采新基线。
    DEBUG_EXPECT_GT(ar.val_e15, 25.3f);
    DEBUG_EXPECT_LT(ar.val_e15, 27.1f);
    DEBUG_EXPECT_GT(ar.val_e25, 24.0f);
    DEBUG_EXPECT_LT(ar.val_e25, 25.8f);
    // 每 val 点拼图存在（证明 run_inference_vis_ 生产路径跑过，[VAL-VIS] 行入 console）
    int png_ok = 0;
    for (int ep = kValInterval; ep <= kEpochs; ep += kValInterval) {
        const std::string base = out_root() + "/val_epoch_" + std::to_string(ep);
        if (std::filesystem::exists(base + ".png")) ++png_ok;
        DEBUG_EXPECT_TRUE(std::filesystem::exists(base + ".png"));
    }
    DEBUG_EXPECT_EQ(png_ok, kValPoints);
    // ckpt 保留断言
    for (int e : kKeepCkpts) {
        const auto p = std::filesystem::path(ckpt_root()) /
                       ("epoch_" + std::to_string(e) + ".json");
        DEBUG_EXPECT_TRUE(std::filesystem::exists(p));
        print(MES::_inf, "[te-diff] ckpt 存在: {} ({} bytes)", p.string(),
              std::filesystem::file_size(p));
    }

    // ── 3) Phase2 探针：resolved config（与训练 DAG 同构的关键）──
    auto cfg_r = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    DEBUG_ASSERT_TRUE(cfg_r.ok());
    if (!cfg_r.ok()) return;
    const NetworkConfig resolved = resolve_config(cfg_r.value(), ds.num_classes());
    const DetectMeta meta = detect_meta_of(resolved);
    DEBUG_EXPECT_TRUE(meta.found);
    DEBUG_EXPECT_EQ(meta.num_classes, ds.num_classes());
    print(MES::_inf, "[te-diff] 探针 meta: nc={} reg_max={} block_order={}",
          meta.num_classes, meta.reg_max, meta.block_order);

    for (int e : kKeepCkpts) {
        const auto ckpt = (std::filesystem::path(ckpt_root()) /
                           ("epoch_" + std::to_string(e) + ".json")).string();

        // 建探针 DAG（同 build 函数 ⇒ 与训练 DAG 同构）+ 按位回填权重
        auto dag_r = AI::neural_network::runtime::DAGBuilder::build(resolved);
        DEBUG_ASSERT_TRUE(dag_r.ok());
        if (!dag_r.ok()) return;
        auto dag = std::move(dag_r.value());
        print(MES::_inf, "[te-diff] ckpt=e{} DAG: ops={} names_back={}",
              e, dag->operators.size(), dag->operator_names.back());
        auto load_r = CheckpointIO::load_into(ckpt, dag->operators);
        DEBUG_ASSERT_TRUE(load_r.ok());
        if (!load_r.ok()) {
            print(MES::_err, "[te-diff] load_into 失败: {}", load_r.message());
            return;
        }

        // train 图：完整双前向 + 双解码（核心对照）
        for (size_t idx : train_idx) {
            probe_one(*dag, resolved, meta, ds, idx, e, "train");
        }
        // val 图：F1 + 评估解码（与同 run [VAL-VIS] 行交叉对照，训练侧同样打）
        for (size_t idx : val_idx) {
            probe_one(*dag, resolved, meta, ds, idx, e, "val");
        }
    }

    print(MES::_inf,
          "[te-diff] ==================== 探针结束（判据行 VERDICT_F1/G2/G3 见上） ====================");
}

} // namespace

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
