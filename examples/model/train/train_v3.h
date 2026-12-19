#pragma once

/**
 * @file train_v3.h
 * @brief v3 训练体（[T5-B] + T2 落盘）：model 交付程序的 v3 训练引擎实现
 *
 * 与 v1 训练体的关系：v1（DAGTrainer）冻结、仅作数据导出/功能基线；本文件是 v3 新训练
 * 后端的 demo 侧接线，产物对齐 v1 去掉 _config.json 后的全套清单（T2）：
 *   <name>.onnx + <name>_best.onnx + <name>_final.onnx + class_name.txt +
 *   validation/epoch_N/val_epoch_N.png + visualization/（曲线 csv+png、混淆矩阵、
 *   summary.png）。结构装配与训练语义全部落在库侧 v3::train::Trainer，产物写盘全部
 *   落在库侧 v3::train::Artifacts，本文件只做配置映射与目录定位。
 * 明确不写 <name>_config.json（v1 专属，v3 弃用）。
 */

#include "app_config.h"

namespace app {

/// v3 训练后端入口：配置 -> IR -> train 计划 -> 逐轮 Trainer::train_epoch
/// （每轮经 Artifacts 落验证拼图与 best 快照）-> Artifacts::finalize
/// （<name>.onnx + _final + visualization/）。
/// 全部失败路径走 LOG_ERROR 并返回（不抛异常）；不写 _config.json。
void run_training_v3(TrainAppConfig& app_cfg);

}  // namespace app
