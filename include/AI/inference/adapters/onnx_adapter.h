// onnx_adapter.h - 标准 ONNX 通用加载适配器
//
// 定位：
// - 模型注册表（model_registry）对标准 ONNX 的统一识别/加载入口
// - can_load：识别任何合法标准 ONNX protobuf（非专有类型）
// - load：解析标准 ONNX 并填充元数据；对内置可执行结构（yolov8）委托对应网络，
//   其余架构暂不支持图执行，返回明确错误并指引走 model_io 格式转化
//
// 说明：
// - YOLOv8 标准 ONNX 仍由 yolo_adapter 专门处理（含检测后处理），故此处 can_load 排除它
// - 实现见 src/ai_network/inference/adapters/onnx_adapter.cpp

#pragma once

#include "AI/inference/model_adapter.h"
#include "AI/inference/model_registry.h"

namespace AI {
namespace inference {

// 标准 ONNX 通用适配器
class onnx_adapter : public model_adapter_base {
public:
    bool can_load(const std::string& path) const override;
    mylib::result<std::shared_ptr<network_base>, network_error>
    load(const std::string& path, const device_config& dev) override;

    // 通用数值张量：原样透传，不做图像预处理/检测后处理
    tensor_data preprocess(const tensor_data& raw) const override { return raw; }
    inference_result postprocess(const tensor_data& output) const override;
    const model_meta& meta() const override { return meta_; }
};

} // namespace inference
} // namespace AI