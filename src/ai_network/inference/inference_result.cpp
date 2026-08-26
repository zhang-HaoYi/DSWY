// inference_result.cpp - 推理框架类型安全结果实现
//
// 功能：
// - 实现 tensor_data、make_tensor 的辅助逻辑
// - 实现 inference_result 的非模板成员

#include "AI/inference/inference_result.h"
#include <numeric>

namespace AI {
namespace inference {

// ======================= tensor_data =======================
size_t tensor_data::size() const {
    if (shape.empty()) return 0;
    size_t s = 1;
    for (long long d : shape) {
        if (d <= 0) return 0;
        s *= static_cast<size_t>(d);
    }
    return s;
}

tensor_data tensor_data::empty() {
    tensor_data t;
    return t;
}

tensor_data make_tensor(std::vector<float> vals, std::vector<long long> shp) {
    tensor_data t;
    t.data = std::move(vals);
    if (shp.empty() && !t.data.empty()) {
        t.shape.push_back(static_cast<long long>(t.data.size()));
    } else {
        t.shape = std::move(shp);
    }
    return t;
}

// ======================= inference_result =======================
inference_result::inference_result(tensor_data raw, float elapsed_ms)
    : raw_(std::move(raw)), elapsed_ms_(elapsed_ms), error_("") {}

inference_result inference_result::failure(std::string msg) {
    inference_result r;
    r.error_ = std::move(msg);
    return r;
}

const tensor_data& inference_result::raw() const { return raw_; }
tensor_data& inference_result::raw() { return raw_; }

const detect_result& inference_result::detections() const {
    return as<detect_result>();
}

bool inference_result::ok() const { return error_.empty(); }
std::string inference_result::error() const { return error_; }
float inference_result::elapsed_ms() const { return elapsed_ms_; }

} // namespace inference
} // namespace AI