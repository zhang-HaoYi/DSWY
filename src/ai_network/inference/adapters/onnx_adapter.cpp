// onnx_adapter.cpp - 标准 ONNX 通用加载适配器实现

#include "AI/inference/adapters/onnx_adapter.h"

#include "parser/onnx/onnx_parser.h"
#include "AI/inference/device_selector.h"
#include "AI/network/Compatible/yolov8/yolov8_network.h"

namespace AI {
namespace inference {

using AI::network::compatible::yolov8::yolov8_network;

// 文件是否为合法标准 ONNX，且非专有类型（yolov8 由 yolo_adapter 专门处理）
bool onnx_adapter::can_load(const std::string& path) const {
    auto r = ::parser::onnx::parse_from_file(path);
    if (!r.ok()) return false;
    const auto* mt = r.value().get_metadata("model_type");
    // 非专有的标准 ONNX 归本适配器；专有类型留给对应适配器
    return !(mt && *mt == "yolov8");
}

mylib::result<std::shared_ptr<network_base>, network_error>
onnx_adapter::load(const std::string& path, const device_config& dev) {
    auto r = ::parser::onnx::parse_from_file(path);
    if (!r.ok()) {
        return mylib::result<std::shared_ptr<network_base>, network_error>::failure(
            network_error::serialization_error, "ONNX 解析失败: " + r.error_string());
    }
    const ::parser::onnx::model& m = r.value();

    meta_.model_type = m.get_metadata("model_type") ? *m.get_metadata("model_type") : "onnx";
    meta_.file_path = path;
    meta_.device = device_selector::normalize(dev.type);
    meta_.param_count = m.graph ? static_cast<size_t>(m.graph->initializer.size()) : 0;

    // 输入尺寸：取首输入形状（若有）
    if (m.graph && !m.graph->input.empty()) {
        const auto& in = m.graph->input[0];
        if (in.type && in.type->tensor) {
            for (const auto& d : in.type->tensor->shape.dim)
                meta_.input_shape.push_back(d.dim_value_set ? d.dim_value : -1);
        }
    }

    // 内置可执行结构路由：当前仅 yolov8
    if (meta_.model_type == "yolov8") {
        auto net = std::make_shared<yolov8_network>();
        auto res = net->load(path);
        if (!res.ok()) {
            return mylib::result<std::shared_ptr<network_base>, network_error>::failure(
                res.error(), res.error_string());
        }
        net->set_device(device_selector::to_network_device(dev));

        // 类别数：从 DETECT 层配置读取
        for (const auto& layer : net->get_layers()) {
            if (layer.type == yolov8_network::layer_type::DETECT) {
                auto detect = std::static_pointer_cast<
                    AI::network::compatible::yolov8::layers::detect_head>(layer.layer_ptr);
                meta_.num_classes = detect->get_config().num_classes;
                break;
            }
        }
        auto spec = net->get_input_spec();
        if (spec.shape.size() >= 2) {
            long long H = spec.shape[spec.shape.size() - 2];
            long long W = spec.shape[spec.shape.size() - 1];
            meta_.input_shape = {1, 3, H, W};
        }
        meta_.param_count = net->get_parameter_count();
        net_ = net;
        return mylib::result<std::shared_ptr<network_base>, network_error>::success(net_);
    }

    // 非内置结构：已识别为合法标准 ONNX，但暂无图执行器
    return mylib::result<std::shared_ptr<network_base>, network_error>::failure(
        network_error::invalid_argument,
        std::string("标准 ONNX 结构 '") + meta_.model_type +
        "' 暂不支持通用图执行，请使用 model_exporter/convert 转格式或导出为内置结构");
}

inference_result onnx_adapter::postprocess(const tensor_data& output) const {
    // 通用数值结果：原样携带原始输出张量
    inference_result ir(output, 0.0f);
    return ir;
}

// 适配器静态注册（置于 .cpp：通用 onnx 适配器按需链接）
REGISTER_MODEL_ADAPTER(onnx, onnx_adapter);

} // namespace inference
} // namespace AI