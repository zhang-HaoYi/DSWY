// loss.h - V3 多输出损失编排（T7）：det(cls/box/dfl) + kpt(类条件关键点 + vis)
//
// 方案 §6 T7 / 检查点决策：
// - **每任务 loss**：det → cls / box / dfl 三项；kpt → 类条件关键点损失（pose 项 +
//   vis 存在性项）。按任务声明的增益加权求和 ⇒ 单一标量；同时给出 dPerOutput
//   分路梯度（每个图输出 value 一份，形状与预测张量一致）供反向驱动回写。
// - **损失参数表驱动**：权重与类别布局全部来自 IR task 的 head_spec / 配置 params，
//   loss 代码里**没有**任何类别索引或草种数常量（改配置零代码）。
// - **类条件 mask**：作物类（无关键点通道）与「无关键点标注」的实例，其关键点项
//   不贡献 loss、梯度恒为 0（数值断言口径见 test_train_plan.cpp）；mask 形状由
//   loss_spec.kpt_mask_shape() 给出，与 T5 HeadLayout::loss_mask_shape 同源同形
//   （{nc, 3*maxK}），loss 消费端按同一布局 gather。
//
// 预测/目标张量布局（T7 合成链路口径，写进 train.md §3）：
//   det 预测：[A, nc + 4*reg_max]（前 nc 个通道 = cls logits；后 4*reg_max = 每边 DFL logits）
//   kpt 预测：[A, kpt_channels]（按类别通道起点 class_kpt_offset[c] gather，每点 (x, y, vis)；
//              稀疏槽位下每类只读自己的 3 通道起点；vis 是 logit（默认）或概率（kpt_vis_is_probability=true））
//   det 目标：obj[A] / cls[A*nc] one-hot / dist[A*4] (l,t,r,b) / dfl[A*4*reg_max] soft label
//   kpt 目标：has[A] / xy[A*2*max_k] / vis[A*max_k] ∈ {0,1}
//
// 数值口径：CPU 合成链路只验链路与可复现（方案 §3「不宣称精度」）；box 项用 DFL 期望值
// 上的平滑 L1（beta=1）作为 CIoU 的可微分替代，量产 CIoU 属精度调优，不在本轮范围。
//
// 错误码（确定性前缀 V3L，与 T1 IR 校验区分）：V3L2001 布局非法 / V3L2002 形状不符。

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::loss {

// ── 损失权重（缺省 = Python 侧 ultralytics 口径）─────────────────────────────
// 来源：E:\文档\work_space\python\除草机-框选-关键点模型 训练配置
//   box 7.5 / cls 0.5 / dfl 1.5 / pose 12.0 / kobj 1.0（对应本结构的 box/cls/dfl/pose/vis）
// 权重走配置 params（键见 apply_loss_params），代码只持有缺省值，不硬编码类别。
struct LossWeights {
    double cls = 0.5;
    double box = 7.5;
    double dfl = 1.5;
    double pose = 12.0;
    double vis = 1.0;
};

// ── 目标（判据来自 task 声明；本结构只是内存载体，不进 IR）──────────────────
struct DetTarget {
    int anchors = 0;
    int nc = 0;
    int reg_max = 16;
    std::vector<float> obj;   // [A]        1 = 正样本
    std::vector<float> cls;   // [A*nc]     目标类 one-hot（负样本全 0）
    std::vector<float> dist;  // [A*4]      (l,t,r,b) 目标距离
    std::vector<float> dfl;   // [A*4*reg_max] 每正样本每边一个软标签分布（和 = 1）
    bool ok() const noexcept;
};

struct KptTarget {
    int anchors = 0;
    int max_k = 0;
    std::vector<float> cls;  // [A]      实例类别索引（float 存整数；kpt 项按此做类条件 gather）
    std::vector<float> has;  // [A]      1 = 该实例带关键点标注（作物/未标注 = 0）
    std::vector<float> xy;   // [A*2*max_k]
    std::vector<float> vis;  // [A*max_k] ∈ {0,1}（Python 侧 vis 只用 0/1）
    bool ok() const noexcept;
};

// ── 损失规格（由 IR task 的 head spec / 配置派生，表驱动）────────────────────
struct LossSpec {
    std::string name;         // 任务名（= IR task.name，进 plan 参数）
    std::string det_output;   // det 预测 value 名（空 = 无 det 项）
    std::string kpt_output;   // kpt 预测 value 名（空 = 无 kpt 项）
    int nc = 0;
    int reg_max = 16;
    int max_k = 0;                                    // 最大关键点数（= loss_mask 宽度/3）
    std::vector<std::int64_t> class_kpt_offset;       // 每类 kpt 通道起点；-1 = 无（作物）
    std::vector<std::int64_t> class_kpt_channels;     // 每类 kpt 通道数；作物 = 0
    // kpt 预测的 vis 通道是否已经过 sigmoid（decode_folded=true 的 pose_head 输出即概率）。
    // 默认 false = 既有口径：预测第 3 通道是 vis logit，损失内 sigmoid 一次，梯度 (p-v)。
    // true = pose_head 概率口径：不得二次 sigmoid；损失值用 p 的 BCE（值域夹紧防 log(0)），
    // 梯度按 logit 空间给出 p-v（不再除以 p(1-p) 或乘 v(1-v)）。该梯度必须与 pose_head 的
    // kpt_vis_grad_logit_space 直通模式成对使用（apply_task_head_specs 注入），复合梯度恒
    // p-v（fp32/fp16 皆然，p=0/1 无 NaN、无溢出）。
    // 该标志进 plan params（loss_spec_to_params 仅在 true 时写入，保持无 kpt/无概率计划
    // hash 稳定；compile_train 依据 pose_head.decode_folded 图事实派生，Trainer 与
    // TrainRunner/直接消费 plan 的路径共用同一口径）。
    bool kpt_vis_is_probability = false;
    LossWeights weights;

    bool has_det() const noexcept { return !det_output.empty(); }
    bool has_kpt() const noexcept { return !kpt_output.empty(); }
    int det_channels() const noexcept { return nc + 4 * reg_max; }
    // raw 关键点通道跨度 = max(offset + channels)（物种去重语义 = HeadLayout::kpt_channels；
    // 多个类共享同一物种时通道重叠，不能对 class_kpt_channels 求和）
    int kpt_channels() const noexcept;
    // {nc, 3*max_k}：与 T5 HeadLayout::loss_mask_shape 同形（联调用例断言一致）
    std::vector<std::int64_t> kpt_mask_shape() const noexcept;
    // [nc * 3*max_k]：类 c 的第 j 个关键点三元组是否参与 loss（作物类全 0）
    std::vector<float> kpt_class_mask() const noexcept;
};

// 配置 params → LossSpec 的数值段（表驱动，缺键即缺省）：
//   "nc" / "reg_max" / "max_k" / "class_kpt_offset" / "class_kpt_channels"
//   "loss_cls" / "loss_box" / "loss_dfl" / "loss_pose" / "loss_vis"（double）
// 返回 false 表示 len(class_kpt_offset) != nc 或 len(class_kpt_channels) != nc。
bool apply_loss_params(const Params& params, LossSpec& spec);

// ── 损失结果：单一标量 + 分项 + dPerOutput 分路梯度 ─────────────────────────
struct LossResult {
    double total = 0.0;
    std::map<std::string, double> parts;     // 未加权分项（det.cls/det.box/det.dfl/kpt.pose/kpt.vis）
    std::map<std::string, double> weighted;  // 加权后分项
    // 输出 value 名 → 与预测张量等长的梯度（分路回写）。
    // 注意（T2）：kpt 任务且 kpt_vis_is_probability=true 时，vis 通道的梯度是 logit 空间
    // 梯度 p-v（不是 dL/dp），必须与 pose_head 的 kpt_vis_grad_logit_space 直通模式配对
    // 使用；x/y 通道仍是对输出像素值的梯度。
    std::map<std::string, std::vector<float>> d_outputs;
    int positives = 0;  // 正样本数（det 项按它归一，下界 1）
};

// det_pred = A*(nc+4*reg_max)，kpt_pred = A*kpt_channels（无 kpt 项时可为空）。
mylib::result<LossResult> compute_loss(const LossSpec& spec,
                                       const std::vector<float>& det_pred,
                                       const std::vector<float>& kpt_pred,
                                       const DetTarget& det,
                                       const KptTarget& kpt);

}  // namespace AI::neural_network::v3::loss
