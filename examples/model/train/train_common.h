#pragma once

/**
 * @file train_common.h
 * @brief 训练公共辅助声明（TrainConfig 构建、配置摘要、NetworkConfig 落盘辅助）
 */

#include <string>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/training/dag_trainer.h"

#include "app_config.h"

namespace app {

using AI::neural_network::NetworkConfig;
using AI::neural_network::OperatorConfig;
using AI::neural_network::training::TrainConfig;

/// 按数据集路径形态配置 DatasetConfig：完整目录（annotations/instances.json）或
/// .json 文件按 dswy 语义直读（保留关键点/v 口径/视频帧）；ndjson 等既有形态保持原路径。
/// 不修改库代码 dataset_registry/ndjson_converter（T5 范围）。
void configure_dataset(NetworkConfig& cfg, const TrainAppConfig& app_cfg);

/// 构建 TrainConfig
TrainConfig build_train_config(const TrainAppConfig& app_cfg);
/// 构建训练配置摘要文本（供确认菜单展示，不走控制台日志输出）
std::string build_config_summary(const TrainAppConfig& app_cfg);
/// NetworkConfig 序列化（薄封装 ConfigParser::to_json）
std::string serialize_network_config(const NetworkConfig& cfg);
/// 解析 detect_head 的 num_classes 参数为整数（auto/-1/负数返回 -1）
int read_detect_num_classes(const OperatorConfig& op);
/// 把 detect_head 的 num_classes="auto" 替换为数据集实际类别数
void resolve_detect_num_classes(NetworkConfig& cfg, int actual_nc);

}  // namespace app
