// class_entries_dataset.h - 数据集元数据 -> class_name.txt 类别条目
//
// 功能：
// - 统一训练写出路径的数据源口径（examples/model 的 v1/v3 训练共用）：
//   DswyDataset 取 meta()（稠密 class id 升序的类别名、protected、keypoint_slot、
//   kpt_shape）；其余数据集只取 class_names()（旧纯类名语义，无关键点元数据）
// - 不写文件；写盘走 class_entries.h 的 save_class_entries_file
// - 实现位于 src/AI/neural_network/models/class_entries_dataset.cpp
//
// 设计约束：
// - 全程只读数据集元数据，不触碰训练链语义
// - 类别名/槽位/保护标记与 DswyDataset::meta() 一一对应，不猜值

#pragma once

#include "AI/neural_network/data/dataset.h"
#include "AI/neural_network/models/class_entries.h"

namespace AI::neural_network {

// 从数据集构造类别条目
// - DswyDataset 且 meta().categories 非空：条目取自 meta().categories（顺序即稠密 class id）；
//   kpt_shape 仅在为合法 [K,3] 时写入；槽位仅在 kpt_shape 合法且类非保护时保留
// - 其他情况（非 DSWY / meta 无类别表）：class_names() 逐行纯类名，无关键点元数据
ClassEntries class_entries_from_dataset(const data::Dataset& dataset);

}  // namespace AI::neural_network
