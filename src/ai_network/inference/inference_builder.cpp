// inference_builder.cpp - 推理框架链式 API 构建器实现

#include "AI/inference/inference_builder.h"
#include "AI/inference/model_registry.h"
#include "AI/inference/device_selector.h"

namespace AI {
namespace inference {

inference_builder from(const std::string& model_path) {
    inference_builder b;
    b.path_ = model_path;
    b.device_.type = device_selector::resolve("auto").type;

    // 提前探测：是否有适配器能识别此模型（尽早暴露错误）
    if (auto a = model_registry::instance().find(model_path)) {
        (void)a;  // 仅探测，加载延迟到 run()
    } else {
        b.have_error_ = true;
        b.error_ = "无适配器能识别该模型文件: " + model_path;
    }
    return b;
}

inference_builder& inference_builder::device(const std::string& dev) {
    device_.type = device_selector::normalize(dev);
    // 设备变化 → 重新加载（若已加载）
    adapter_.reset();
    return *this;
}

inference_builder& inference_builder::preprocess(preprocess_fn fn) {
    custom_preprocess_ = std::move(fn);
    return *this;
}

inference_builder& inference_builder::conf_threshold(float t) {
    overrides_.conf_threshold = t;
    return *this;
}

inference_builder& inference_builder::iou_threshold(float t) {
    overrides_.iou_threshold = t;
    return *this;
}

inference_builder& inference_builder::max_detections(int n) {
    overrides_.max_detections = n;
    return *this;
}

bool inference_builder::ensure_loaded() {
    if (adapter_) return true;
    if (have_error_) return false;
    if (path_.empty()) {
        have_error_ = true;
        error_ = "未指定模型路径";
        return false;
    }

    auto a = model_registry::instance().find(path_);
    if (!a) {
        have_error_ = true;
        error_ = "无适配器能识别该模型文件: " + path_;
        return false;
    }

    device_.type = device_selector::resolve(device_.type).type;
    auto r = a->load(path_, device_);
    if (!r.ok()) {
        have_error_ = true;
        error_ = r.error_string();
        return false;
    }

    adapter_ = std::move(a);
    apply_overrides();
    return true;
}

void inference_builder::apply_overrides() {
    if (adapter_) adapter_->apply_config(overrides_);
}

const model_meta& inference_builder::meta() const {
    if (adapter_) return adapter_->meta();
    static const model_meta empty_meta;  // 未加载时的空元数据
    return empty_meta;
}

bool inference_builder::ok() const {
    return adapter_ || !have_error_;
}

std::string inference_builder::error() const {
    return error_;
}

inference_result inference_builder::run(const std::vector<float>& image_data, int w, int h) {
    if (!ensure_loaded()) return inference_result::failure(error_);
    return adapter_->run_image(image_data, w, h);
}

inference_result inference_builder::run(const tensor_data& input) {
    if (!ensure_loaded()) return inference_result::failure(error_);
    // 用户覆盖预处理 → 自带输入作为模型输入直接前向 + 后处理
    if (custom_preprocess_) {
        auto model_input = custom_preprocess_(input);
        return adapter_->run_preprocessed(model_input);
    }
    return adapter_->run(input);
}

} // namespace inference
} // namespace AI