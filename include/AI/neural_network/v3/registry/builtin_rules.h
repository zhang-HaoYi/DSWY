// builtin_rules.h - V3 内置规则登记（T3：CBS 融合规则 + ONNX 图级展开规则）
//
// 为什么单独成文件而不是塞进 ensure_builtin_registered：
// - ensure_builtin_registered 的快照是 T1/T2 plan_hash 基线的输入之一
//   （RuleSetVersion 进 ExecPlan.canonical_json）。T2 的 office 位级门走「注册表
//   无融合规则」口径，若在此处追加规则会改 T2 基线 ⇒ 新增能力必须走独立入口，
//   由 T3 及后续任务显式调用（C6/C12）。
//
// 两个入口都幂等：重复调用不会重复登记（已存在则跳过）。

#pragma once

#include "AI/neural_network/v3/registry/registry.h"

namespace AI::neural_network::v3::registry {

// 登记 CBS 三连折叠规则：pattern {conv2d, batch_norm, silu} → replacement
// conv_bn_silu；weight_transform 取链首（conv）结构参数；validate 校验
// BN num_features == conv out_channels 且 silu 无参数（参数按名字/形状配对，
// 不做下标配对）。
//
// 该规则只影响「显式调用本函数的注册表」；T2 的 ensure_builtin_registered 不加
// 融合规则，故 T2 的 37 节点未融合位级门与 plan_hash 基线不受影响。
void ensure_builtin_fusion_rules(Registry& reg);

// 登记 ONNX 图级展开规则（标准子图 → 内部算子）。前端 lower_onnx_* 在传入
// 注册表时会逐算子查 find_onnx_rule：识别器产出某内部算子而注册表未登记其
// 展开规则 ⇒ 前端确定性拒绝（V3C1022），规则不是装饰性文档。
//
// 规则面（与 v1 graph_ir::op_expand_table 的展开形态同源，只做 v3 侧登记）：
//   conv2d      ← Conv
//   batch_norm  ← BatchNormalization
//   silu        ← Sigmoid + Mul（x·σ(x)）
//   concat      ← Concat
//   upsample    ← Resize（nearest ×2）
//   c2f         ← Conv/BN/SiLU/Split/Concat(/Add) 标准子图
//   sppf        ← Conv/BN/SiLU/MaxPool×3/Concat 标准子图
//   detect_head ← cls/reg 分支 + DFL 表达 + 三尺度 Concat 标准子图
//
// 注意：Transformers 式的「识别」本身仍由 ultralytics 参考识别器（v1 冻结件）
// 完成；本规则表是其产出可被 v3 IR 接受的契约闸门。见 frontend_onnx.md §3。
void ensure_builtin_onnx_rules(Registry& reg);

}  // namespace AI::neural_network::v3::registry
