// yolo_adapter.cpp - YOLOv8 黑盒推理适配器实现

#include "AI/inference/adapters/yolo_adapter.h"
#include "AI/inference/model_registry.h"
#include "AI/inference/device_selector.h"

#include "parser/onnx/onnx_parser.h"
#include "AI/network/Compatible/yolov8/yolov8.h"              // parse_detections
#include "AI/network/Compatible/yolov8/utils/image_utils.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <chrono>

namespace AI {
namespace inference {

// 文件头魔数探测：是否为 YOLOv8 模型文件
bool yolo_adapter::can_load(const std::string& path) const {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return false;

    // 1. 标准 ONNX protobuf：首字节为 ir_version 的 varint tag（0x08），
    //    或旧版自定义 "ONNX" 魔数；命中后进一步确认 model_type == "yolov8"
    {
        std::ifstream f(path, std::ios::binary);
        if (f) {
            char magic[8] = {0};
            f.read(magic, 4);
            bool onnx_like = (static_cast<unsigned char>(magic[0]) == 0x08) ||
                             (std::string(magic, 4) == "ONNX");
            if (onnx_like) {
                auto r = ::parser::onnx::parse_from_file(path);
                if (!r.ok()) return false;
                const auto* mt = r.value().get_metadata("model_type");
                return mt && *mt == "yolov8";
            }
        }
    }

    // 2. JSON 主文件：type == "yolov8"
    // 限制读取大小，避免对超大无关文件做整体解析
    auto size = std::filesystem::file_size(path, ec);
    if (ec || size > 4ull * 1024 * 1024) return false;
    try {
        std::ifstream f(path);
        nlohmann::json j;
        f >> j;
        if (j.is_object() && j.contains("type") && j["type"].is_string()) {
            return j["type"].get<std::string>() == "yolov8";
        }
    } catch (...) {
        return false;
    }
    return false;
}

mylib::result<std::shared_ptr<network_base>, network_error>
yolo_adapter::load(const std::string& path, const device_config& dev) {
    auto net = std::make_shared<yolov8_network>();
    auto r = net->load(path);
    if (!r.ok()) {
        return mylib::result<std::shared_ptr<network_base>, network_error>::failure(
            r.error(), r.error_string());
    }

    // 设备选择
    auto ndev = device_selector::to_network_device(dev);
    net->set_device(ndev);

    // 元数据
    meta_.model_type = "yolov8";
    meta_.file_path = path;
    meta_.device = device_selector::normalize(dev.type);

    // 类别数：从 DETECT 层配置读取（任意加载格式均可靠）
    int nc = 0;
    for (const auto& layer : net->get_layers()) {
        if (layer.type == yolov8_network::layer_type::DETECT) {
            auto detect = std::static_pointer_cast<AI::network::compatible::yolov8::layers::detect_head>(layer.layer_ptr);
            nc = detect->get_config().num_classes;
            break;
        }
    }
    meta_.num_classes = nc;

    // 输入尺寸：get_input_spec 的 shape，补成 [1, C, H, W]
    auto spec = net->get_input_spec();
    if (spec.shape.size() >= 2) {
        long long H = spec.shape[spec.shape.size() - 2];
        long long W = spec.shape[spec.shape.size() - 1];
        meta_.input_shape = {1, 3, H, W};
    } else {
        meta_.input_shape = {1, 3, 640, 640};
    }

    meta_.param_count = net->get_parameter_count();

    net_ = net;

    // 应用当前覆盖参数（含默认阈值）
    apply_config(overrides_);

    return mylib::result<std::shared_ptr<network_base>, network_error>::success(net_);
}

const model_meta& yolo_adapter::meta() const { return meta_; }

void yolo_adapter::apply_config(const inference_config& cfg) {
    overrides_ = cfg;
    if (auto n = net()) {
        n->set_nms_thresholds(cfg.conf_threshold, cfg.iou_threshold, cfg.max_detections);
    }
}

// ======================= 预处理 =======================
// HWC 图像 {h, w, c} → CHW 归一化 {1, 3, H, W}（letterbox + /255）
tensor_data yolo_adapter::apply_preprocess(const tensor_data& raw) const {
    // 已预处理（含通道维度在前，4 维且首维==1）→ 原样返回，无逆映射
    if (raw.shape.size() >= 4) {
        ctx_ = pre_ctx{};
        return raw;
    }

    // 解析 HWC
    int h, w, c;
    if (raw.shape.size() >= 3) {
        h = static_cast<int>(raw.shape[raw.shape.size() - 3]);
        w = static_cast<int>(raw.shape[raw.shape.size() - 2]);
        c = static_cast<int>(raw.shape[raw.shape.size() - 1]);
    } else if (raw.shape.size() == 2) {
        h = static_cast<int>(raw.shape[0]);
        w = static_cast<int>(raw.shape[1]);
        c = (h * w > 0) ? static_cast<int>(raw.data.size()) / (h * w) : 3;
    } else {
        return tensor_data{};
    }

    if (h <= 0 || w <= 0 || raw.data.empty()) return tensor_data{};

    // 灰度图复制到 3 通道
    int ch = c;
    if (ch == 1) ch = 3;
    if (ch != 3) ch = 3;  // 统一按 3 通道预处理（YOLOv8 标准）

    // 目标尺寸
    int target = 640;
    if (meta_.input_shape.size() == 4) {
        long long t = meta_.input_shape[2];
        if (t > 0) target = static_cast<int>(t);
    }

    // Letterbox
    float scale = static_cast<float>(target) / static_cast<float>(std::max(w, h));
    int nw = std::max(1, static_cast<int>(static_cast<float>(w) * scale));
    int nh = std::max(1, static_cast<int>(static_cast<float>(h) * scale));
    int pad_x = (target - nw) / 2;
    int pad_y = (target - nh) / 2;

    // 记录逆映射上下文
    ctx_.scale = scale;
    ctx_.pad_x = pad_x;
    ctx_.pad_y = pad_y;
    ctx_.orig_w = w;
    ctx_.orig_h = h;
    ctx_.active = true;

    // 输出 CHW（padding 0 → black），已归一化 /255
    tensor_data out;
    out.shape = {1, 3, target, target};
    out.data.assign(static_cast<size_t>(3) * target * target, 0.0f);

    const float* src = raw.data.data();
    for (int cc = 0; cc < 3; ++cc) {
        int sc = (ch == 3) ? cc : 0;  // 灰度：三通道取同一通道
        const float* src_c = src + static_cast<size_t>(sc) * h * w;
        float* dst = out.data.data() + static_cast<size_t>(cc) * target * target;
        for (int y = 0; y < nh && y < target; ++y) {
            float syf = static_cast<float>(y) / scale;
            int sy0 = std::min(static_cast<int>(syf), h - 1);
            int sy1 = std::min(sy0 + 1, h - 1);
            float dy = syf - sy0;
            for (int x = 0; x < nw && x < target; ++x) {
                float sxf = static_cast<float>(x) / scale;
                int sx0 = std::min(static_cast<int>(sxf), w - 1);
                int sx1 = std::min(sx0 + 1, w - 1);
                float dx = sxf - sx0;

                float v00 = src_c[sy0 * w + sx0];
                float v01 = src_c[sy0 * w + sx1];
                float v10 = src_c[sy1 * w + sx0];
                float v11 = src_c[sy1 * w + sx1];

                float top = v00 + (v01 - v00) * dx;
                float bot = v10 + (v11 - v10) * dx;
                float val = (top + (bot - top) * dy) * (1.0f / 255.0f);

                int dy_i = y + pad_y;
                int dx_i = x + pad_x;
                if (dy_i >= 0 && dy_i < target && dx_i >= 0 && dx_i < target) {
                    dst[dy_i * target + dx_i] = val;
                }
            }
        }
    }
    return out;
}

tensor_data yolo_adapter::preprocess(const tensor_data& raw) const {
    return apply_preprocess(raw);
}

// ======================= 后处理 =======================
// 解析 predict 输出 [x1,y1,x2,y2,conf,cls_probs...]×N，并逆映射回原图
detect_result yolo_adapter::decode_detections(const std::vector<float>& out) const {
    detect_result dr;
    if (out.empty()) return dr;

    auto dets = AI::network::compatible::yolov8::parse_detections(out, meta_.num_classes);

    for (const auto& src_d : dets) {
        detect_result::detection d;
        float s = ctx_.scale > 0 ? ctx_.scale : 1.0f;
        int px = ctx_.active ? ctx_.pad_x : 0;
        int py = ctx_.active ? ctx_.pad_y : 0;
        d.x1 = (src_d.x1 - px) / s;
        d.y1 = (src_d.y1 - py) / s;
        d.x2 = (src_d.x2 - px) / s;
        d.y2 = (src_d.y2 - py) / s;
        d.class_id = src_d.class_id;
        d.confidence = src_d.confidence;

        // 裁切到原图边界
        if (ctx_.active) {
            d.x1 = std::max(0.0f, std::min(d.x1, static_cast<float>(ctx_.orig_w)));
            d.y1 = std::max(0.0f, std::min(d.y1, static_cast<float>(ctx_.orig_h)));
            d.x2 = std::max(0.0f, std::min(d.x2, static_cast<float>(ctx_.orig_w)));
            d.y2 = std::max(0.0f, std::min(d.y2, static_cast<float>(ctx_.orig_h)));
        }

        // 标签
        if (d.class_id >= 0 && d.class_id < static_cast<int>(meta_.class_names.size())
            && !meta_.class_names[static_cast<size_t>(d.class_id)].empty()) {
            d.label = meta_.class_names[static_cast<size_t>(d.class_id)];
        } else {
            d.label = std::to_string(d.class_id);
        }

        dr.detections.push_back(std::move(d));
    }
    return dr;
}

inference_result yolo_adapter::postprocess(const tensor_data& output) const {
    auto dr = decode_detections(output.data);
    inference_result ir(output, 0.0f);
    ir.set(dr);
    return ir;
}

// ======================= 统一推理编排 =======================
inference_result yolo_adapter::run(const tensor_data& input) {
    auto start = std::chrono::high_resolution_clock::now();
    if (!net_) return inference_result::failure("模型未加载");

    auto pre = apply_preprocess(input);
    if (pre.data.empty())
        return inference_result::failure("图像预处理失败：输入数据非法");

    std::vector<float> flat = pre.data;
    auto res = net_->predict(flat);  // AI::network::inference_result
    if (!res.success) {
        return inference_result::failure(
            res.error_message.empty() ? "YOLOv8 推理失败" : res.error_message);
    }

    auto dr = decode_detections(res.output);
    tensor_data rawout = make_tensor(std::move(res.output));
    inference_result ir(std::move(rawout), 0.0f);
    ir.set(dr);

    auto end = std::chrono::high_resolution_clock::now();
    ir.set_elapsed_ms(std::chrono::duration<float, std::milli>(end - start).count());
    return ir;
}

} // namespace inference
} // namespace AI