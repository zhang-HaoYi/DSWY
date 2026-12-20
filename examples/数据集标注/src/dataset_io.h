#pragma once
// ============================================================================
// @file dataset_io.h
// @brief 数据集标注 · 数据集写盘适配层（coco-pose-json 序列化 + DSWY 标识）
// ----------------------------------------------------------------------------
// 本模块是「打开数据集即修改现有数据集」的核心：把一个 anno::project 按源文件的
// 结构口径写回同一路径。legacy coco-pose-json 写回 legacy 结构（info 无 protocol、
// v 值不翻转），DSWY 写回 DSWY（info.protocol/protocol_version）；不重写 coco 的
// JSON 序列化，直接复用 export.cpp 的 coco_pose_exporter 生成的实例表，再交给
// parser::dswy::to_string 写出。
// 对外名规则（裁定 A）：改名仅指协议/称呼命名，落盘仍是原 instances.json。
// 对外名与源路径恒等，不追加 .dswy 后缀、不新建文件，格式与文件名都不变。
// ============================================================================

#include "annotation.h"

#include <string>

namespace anno {
namespace dsio {

// 对外名规则（裁定 A）：恒等返回 source_path，与结构口径无关。
// 改名仅指协议/称呼，不改变磁盘文件名或扩展名，供 UI 与测试共用。
std::string external_name_for(const std::string& source_path, bool is_legacy);

// 数据集是否按 DSWY 口径写出（info.protocol 存在且不是 legacy 源）
bool is_dswy_requested(const project& proj);

// 把项目按 coco-pose 结构序列化为 JSON 文本（目录型导出的 instances.json 内容）。
// 复用 coco_pose_exporter::export_to 的序列化逻辑；不复制图片、不依赖 UI。
bool build_instances_json(const project& proj, std::string& out_text, std::string* err);

// 将项目导出为完整 DSWY 目录：<root>/annotations/instances.json（带 protocol/
// protocol_version、videos[]）+ <root>/images/（复制图片）。文件名固定 instances.json。
// 供目录型 DSWY 导出器与从头标注首次保存共用（STANDARDS §8 复用）；err 承载部分跳过提示。
bool save_full_directory(const project& proj, const std::string& root, std::string* err);

// 将项目原地写回 source_path。结构保真由 proj.source_is_legacy 决定。
bool save_in_place(const project& proj, std::string* err);

} // namespace dsio
} // namespace anno
