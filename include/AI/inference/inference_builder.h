// inference_builder.h - 推理框架链式 API 构建器
//
// 功能：
// - 提供 from() 到 run() 的链式调用
// - 支持设备选择、预处理覆盖、YOLO 置信度/IoU 阈值覆盖
// - 采用延迟加载：from() 仅做适配器探测，首次 run() 时才真正加载模型
//
// 使用示例：
//   auto res = AI::inference::from("model.pt")
//       .device("auto").conf_threshold(0.25f).iou_threshold(0.45f)
//       .run(image, w, h);
//
// 实现见 src/ai_network/inference/inference_builder.cpp

#pragma once

#include <string>

#include "inference_result.h"
#include "model_adapter.h"

namespace AI {
namespace inference {

class inference_builder {
public:
    inference_builder() = default;

    // 设备选择（默认 "auto"：RHI 最优 → CPU）
    inference_builder& device(const std::string& dev);

    // 预处理覆盖（默认用模型内嵌配置）
    inference_builder& preprocess(preprocess_fn fn);

    // YOLO 专用后处理阈值
    inference_builder& conf_threshold(float t);
    inference_builder& iou_threshold(float t);
    inference_builder& max_detections(int n);

    // 执行推理（输入图像 HWC，或直接模型输入张量）
    inference_result run(const std::vector<float>& image_data, int w, int h);
    inference_result run(const tensor_data& input);

    // 模型元数据（未加载时返回空元数据）
    const model_meta& meta() const;

    // 是否已就绪（路径已设置且存在可识别适配器）
    bool ok() const;
    // 错误描述（ok() 为 false 时有用）
    std::string error() const;

    // 已设置的模型路径
    const std::string& model_path() const { return path_; }

private:
    // 延迟加载模型（首次 run 或显式调用时执行）
    bool ensure_loaded();
    // 将当前覆盖参数同步给适配器
    void apply_overrides();

    std::string path_;                 // 模型文件路径
    device_config device_;             // 设备配置
    preprocess_fn custom_preprocess_;  // 用户预处理覆盖
    inference_config overrides_;       // 后处理覆盖参数
    std::string error_;                // 错误描述
    bool have_error_ = false;          // 是否已存在不可恢复错误
    std::unique_ptr<model_adapter_base> adapter_;  // 已加载适配器

    friend inference_builder from(const std::string& model_path);
};

// 统一入口：从模型文件路径创建推理构建器
inference_builder from(const std::string& model_path);

} // namespace inference
} // namespace AI