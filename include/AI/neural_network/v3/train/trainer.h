// trainer.h - T3 生产训练器：把 TrainSession（T1）与 LossBridge（T2）编排成 epoch/batch 循环
//
// 定位：v3 训练侧唯一的训练循环入口。输入是配置驱动的 NetworkConfig + 数据集 + 训练配置，
// 内部按「配置 → IR → train 计划 → 执行体 + 损失桥」的单一管线装配，不新造损失、不新造
// 分配器、不复制 v1 的训练代码：
//   NetworkConfig
//     → frontend::lower_json_config（复用 v1 JSON 语法解析，产出规范化 IR）
//     → 训练器声明 det 任务 head spec（num_classes / reg_max / strides / branch_depth）
//     → ir::apply_task_head_specs（把布局写进 detect_head 节点参数）
//     → train::compile_train（train 变体计划：损失节点 + 反向序 + 梯度槽）
//     → run::TrainSession（前向/反向调度）+ train::LossBridge（v1 Yolov8Loss 单段逐样本）
//
// 单次前向节拍（R1 2026-12-12 返工，取代此前的 A/B/C 两遍三段）：
//   每样本：session.forward(inputs) → bridge.step_sample(pred, target)（一次 assign +
//           loss + dPred）→ session.inject_dpred(det_value, dpred) → session.backward()
//           → 参数梯度在 Parameter::grad 里原地累积（GradPolicy::accumulate）
//   批末：Optimizer::step（含梯度裁剪）→ Optimizer::zero_grad
// 之所以能只前向一次：损失桥改用 denom_scope=sample，没有「要等整批分子汇总」的批分母，
// 故 pass1 那一轮不再存在（历史形态与取代理由见 loss_bridge.h 与手册 §12/§13）。
//
// 参数梯度为何不再需要本类的第三份副本：TrainSession 有梯度保留策略（GradPolicy）。
// 缺省 clear 保持既有单步语义；本类显式用 accumulate，算子 backward 的
// add_grad_inplace 在跨样本之间原地累加，批末直接交优化器。此前是「每次 forward
// 清零参数梯度 + 本类另存 param_grad_acc_ 全参数副本（约 12.6MB）+ 三处搬运/清零」，
// 该副本与搬运代码已删除。
//
// 训练态口径（F1/F2，必读）：
// - train 计划自身带训练态语义：compile_train 派生完计划后对全部前向算子
//   set_training(true)（compile 只对 infer 变体置 false。与「infer plan ⇒ eval」对称）。
//   故本类不需要在构造/训练入口再切一次，也不会污染任何 infer 计划（算子实例按计划私有）。
// - 验证期 evaluate_val 进入时把计划前向算子置 eval（BN 用 running 统计、不更新），
//   退出时 RAII 恢复训练态；与 v1 dag_trainer.cpp:3117-3123 的 evaluate_loss 同口径。
// - 设计差异（不是缺陷）：v3 训练是逐样本前向，batch_norm 的 batch 统计只有 1 个样本；
//   v1 训练是整批一次前向、批维统计。用户 2026-12-12 裁定 v3 不做批量栈化，允许贴合
//   自身结构完成训练变体，门看训练效果（loss 下降 + BN running 统计确实更新），
//   不比 BN 统计数值。
// - 参数梯度的位级对拍口径（B1 之外的 F5）：v1 det 是整批一次反向（批维归约在核内，
//   dag_trainer.cpp:2474-2477），v3 是逐样本反向 + 顺序累加。实测结论（R1 2026-12-12，
//   替换此前「nb=1 要求 memcmp 为 0」的旧表述）：nb=1 两侧也不是位级相同——v1 走 DAG
//   路由整批一次反向、v3 走 plan 槽逐样本反向，两条驱动链的舍入不同，实测 472/3758 个
//   参数元素差 1~2 ULP（max_abs=5.96e-08）。故 nb=1 与 nb>1 都只登记实测 max_abs，
//   不设位级门；真正钉住的是「同 seed 同配置两个 v3 实例逐位相同」与「初始化逐位相同」。
//
// 学习率重标定（方案 1 的必付代价，R1 2026-12-12）：
// 损失桥的 sample 口径没有批分母，dPred 不再乘 1/nb ⇒ 一个批的参数梯度是各样本之和
// 而不是批均值，量级约为批均值 × nb。同一 lr 在 nb=1 与 nb=16 上不可能同效，故本文件
// 导出按实测标定的推荐起点 kSampleScopeLr，并提供 sample_scope_train_config()
// 让上层「不显式配置学习率时」有确定的默认来源。
// 本类不擅自缩放调用方给的 lr：配置里写什么就用什么，标定依据见手册 §13.3 的试错表。
//
// 与 v1 的口径对照（同构，不复用代码）：
//   epoch 循环      v1 dag_trainer.cpp:2095 for (int epoch...) 起；本类 train_epoch(epoch)
//   LR 推进         v1 dag_trainer.cpp:2106 lr_scheduler.step(optimizer, epoch)（epoch 起点）
//   优化器更新      v1 dag_trainer.cpp:2574-2587 step() 后 zero_grad()（每批一次）
//   梯度裁剪        v1 dag_trainer.cpp:649 ocfg.max_grad_norm = cfg.max_grad_norm，裁剪在
//                   Optimizer::step 首部（compute_clip_scale_，含 NaN/inf 置零），本类同样
//                   只把阈值交给优化器，不做第二处裁剪
//   权重初始化      v1 dag_trainer.cpp:622 std::mt19937(seed) 逐算子 init_params
//   批次顺序        v1 DataLoader(batch_size, shuffle=true, seed) 用 mt19937(seed)+std::shuffle
//                   洗索引，再按 batch_size 顺序切块（末批不足整批保留）；本类逐语句同法，
//                   但逐批流式取样本（v1 一次性物化全部批次），顺序完全一致
//   验证            v1 dag_trainer.cpp:3117 Yolov8Loss::set_eval_mode(true) → 逐样本前向 +
//                   compute → 样本均值 → set_eval_mode(false)，不 backward、不更新参数
//
// 检查点能力边界（如实声明，不做假支持；本谱系实测结论）：
//   - 保存：参数张量 + 已完成 epoch 数 + 优化器步数 + 学习率 + 优化器种类，并记录两个
//     标志位：保存时优化器是否带状态、检查点是否缺损失分配器状态。
//   - 载入（参数级）：参数张量、完成轮次、优化器步数、学习率都能位精确恢复（有实测对拍）。
//   - 位精确续训：不支持，且给确定性错误码 V3TR1025。缺失的有状态部分有两类：
//     ① v1 Yolov8Loss 的 CQGLW-TAA 分配器状态机（ema / last_neg_max / q_ema / q_align）
//        跨批持续，恢复参数后从下一轮继续训练会走另一条分配路径，损失序列与直跑不同；
//     ② 有状态优化器（kind 非 SGD 或 SGD 动量 > 0）的动量缓冲 / 一阶二阶矩 / 时间步。
//     v1 的 Yolov8Loss 与 training::Optimizer 都没有这两组状态的序列化接口，故本类不假装
//     支持：load_checkpoint(path, exact_resume=true) 在全量校验通过后、应用参数之前拒绝。
//     从参数继续训练（finetune 语义）是允许的，只是不保证与直跑逐位一致。
//
// 错误码（确定性前缀 V3TR，全部走 mylib::result，构造与执行均不抛异常）：
//   本段为摘要，只声明前缀约定与码值归属，不逐条复制触发条件。权威错误码表（码 | 触发）
//   见开发手册 docs/开发手册/ai/neural_network/v3/train.md 第 13.7 节；逐条判据以该表与
//   src/AI/neural_network/v3/train/trainer.cpp 的 fail 调用为准，两处任一变更都要同轮
//   对齐。码值常量见下方 kErrTrainerConfig 至 kErrTrainerSample 一组定义。
//
// 命名与依赖注意：本文件位于 v3::train 命名空间，v3 下同名子命名空间（v3::data、v3::loss、
// v3::compile）会遮蔽 neural_network 级的同名命名空间，故实现里对 v1 的 data/loss 一律写
// 全限定名。

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/data/dataset.h"
// 训练配置用 v3 自有的 train::TrainOptions（见 v3/train/train_plan.h）。下面两个是执行体
// 直接消费的 v1 组件接口（优化器与调度器），不是配置结构，故仍按需包含；v1 训练器头
// （其 TrainConfig 结构）不再被本类依赖，包含序契约也随之消失。
#include "AI/neural_network/training/grad_scaler.h"
#include "AI/neural_network/training/lr_scheduler.h"
#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/loss_bridge.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "mylib/result.hpp"

// ONNX 导出选项/报告只做声明，避免本头把前端 ONNX 导出面（export_ir.h）拖进
// 生产调用方的包含树；定义在 src 侧的 trainer.cpp 引入。
namespace AI::neural_network::v3::frontend {
struct OnnxExportOptions;
struct OnnxExportReport;
}  // namespace AI::neural_network::v3::frontend

// T13：整 run 精度 scope（定义在 compute_context.h；Trainer 析构由 trainer.cpp 定义，
// 只要析构在完整类型可见处即可持有 unique_ptr<precision_scope>）。
namespace AI::neural_network::compute {
class precision_scope;
}  // namespace AI::neural_network::compute

namespace AI::neural_network::data {
class DswyDataset;
}

namespace AI::neural_network::v3::train {

// 错误码常量（码 | 触发的权威表见开发手册 docs/开发手册/ai/neural_network/v3/train.md
// 第 13.7 节；message 里以字符串前缀形式出现）
inline constexpr const char* kErrTrainerConfig = "V3TR1019";
inline constexpr const char* kErrTrainerGraph = "V3TR1020";
inline constexpr const char* kErrTrainerPlan = "V3TR1021";
inline constexpr const char* kErrTrainerRuntime = "V3TR1022";
inline constexpr const char* kErrTrainerStep = "V3TR1023";
inline constexpr const char* kErrTrainerOptimize = "V3TR1024";
inline constexpr const char* kErrTrainerCheckpoint = "V3TR1025";
inline constexpr const char* kErrTrainerSample = "V3TR1026";
inline constexpr const char* kErrTrainerExport = "V3TR1027";

// sample 口径的推荐学习率（实测标定，依据见手册 §13.3 的 lr 试错表）：
// v1 的 batch 均值梯度在 v3 变成批内求和，故同一 lr 的等效步长放大约 nb 倍。
// 标定实验（真实 det 数据集 2 类 / 2721 张 jpg，96 样本 × 6 epoch，SGD momentum=0、
// max_grad_norm=10，batch ∈ {1,4,16} × lr ∈ {0.2,0.1,0.05,0.02,0.01,0.005}）：
//   lr=0.2  三档全部震荡（batch=16 首轮 204.37）⇒ 排除；
//   lr=0.1  batch=1/4 非单调（batch=1 第 4 轮回升到 18.15，batch=4 第 4 轮回升到 14.23）
//           ⇒ 不留作默认；
//   lr=0.05 收敛最快但三档都有回升点（batch=16 第 5 轮 17.4707 略回升到 17.5018）；
//   lr=0.01 三档全部逐轮下降（候选里唯一三档全单调的一档：22.357→11.869、24.008→15.769、
//           25.837→21.716），但收敛明显更慢；
//   lr=0.02 收敛更快，回升幅度远小于 0.05 / 0.1 / 0.2：三档里只有 batch=4 在第 3 轮
//           12.4166 之后回升到第 4 轮 12.5372（+0.97%），batch=1（21.485→12.135）与
//           batch=16（25.508→20.689）逐轮下降；末值 batch=1/4 只比 0.05 差 3% 量级以内
//           ⇒ 作默认。
// 该常量不改任何调用方的配置：cfg.learning_rate 写什么就用什么，它只作为默认起点来源。
inline constexpr float kSampleScopeLr = 2.0e-2f;

// 「不显式配置学习率」时的训练配置默认起点：TrainOptions 其余字段取自身缺省（与 v1
// TrainConfig 同值），只把 lr 换成 sample 口径标定值。上层要默认值时应取本函数，
// 不要自己复制一个魔数。
inline TrainOptions sample_scope_train_config() {
    TrainOptions cfg;
    cfg.lr = kSampleScopeLr;
    return cfg;
}

// ─── 训练/验证日志显示辅助（T5：YOLOv8 风格行日志）────────────────────────────
// 只做显示：不参与训练数值。拆成纯函数是为了让测试可直接钉住解析/格式化口径，
// 不必依赖控制台颜色或终端换行刷新（本库 print 是行日志，非 tqdm live 更新）。
// 约定：缺失数据一律显示 ?（不编造数值）；所有行都应由 trainer.cpp 走 MES::print 输出。
namespace trainlog {

// 从 v1 Yolov8Loss::format_loss_batch() 的文本（"loss X (box=... cls=... dfl=...)"）
// 只读解析三个分项。缺键/值无法解析时 parsed=false，调用方退化显示 ?。
struct LossBreakdown {
    bool parsed = false;
    float box = 0.0f;
    float cls = 0.0f;
    float dfl = 0.0f;
};
LossBreakdown parse_loss_window(const std::string& text);

// 进度条（例如 done=32,total=57,width=10 ⇒ "#####-----"）；total==0 返回全 '-'。
std::string progress_bar(std::size_t done, std::size_t total, int width = 10);

// MM:SS 时长文本；负数/非有限按 0 处理（确定性，不抛异常）。
std::string format_duration(double seconds);

// 每 epoch 开头打印的固定列头（与 YOLOv8 Python 训练输出形制接近，非照搬）。
std::string format_epoch_header();

// 单条训练批输出行的全部字段（值全部来自真实读数；has_loss=false 时显示 ?）。
struct BatchLine {
    int epoch = 0;                  // 1-based
    int epochs = 0;
    std::string gpu_mem = "---";    // 例如 "13.7G"；CPU/不可用统一 "---"（不编造）
    bool has_loss = false;          // 损失分项是否可用
    float box = 0.0f;               // 本轮运行均值（按样本数加权）
    float cls = 0.0f;
    float dfl = 0.0f;
    std::size_t instances = 0;      // 当前批 GT 框数
    int img_size = 0;
    std::size_t done = 0;           // 已完成批数（1-based 计数的当前批）
    std::size_t total = 0;          // 本 epoch 总批数
    double elapsed_seconds = 0.0;   // epoch 起点到打印时刻
};
std::string format_batch_line(const BatchLine& line);

}  // namespace trainlog

// 训练器选项（训练配置 + 数据划分 / 画布）。训练配置是 v3 自有的
// train::TrainOptions：epoch / batch / seed / 学习率调度 / 梯度裁剪 / 日志与落盘间隔 /
// 验证开关都在那里定义，本结构只补训练器自己的数据面选项，不再借 v1 结构。
struct TrainerOptions {
    TrainOptions train;
    // 训练与验证的划分名（Dataset::indices_by_split 的统一接口；空串 = 不用划分）
    std::string train_split = "train";
    std::string val_split = "val";
    // 取样上限（0 = 该划分全量）。用于冒烟运行与取证，不改变批次划分语义
    std::size_t max_train_samples = 0;
    std::size_t max_val_samples = 0;
    // 训练画布边长（0 = 取 NetworkConfig.dataset.img_size；两者都非正 ⇒ V3TR1019）
    int img_size = 0;
    // 是否按 v1 DataLoader 口径洗牌（mt19937(seed) + std::shuffle）
    bool shuffle = true;
    // GPU 诊断产物路径（T8 一期；空 = 不写）。与训练 profile 的 schema 不共用文件：
    // 逐节点前后向的实际后端 + 回退原因 + 设备/传输计数，写成一个独立 CSV。
    std::string gpu_diag_csv;
};

// 单 epoch 读数
struct EpochStats {
    int epoch = 0;
    float train_loss = 0.0f;       // 样本均值（与 v1 avg_loss 同口径：Σ 样本损失 / 样本数）
    std::size_t train_samples = 0;
    std::size_t batches = 0;
    float val_loss = 0.0f;         // 样本均值（v1 evaluate_loss 同口径）
    bool has_val = false;          // 本轮是否真的执行了验证且取得有效样本
    std::size_t val_samples = 0;
    // 本轮是否具备可验证的数据（val 划分非空且验证未被关闭）。它是「验证启用」与
    // 「本轮是否到期」的区分位：T5 起 Artifacts 只在 val_available && has_val 时用
    // val_loss 更新 best；验证启用但本轮未到期（has_val=false）时不得回退 train_loss，
    // val_available=false（无 val 划分或验证关闭）时才保留既有 train_loss 回退。
    bool val_available = false;
    float lr = 0.0f;               // 本 epoch 生效的学习率（调度器在 epoch 起点写入）
    double seconds = 0.0;
    // 逐批样本均值损失（顺序 = 批次序；同 seed 两次运行应逐位相同）
    std::vector<float> batch_losses;
    // A2：优化器 NaN 防御前的显式非有限梯度计数（每个参数梯度逐元素统计）。
    // 它让我们不依赖「loss 数值看着正常」来断言无 NaN，而是有独立可打印的硬证据。
    std::uint64_t nan_grad_count = 0;      // 本 epoch 累计的非有限梯度元素数
    std::size_t nan_batches = 0;           // 本 epoch 有多少个批次的梯度含非有限元素
    // kpt 指标（仅 pose 训练有效；det-only 训练恒 0）：本轮未加权 kpt.pose / kpt.vis
    // 的样本均值，以及本轮累计参与关键点损失的正 anchor 数（v3/loss 的 positives）。
    float kpt_pose_loss = 0.0f;
    float kpt_vis_loss = 0.0f;
    std::uint64_t kpt_positive_anchors = 0;
};

// 单样本验证预览的原始数据（T2 落盘：validation 拼图与检测指标的共同数据源）。
// 三个张量逐样本对齐：input 是 eval 态前向所用的画布输入、target 是该样本标注
// （{N,5}，cls + 画布系归一化 ltrb）、det_raw 是检测头原始输出（未解码）。
// 解码（v3 公共合并适配 + det NMS）放在产物落盘侧，本类不引入解码依赖。
struct ValPreviewItem {
    Tensor input;
    Tensor target;
    Tensor det_raw;
};

// 检查点信息（保存与载入共用）
struct CheckpointInfo {
    bool stateful_optimizer = false;  // 保存时优化器是否带状态（true ⇒ 拒绝续训）
    // 该检查点能否支持位精确续训。当前恒为 false：参数/步数/学习率可位精确恢复，
    // 但 v1 Yolov8Loss 的 CQGLW-TAA 分配器状态机（ema / last_neg_max / q_ema / q_align）
    // 与有状态优化器的动量/矩/时间步都没有序列化接口（见 note）
    bool exact_resume = false;
    std::string note;                 // 不支持位精确续训的具体缺失项
    std::string optimizer;            // 保存时的优化器键（sgd / adam / adamw）
    std::uint64_t steps = 0;
    int completed_epochs = 0;
    float lr = 0.0f;
    std::size_t parameters = 0;
    std::uint64_t parameter_elements = 0;
};

// ─── T4 批次预览触发门（关态零开销的可测载体）────────────────────────────────
// 每批调用一次 tick()：关态（enabled=false 或 every<=0）恒返回 false 且不推进游标，
// 批循环侧因此只读两个配置字段即短路（无拷贝、无绘制、无窗口调用）；开态按游标对
// every 取模降频——every=1 每批触发（v1 缺省逐批语义），every=3 在第 0/3/6... 批触发，
// 即每 3 批一次。游标跨 epoch 连续推进（预览是全局节拍，不按轮重置）。
struct BatchPreviewGate {
    bool enabled = false;
    int every = 1;
    std::uint64_t cursor = 0;

    bool tick() {
        if (!enabled || every <= 0) return false;
        const bool fire = (cursor % static_cast<std::uint64_t>(every)) == 0;
        ++cursor;
        return fire;
    }
};

class Trainer {
public:
    // net 只在构造期借用（失败信息里的诊断用）；训练期全部从计划读参数
    // ds 为训练集；验证集缺省为空（此时跳过 val_loss）
    Trainer(const NetworkConfig& net, ::AI::neural_network::data::Dataset& ds, const TrainerOptions& opts);
    Trainer(const NetworkConfig& net, ::AI::neural_network::data::Dataset& train_ds,
            ::AI::neural_network::data::Dataset& val_ds, const TrainerOptions& opts);
    // 便捷构造：训练配置用 v3 自有的 train::TrainOptions
    static mylib::result<std::unique_ptr<Trainer>> create(
        const NetworkConfig& net, ::AI::neural_network::data::Dataset& ds,
        const TrainOptions& train, const TrainerOptions& opts = TrainerOptions());

    // 析构（T4 修复轮）：USE_OPENCV 下销毁本训练器开出的 HighGUI 预览窗口
    // （cv::destroyAllWindows），把窗口生命周期在训练器析构时收口、即进程退出段
    // 之前。否则「训练样本」窗口留到进程退出，退出期 HighGUI onexit 清理
    // （execute_onexit_table 调用栈上的 cvDestroyAllWindows）派发窗口消息时，
    // 消息回调链中的第三方消息钩子模块抛出的异常会逃出窗口回调，进程以
    // 0xC0000409 失败（带预览完整训练 A/B 复现）。析构覆盖正常收尾与训练失败/
    // 提前返回等全部路径（调用方以 unique_ptr 持有本对象）。
    ~Trainer();

    Trainer(const Trainer&) = delete;
    Trainer& operator=(const Trainer&) = delete;

    bool valid() const noexcept { return error_.empty(); }
    const std::string& error() const noexcept { return error_; }
    // 失败时的确定性错误码前缀（valid() 为真时为空）
    const std::string& error_code() const noexcept { return code_; }

    // 单 epoch 入口：跑完第 epoch 轮的 train（含 val 评估），返回该轮读数。
    // epoch 只用于学习率调度与日志（与 v1 的 epoch 序号同义）。
    mylib::result<EpochStats> train_epoch(int epoch);

    // 跑完剩余轮次（从已完成轮次起），逐轮读数进 history()
    mylib::result<std::vector<EpochStats>> fit();

    // 取第 epoch 轮的验证预览数据（T2 落盘：validation/epoch_N 拼图与检测指标的数据源）。
    // 取样口径与 v1 dag_trainer.cpp:2665-2674 一致：val 划分非空取 val，空则回退训练集
    // 索引池，mt19937(seed+epoch) 洗牌后截断到 max_samples（0 = 不截断）。逐样本在
    // eval 态前向（EvalModeGuard：BN 用 running 统计、不更新，退出恢复训练态），
    // 单样本读取或前向失败跳过（与 evaluate_val 同）。无可用样本返回空表（不报错）。
    mylib::result<std::vector<ValPreviewItem>> collect_val_preview(int epoch,
                                                                   std::size_t max_samples);

    // ─── 检查点 ───
    mylib::result<void> save_checkpoint(const std::filesystem::path& path) const;
    // 载入检查点（参数级恢复：参数张量 / 完成轮次 / 优化器步数 / 学习率）。
    // exact_resume=false（缺省）：恢复并返回读数，info.exact_resume 恒为 false 且 note
    //   说明缺失的有状态部分 —— 从参数继续训练是允许的，但不是位精确续训。
    // exact_resume=true：要求位精确续训 ⇒ 因损失分配器状态机与优化器状态均未序列化而
    //   确定性拒绝（V3TR1025）；拒绝发生在全量校验之后、应用任何参数之前。
    mylib::result<CheckpointInfo> load_checkpoint(const std::filesystem::path& path,
                                                 bool exact_resume = false);

    // ─── ONNX 产物导出（T5-B：model 交付路径的 v3 训练产物出口）───
    // 把当前参数（训练后权重）+ 本类构造期的同一份结构 IR 导出为标准 ONNX。
    // 结构 IR 在装配期已含 det 任务 head spec 与图输入形状 {1,3,img,img}；权重取训练
    // 计划的算子表（只导前向节点，损失节点不在产物图里）。
    // opts.input_dims / rule_set_version / bitmap_* 由调用方按编译结果填，本类不编造；
    // 导出失败保留底层 V3C* 消息并加 V3TR1027 前缀。产物不含 _config.json（v3 弃用）。
    mylib::result<void> save_onnx(const std::filesystem::path& path,
                                  const frontend::OnnxExportOptions& opts,
                                  frontend::OnnxExportReport* report = nullptr) const;

    // ─── 读数与只读视图 ───
    const std::vector<EpochStats>& history() const noexcept { return history_; }
    int completed_epochs() const noexcept { return completed_epochs_; }
    std::uint64_t steps() const noexcept { return steps_; }
    float current_lr() const noexcept { return optimizer_ ? optimizer_->learning_rate() : 0.0f; }
    int num_classes() const noexcept { return num_classes_; }
    int img_size() const noexcept { return img_size_; }
    int reg_max() const noexcept { return reg_max_; }
    const std::vector<int>& strides() const noexcept { return strides_; }
    const std::vector<std::string>& class_names() const noexcept { return class_names_; }
    // det 输出 value 名（与计划的损失节点同源）
    const std::string& det_value() const noexcept { return det_value_; }
    // 是否为带关键点任务的 pose 训练（det+kpt 双任务）
    bool has_kpt() const noexcept { return has_kpt_; }
    // kpt 输出 value 名（无 kpt 任务时为空）
    const std::string& kpt_value() const noexcept { return kpt_value_; }
    // kpt 布局只读视图（通道数 / 正 anchor 总数 / 类别通道布局）
    int kpt_channels() const noexcept { return kpt_channels_; }
    std::size_t kpt_anchors() const noexcept { return kpt_anchors_; }
    const std::vector<std::int64_t>& kpt_class_kpt_offset() const noexcept {
        return kpt_spec_.class_kpt_offset;
    }
    const std::vector<std::int64_t>& kpt_class_kpt_channels() const noexcept {
        return kpt_spec_.class_kpt_channels;
    }
    // 训练/验证批次索引计划（批次序与每批样本下标；取证用）
    const std::vector<std::vector<std::size_t>>& train_batches() const noexcept {
        return train_batches_;
    }
    const std::vector<std::size_t>& val_indices() const noexcept { return val_indices_; }
    // 计划与执行体只读借用（诊断/测试用）
    const TrainPlan* plan() const noexcept { return plan_.get(); }
    const run::TrainSession* session() const noexcept { return session_.get(); }
    const LossBridge* bridge() const noexcept { return bridge_.get(); }
    // 设备与逐节点路由计数（T8 一期；CPU 设备下 device_ready=false 且计数恒 0）
    const run::TrainGpuStats& gpu_stats() const noexcept;
    compute::compute_device device() const noexcept { return cfg_.device; }
    std::size_t parameter_count() const noexcept { return params_.size(); }
    std::uint64_t parameter_elements() const noexcept { return param_elements_; }
    // 参数快照（名字 + 逐元素值；同 seed 两次运行应逐位相同）
    std::vector<std::pair<std::string, std::vector<float>>> parameter_snapshot() const;
    // T4 批次预览：实际触发绘制的次数（关态恒 0；触发即计数，窗口绘制失败不回滚）。
    // 用例据此断言关态零调用与 visualize_every 降频语义。
    std::uint64_t preview_fire_count() const noexcept { return preview_fire_count_; }
    // T4B 批次预览：实际送入绘制层的 GT 预览关键点总数（关态、纯 det 非 Dswy 数据集
    // 恒 0；用于验证关键点数据是否真的从数据集进入预览）。
    std::uint64_t preview_keypoint_count() const noexcept { return preview_keypoint_count_; }
    // T13 混合精度状态（诊断/验收用）：autocast 是否实际生效（仅 GPU/DX12 + 显式开启）、
    // 动态 scaler 是否启用、当前缩放倍率 S、累计丢步数（非有限梯度跳过的优化器步）。
    bool autocast_active() const noexcept { return fp16_active_; }
    bool loss_scale_enabled() const noexcept { return grad_scaler_.enabled(); }
    float loss_scale() const noexcept { return grad_scaler_.scale(); }
    std::uint64_t skipped_steps() const noexcept { return skipped_steps_; }

private:
    void init(const NetworkConfig& net);
    void fail(const char* code, const std::string& what);
    bool optimizer_stateful() const noexcept;
    // 按网格列出的数据下标（v1 DataLoader 同法洗牌 + 顺序切块）
    mylib::result<void> build_batches(const std::vector<std::size_t>& indices,
                                      std::size_t batch_size,
                                      std::vector<std::vector<std::size_t>>& out) const;
    // 逐样本前向并返回 det 输出（尺寸校验在调用处）
    mylib::result<Tensor> forward_det(const Tensor& input);
    // 逐样本前向：按计划输出表取 det 与（pose 时）kpt 输出
    mylib::result<void> forward_outputs(const Tensor& input, Tensor& det,
                                        Tensor& kpt);
    // 由样本 + 数据集关键点元数据构造 kpt 目标（anchor 布局，letterbox 像素 + vis 0/1）。
    // ds 为空用训练集元数据；独立验证集传自身 DswyDataset（元数据按 vds 取，不串用训练集）。
    mylib::result<loss::KptTarget> build_kpt_target(
        const Tensor& target, std::size_t index,
        const ::AI::neural_network::data::DswyDataset* ds = nullptr) const;
    // kpt 损失一步：pose 预测 [1,kc,A] → 类条件 kpt 损失 + 对输出 value 的梯度
    // （anchor-major → value 布局 [kc,A]）；parts 返回未加权 kpt.pose / kpt.vis。
    mylib::result<float> kpt_loss_step(const Tensor& pose_pred, const Tensor& target,
                                       std::size_t index, std::vector<float>& dpred,
                                       float& pose_part, float& vis_part,
                                       std::uint64_t& positives,
                                       const ::AI::neural_network::data::DswyDataset* ds = nullptr) const;
    // T4 批次预览：当前批次图像网格 + 按类别着色的 GT 框 + GT 关键点（v1 dag_trainer
    // 同款窗口「训练样本」）。sample_indices 为本批样本的数据集下标，与 inputs/targets
    // 逐样本对齐；关键点仅在本批触发时从 DswyDataset 元数据换算（非 Dswy 数据集无）。
    // 输入全部来自 CPU 侧批数据，实现内无 download/同步等 GPU readback 调用。
    void show_batch_preview(const std::vector<Tensor>& inputs,
                            const std::vector<Tensor>& targets,
                            const std::vector<std::size_t>& sample_indices,
                            int epoch, std::size_t batch_no);
    // 批内取出一个样本（画布校验）
    mylib::result<::AI::neural_network::data::Sample> fetch(::AI::neural_network::data::Dataset& ds,
                                                                   std::size_t index) const;
    // 验证集损失（v1 evaluate_loss 同口径）
    mylib::result<std::pair<float, std::size_t>> evaluate_val();

    ::AI::neural_network::data::Dataset* train_ds_ = nullptr;
    ::AI::neural_network::data::Dataset* val_ds_ = nullptr;
    TrainOptions cfg_;  // = opts_.train 的副本（循环内高频读，免逐次间接）
    TrainerOptions opts_;

    std::unique_ptr<TrainPlan> plan_;
    std::unique_ptr<run::TrainSession> session_;
    std::unique_ptr<LossBridge> bridge_;
    // 装配期同一份结构 IR（含 det head spec 与输入形状）：ONNX 产物导出的结构来源。
    // 训练期只读，执行体不消费它（执行体只消费计划）。
    Ir export_ir_;
    std::unique_ptr<training::Optimizer> optimizer_;
    std::unique_ptr<training::LRScheduler> scheduler_;
    std::vector<Parameter*> params_;
    std::vector<std::string> param_names_;
    std::uint64_t param_elements_ = 0;

    int num_classes_ = 0;
    int reg_max_ = 0;
    int img_size_ = 0;
    std::vector<int> strides_;
    std::vector<std::string> class_names_;
    std::string det_value_;
    std::size_t det_output_index_ = 0;
    // ── pose 训练（det+kpt 双任务）状态 ──
    bool has_kpt_ = false;
    std::string kpt_value_;
    std::size_t kpt_output_index_ = 0;
    loss::LossSpec kpt_spec_;              // 计划 loss_kpt 节点规格（vis 概率口径）
    int kpt_channels_ = 0;
    int kpt_points_ = 0;
    int kpt_max_k_ = 0;
    std::vector<int> kpt_strides_;
    std::vector<int> kpt_scale_ws_;
    std::vector<int> kpt_scale_hs_;
    std::size_t kpt_anchors_ = 0;
    const ::AI::neural_network::data::DswyDataset* dswy_ = nullptr;
    std::string optimizer_key_ = "sgd";

    std::vector<std::vector<std::size_t>> train_batches_;
    std::vector<std::size_t> val_indices_;
    std::vector<EpochStats> history_;
    int completed_epochs_ = 0;
    std::uint64_t steps_ = 0;
    // T4 批次预览：触发门（构造期从 cfg_ 装载，批循环每批 tick 一次）与触发计数
    BatchPreviewGate preview_gate_;
    std::uint64_t preview_fire_count_ = 0;
    std::uint64_t preview_keypoint_count_ = 0;

    // ── T13 混合精度（路线 A）与动态 loss scale ──
    // 整 run 的精度 scope：init 中 session set_device（权重预热）之前建立，Trainer 析构
    // 由成员析构恢复进入前状态；因此 set_device 预热、前向、反向、sync_params_to_gpu
    // 与验证前向全部落在同一 precision_scope 内。fp32 缺省时不构造（零状态变化）。
    std::unique_ptr<compute::precision_scope> precision_scope_;
    // run 级路线钉住（T14 起默认路线 B：rhi::fp16_legacy_fp32=false，经审计的
    // `_fp16_native` 快路才被选中；env RHI_FP16_LEGACY_FP32=1 或
    // MYLIB_V3_FP16_NATIVE=0 ⇒ 回退 T13 路线 A，钉 legacy=true）。
    // 析构恢复进入前值，不改变 v1 与 v3 推理既有行为。
    bool saved_fp16_legacy_ = false;
    bool route_a_pinned_ = false;
    bool fp16_active_ = false;
    // scaler 实例随 Trainer（run 局部持有，纯 CPU 可测；配置/丢步语义见 grad_scaler.h）
    training::internal::GradScaler grad_scaler_;
    std::uint64_t skipped_steps_ = 0;

    std::string code_;
    std::string error_;
};

}  // namespace AI::neural_network::v3::train
