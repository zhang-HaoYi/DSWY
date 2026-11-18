// builtin_processors.h - V3 T6 内置处理器登记（七步管线，stage 1-7）
//
// 与 registry/builtin_rules.cpp 同一套登记方式（幂等、分开成入口、不并入
// compile::ensure_builtin_registered）：
// - 「内置」是注册表事实，不是执行器里的 if-else 分派表（C6）：管线只按
//   ProcessorChain 顺序调用 `desc->entry`，新增处理器零代码改动即被执行；
// - 登记结果进 Registry 快照 ⇒ 影响 RuleSetVersion（处理器描述是声明式字段）。
//   本阶段只有**显式调用** ensure_builtin_processors 的注册表才包含它们，
//   既有 T1-T5 plan_hash 基线在没有处理器登记的注册表上不发生变化。
//
// 七个内置处理器（stage = 管线步号，顺序固定不可调换，C9）：
//   1 v3.pp.nms            NMS（conf 0.25 / iou 0.7 / max_det 100 / class_agnostic=false）
//   2 v3.pp.class_gather   类别条件 gather + 类别门（class_gate）+ 作物结构性零关键点
//   3 v3.pp.box_gate       框滤关键点（kp_in_box / kp_in_other_box / kp_in_protected_box + low_kp_conf）
//   4 v3.pp.safety_zone    安全区几何（d / in_zone）+ overlap 判据（overlap_crop 携带作物类别）
//   5 v3.pp.allowed_offset allowed_offset（u 分段线性）+ too_close / high_risk 两分支
//   6 v3.pp.temporal      时序（按 stream 隔离的状态处理器：连续 window_frames 帧稳定 +
//                         单帧 exempt/veto/error 三档；状态在调用方持有的 StreamStateStore 中）
//   7 v3.pp.risk_grading   priority / vision_pass / veto_reason 汇总

#pragma once

#include <string>

#include "AI/neural_network/v3/registry/registry.h"

namespace AI::neural_network::v3::run::processors {

// 幂等登记七个内置处理器（已存在则跳过；不覆盖）。
void ensure_builtin_processors(registry::Registry& reg);

// 幂等：把内置算子契约（compile::ensure_builtin_registered）与七个内置处理器
// 一起挂到 **Registry::global()**，返回该全局实例。
// 跨进程同输入 ⇒ 同一批登记 ⇒ rule_set_version 稳定（C12）。
registry::Registry& global_registry_with_builtin_processors();

// 内置七步的规范声明串（IR Task.post_processor 的推荐取值；顺序即 stage 升序）：
//   "v3.pp.nms,v3.pp.class_gather,v3.pp.box_gate,v3.pp.safety_zone,
//    v3.pp.allowed_offset,v3.pp.temporal,v3.pp.risk_grading"
std::string builtin_processor_chain_spec();

}  // namespace AI::neural_network::v3::run::processors
