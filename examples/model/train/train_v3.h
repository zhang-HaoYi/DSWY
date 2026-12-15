#pragma once

/**
 * @file train_v3.h
 * @brief v3 训练体（[T5-B]）：model 交付程序的 v3 训练引擎实现
 *
 * 与 v1 训练体的关系：v1（DAGTrainer）冻结、仅作数据导出/功能基线；本文件是 v3 新训练
 * 后端的 demo 侧接线，产物 ONNX-only（<name>.onnx + class_name.txt，不写 _config.json）。
 * 结构装配与训练语义全部落在库侧 v3::train::Trainer，本文件只做配置映射与产物落盘。
 */

#include "app_config.h"

namespace app {

/// v3 训练后端入口：配置 -> IR -> train 计划 -> Trainer::fit -> ONNX 产物导出。
/// 全部失败路径走 LOG_ERROR 并返回（不抛异常）；不写 _config.json。
void run_training_v3(TrainAppConfig& app_cfg);

}  // namespace app
