// task_config.h - 任务/草种表配置（JSON）→ IR tasks[]（T5）
//
// 草种表与任务声明由 **JSON 配置**驱动（方案 §4 / C7）：改表零代码——改 JSON 后
// 重新 attach，head spec 的通道布局（按草种关键点通道 + 类别 embedding）随之变化，
// 编译管线与执行器零改动。
//
// 配置形态（UTF-8 JSON）：
// {
//   "species": [
//     {"name": "asparagus", "keypoints": 0, "crop": true},
//     {"name": "weed_a",    "keypoints": 8, "crop": false}
//   ],
//   "class_species": [0, 1, 1],          // 每类 → species 下标；-1 = 无关键点
//   "tasks": [
//     {"name": "det", "kind": "det", "outputs": ["v_head_det"],
//      "head": {"branch_node": "head_det", "num_classes": 3, "reg_max": 16,
//               "branch_depth": 1, "strides": [8,16,32], "embed_dim": 8}},
//     {"name": "kpt", "kind": "kpt", "outputs": ["v_head_kpt"],
//      "head": {"branch_node": "head_kpt", "num_classes": 3, "embed_dim": 8}}
//   ]
// }
//
// 错误码：V3C1023 任务配置解析失败（JSON 结构/类型/必填项）。
//
// 与 ir/multitask.h 的分工：本文件只做 JSON → 内存结构；通道布局派生与 IR 参数注入在
// multitask.cpp（改表零代码的「零代码」指无 C++ 改动，不是无配置改动）。

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::frontend {

// 解析任务配置文本 → tasks[]（head spec 已编码为类型化参数）。
mylib::result<std::vector<Task>> parse_task_config_json(const std::string& text);

// 读文件（宽路径，UTF-8 内容）→ tasks[]。
mylib::result<std::vector<Task>> load_task_config_file(const std::filesystem::path& path);

// 解析 + 挂到 IR.tasks + apply_task_head_specs（通道参数注入）。失败不改 IR 的 tasks。
mylib::result<void> attach_task_config(Ir& ir, const std::string& text);
mylib::result<void> attach_task_config_file(Ir& ir, const std::filesystem::path& path);

}  // namespace AI::neural_network::v3::frontend
