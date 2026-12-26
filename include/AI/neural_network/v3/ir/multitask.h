// multitask.h - V3 多任务 IR 一等支持（T5）：task/head spec 与通道布局派生
//
// 方案 §1 C7 / §4 多任务决策：
// - tasks[] / outputs[] 是 IR 一等字段（T1 已定结构，本模块填充语义）；
// - head spec 声明式：任务种类、类别数、DFL/box 口径、**草种表**（物种名 + 关键点数 +
//   是否一级作物）与「类别 → 物种」映射、类别 embedding 维度、reg_max 与 strides；
// - 关键点通道**按草种独立**：每个杂草物种分配独立 3*K_s 通道（K_s = 该草种关键点数），
//   作物物种结构上 keypoints==0 ⇒ 其类别 0 个关键点通道（不是运行时过滤，是结构无通道）；
// - 类别 embedding：每个类别一条 embed_dim 维 embedding 参数（形状 {nc, embed_dim}），
//   与按草种通道共同构成类别条件 head；
// - 草种表来自 task 配置（JSON，见 frontend/json/task_config.h）⇒ 改表零代码：改 JSON 后
//   重新 derive/apply，通道数与 mask 形状随之变化，编译无代码改动。
//
// 错误码（确定性前缀 V3T）：
//   V3T1001 head spec 参数缺失/类型错误        V3T1002 类别→物种映射非法
//   V3T1003 作物物种声明了关键点（结构冲突）    V3T1004 kpt 任务没有任何关键点通道
//   V3T1005 任务分支节点缺失 / 算子种类不符     V3T1006 embed_dim / reg_max 非法
//   V3T1007 草种表派生 kpt_channels 与 pose_head 的 kpt_shape 图声明不一致

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3 {

// ── 草种表 ──────────────────────────────────────────────────────────────────
struct SpeciesKpt {
    std::string name;              // 草种名（作物/杂草）
    std::int64_t keypoints = 0;    // 关键点数；一级作物必须 0
    bool crop = false;             // true = 一级作物（结构上无关键点通道）
    // 显式全局槽位下标（T2 稀疏槽位口径）：>=0 时该物种独占槽 slot，通道起点 =
    // keypoint_dim*slot（要求 keypoints == 1，每类独占一个 slot）；-1 = 沿用历史
    // 顺序分配（按类别引用顺序累加）。未占用 slot 保留为 padding（kpt_channels 覆盖到
    // 最高被占用槽位）。
    std::int64_t slot = -1;
};

// ── head spec（声明式；IR Task.head_spec 的类型化参数即此结构的编码） ────────
struct HeadSpec {
    std::string kind;                       // "det" | "kpt"（注册表 task kind）
    std::string branch_node;                // 产出该任务输出的 IR 节点名
    std::int64_t num_classes = 0;
    std::int64_t reg_max = 16;
    std::int64_t branch_depth = 1;
    std::vector<std::int64_t> strides{8, 16, 32};
    std::vector<SpeciesKpt> species;        // 草种表（来自 task 配置）
    std::vector<std::int64_t> class_species;  // 每类 → 物种下标；-1 = 无关键点
    std::int64_t embed_dim = 0;             // 类别 embedding 维度（0 = 不做 embedding）
    std::vector<std::string> outputs;       // 任务输出 value 名（须在 Ir::outputs 中）
};

// ── 通道布局（由 head spec 派生；均进 IR/plan 参数，确定性） ─────────────────
struct HeadLayout {
    std::int64_t num_classes = 0;
    std::int64_t det_channels = 0;    // 4 + nc（box 4 + cls nc，单输出拼接口径）
    std::int64_t reg_channels = 0;    // 4 * reg_max
    std::int64_t cls_channels = 0;    // nc
    // 关键点通道跨度 = max(offset + channels)：显式 slot 物种按 3*slot 起算且全部计入
    // （未占用 slot 是 padding）；历史顺序物种仅计被类别引用的非作物物种（Σ 3*K_s）。
    std::int64_t kpt_channels = 0;
    std::vector<std::int64_t> species_kpt_channels;  // 每物种：作物=0，杂草=3*K_s
    std::vector<std::int64_t> class_kpt_offset;      // 每类：kpt 通道起点；-1 = 无
    std::vector<std::int64_t> class_kpt_channels;    // 每类：kpt 通道数；作物类 = 0
    std::vector<std::int64_t> embedding_shape;       // {nc, embed_dim}（embed_dim=0 ⇒ 空）
    std::vector<std::int64_t> loss_mask_shape;       // {nc, 3*maxK}（maxK = 最大草种关键点数）
};

// 由 head spec 派生通道布局（确定性错误 V3T10xx）。
mylib::result<HeadLayout> derive_head_layout(const HeadSpec& spec);

// Params ⇄ HeadSpec 编解码（IR Task.head_spec 使用类型化参数；物种表展开成四条列表）。
mylib::result<Params> head_spec_to_params(const HeadSpec& spec);
mylib::result<HeadSpec> head_spec_from_params(const Params& params);

// 由 IR pose 事实构造「无 --task 时的通用 kpt head spec」（T13-B）。
//
// 口径：这是通用兜底 spec，不是草种表 —— 不派生任何草种/作物表，只把 IR pose 事实
// （kpt_channels、kpt_shape、head_node；num_classes 由调用方从运行时 det 输出的权威 nc
// 给出）翻译成一个结构占位物种：该物种 keypoints = kpt_shape[0]、crop = false，
// class_species 全部指向它 ⇒ 每个类别都看到同一批全部关键点通道。
//
// 与带 --task 的差异（刻意保留）：--task 的草种表把 3*K 通道按物种切成每类各自的单点槽
// （本模型 9 通道切成 3 个单点槽），通用 spec 让每个类别看到全部 K 个点（每类 3*K 通道）。
// 二者共用同一 raw 通道排布，故同一 raw_index 上通用 spec 的第 s 个点与 --task 里映射到
// 槽 s 的类别的单点落在同一组通道上（T13-B 质量门逐位对照即此口径）。
//
// 校验（确定性错误，前缀 V3T1001）：num_classes > 0、kpt_channels > 0、kpt_shape 非空、
// kpt_shape[0] > 0、kpt_channels == 3*kpt_shape[0]、head_node 非空。
mylib::result<HeadSpec> head_spec_from_pose(std::int64_t num_classes,
                                            std::int64_t kpt_channels,
                                            const std::vector<std::int64_t>& kpt_shape,
                                            const std::string& head_node);

// 把任务 head spec 应用到 IR 的分支节点：det 任务写 detect_head 的 num_classes/reg_max…；
// kpt 任务的分支算子为 conv2d（1×1 关键点分支）或 pose_head（复合关键点头）之一：
//   - conv2d   ：写 out_channels（= kpt_channels）与通道切片/embedding/mask 形状参数；
//   - pose_head：只写 kpt_channels 与任务级通道布局（class_kpt_offset / class_kpt_channels
//                / species_kpt_channels / loss_mask_shape），不写 conv2d 专属结构键；
//                同时写 kpt_vis_grad_logit_space=1（vis 输出是概率、训练损失按 logit 空间
//                p-v 求导，pose_head 反向对 vis 通道直通；与 compile_train 写入损失节点的
//                kpt_vis_is_probability 成对，见 loss.h）。
// 成功后 IR 的节点参数即携带完整布局（plan_hash 可区分不同草种表）。
mylib::result<void> apply_task_head_specs(Ir& ir);

// 校验 IR 中全部任务的 head spec 与分支节点一致性（validate pass 调用）。
// 追加诊断到 out（不 fail-fast）；返回 false 表示有诊断。
bool validate_task_head_specs(const Ir& ir, std::vector<std::string>* diagnostics);

// 由任务列表计算「共享 backbone 单实例」判据所需的数据：每个任务的 branch_node 上游
// 节点集合；供测试/文档断言（节点实例计数 == 1 由 IR/plan 本身保证：节点只存一份）。
std::vector<std::string> task_upstream_nodes(const Ir& ir, const Task& task);

}  // namespace AI::neural_network::v3
