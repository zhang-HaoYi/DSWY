// yolo_adapter.h - YOLOv8 黑盒推理适配器
//
// 功能：
// - 识别并加载 YOLOv8 模型（.pt / .json 主文件，含 type="yolov8"；或 .onnx 魔数）
// - 复用 yolov8_network::load() + predict() + set_nms_thresholds()
// - 内嵌预处理（HWC 图像 → CHW 归一化 letterbox）与后处理（解码 + 逆映射回原图）
//
// 说明：
// - 继承 model_adapter_base，通过 REGISTER_MODEL_ADAPTER 自动注册到 model_registry
// - 坐标映射上下文字段存于实例（run 编排阶段串行使用，单输入安全）
// - 实现见 src/ai_network/inference/adapters/yolo_adapter.cpp

#pragma once

#include "AI/inference/model_adapter.h"
#include "AI/inference/model_registry.h"
#include "AI/network/Compatible/yolov8/yolov8_network.h"

namespace AI {
namespace inference {

// 复用 yolov8_network 类型（避免长限定名）
using AI::network::compatible::yolov8::yolov8_network;

// YOLOv8 适配器
class yolo_adapter : public model_adapter_base {
public:
    bool can_load(const std::string& path) const override;
    mylib::result<std::shared_ptr<network_base>, network_error>
    load(const std::string& path, const device_config& dev) override;

    tensor_data preprocess(const tensor_data& raw) const override;
    inference_result postprocess(const tensor_data& output) const override;
    const model_meta& meta() const override;
    void apply_config(const inference_config& cfg) override;
    bool accepts_image() const override { return true; }

    // 覆写统一编排：预处理 → 前向 → 解码，并回填整体耗时
    inference_result run(const tensor_data& input) override;

private:
    // 预处理上下文（letterbox 参数，后处理逆映射使用）
    struct pre_ctx {
        float scale = 1.0f;
        int pad_x = 0, pad_y = 0, orig_w = 0, orig_h = 0;
        bool active = false;
    };
    mutable pre_ctx ctx_;
    inference_config overrides_;

    // 获底层 YOLOv8 网络指针（无/类型不符时返回 nullptr）
    yolov8_network* net() const {
        return net_ ? dynamic_cast<yolov8_network*>(net_.get()) : nullptr;
    }

    // HWC 图像 → CHW 归一化 letterbox 张量
    tensor_data apply_preprocess(const tensor_data& raw) const;
    // 解码检测输出并映射回原图
    detect_result decode_detections(const std::vector<float>& out) const;
};

// 适配器静态注册（置于 header：确保任何 include 本头的 TU 都执行注册，
// 规避静态库按需拉取 .obj 时注册对象被丢弃的链接问题）
REGISTER_MODEL_ADAPTER(yolov8, yolo_adapter);

} // namespace inference
} // namespace AI