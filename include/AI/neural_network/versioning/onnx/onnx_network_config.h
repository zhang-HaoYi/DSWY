// onnx_network_config.h - 从单个 ONNX 文件重建 NetworkConfig（库内公共入口）
//
// 动机：训练侧把 resolved NetworkConfig 以 metadata_props["mylib_config"] 内嵌进
// 导出产物（见 versioning/checkpoint_io.cpp 的 OnnxSaveContext::config 分支），
// 但重建逻辑此前只存在于 examples/yolov8_demo/run_yolov8.cpp。
// 本模块把它下沉为库内公共入口：**没有外部 <name>_config.json 时，单 onnx 即可
// 重建 NetworkConfig 并配合 CheckpointIO::load_into / InferenceEngine::load 加载权重**。
//
// 读取优先级（本轮只落地 1，第 2 条留给 T3 识别器）：
// 1. metadata_props["mylib_config"] → ConfigParser::parse_json（本模块）；
// 2. 标准算子图结构识别（versioning/onnx/ultralytics_recognizer，T3）。
//
// 设计约束：
// - 只读：不解析权重、不改动 model；调用方拿到 NetworkConfig 后自行建图与加载；
// - 无回退、不猜：缺 mylib_config 时给出确定性错误（旧版导出 / 外部模型），
//   绝不返回"看似可用"的空配置；
// - 全程 mylib::result，不抛异常。

#pragma once

#include <string>

#include "mylib/result.hpp"
#include "AI/neural_network/core/config.h"

namespace parser {
namespace onnx {
struct model;
} // namespace onnx
} // namespace parser

namespace AI::neural_network::versioning::onnx {

// 内嵌配置的 metadata 键名（与 checkpoint_io 写出侧同一常量口径）
inline constexpr const char* kMyLibConfigMetadataKey = "mylib_config";

// 从已解析的 ONNX 模型重建 NetworkConfig（避免调用方重复读盘）
// 失败：模型缺 graph / 缺 mylib_config 键 / mylib_config 不是合法 NetworkConfig JSON
mylib::result<NetworkConfig> network_config_from_onnx_model(const parser::onnx::model& m);

// 从 ONNX 文件重建 NetworkConfig（读盘 + 解析 + 上者）
mylib::result<NetworkConfig> load_network_config_from_onnx(const std::string& onnx_path);

} // namespace AI::neural_network::versioning::onnx
