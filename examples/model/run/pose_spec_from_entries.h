// examples/model/run/pose_spec_from_entries.h
// 由 IR pose 事实 + class 条目槽位构造 kpt head spec（T4 model 侧联动）。
//
// 背景：examples/model 的 v3 推理不带 --task 时，通用 spec 把全部类别映射到同一物种
// （每类都读通道 0..3K-1），而 DSWY 训练出的 pose 模型按显式槽位排布关键点通道
// （class1 -> [3,6)、class2 -> [6,9)，slot0 未占用）。class_name.txt 已声明每类槽位，
// 这里按「槽位 s <-> 输出通道 [3s,3s+3)」构造显式 slot 物种的 head spec，使 pose
// 裁剪链读到的 kp / kp_slot 与类别条目一致；构造不成立时返回 failure，由调用方回退
// 既有通用 spec 路径（不改变无类条目模型的现状）。

#pragma once

#include <cstdint>

#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "mylib/result.hpp"

namespace app {

// 前置：entries.entries.size() == nc、entries 有 kpt_shape、K 与 pose 事实 kpt_shape[0]
// 一致；保护类映射到 crop 物种（无 kpt 通道），无槽位类 class_species=-1；
// 全部 K 个槽位各建一个 keypoints=1 的显式 slot 物种（未占用槽位作 padding 计入
// kpt_channels），类别槽位直接映射到对应物种。派生出的 kpt_channels 必须等于
// facts.kpt_channels（覆盖模型输出通道跨度），否则 failure。
mylib::result<AI::neural_network::v3::HeadSpec> pose_head_spec_from_entries(
    std::int64_t nc, const AI::neural_network::v3::PoseFacts& facts,
    const AI::neural_network::ClassEntries& entries);

// class 条目是否提供了可信的槽位元数据：有 kpt_shape 且至少一个非保护类声明 slot>=0。
// false 时 v3 推理无法按条目槽位构造 head spec（回退通用 spec），绘制门禁也不画关键点，
// 且模型有 kp 输出时运行期只打一次 WARN；绘制门禁保持 fail-closed（不按不可信槽位盲画）。
bool pose_entries_have_slot_metadata(const AI::neural_network::ClassEntries& entries);

}  // namespace app
