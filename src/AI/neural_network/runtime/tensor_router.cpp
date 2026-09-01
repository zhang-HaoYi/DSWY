#include "AI/neural_network/runtime/tensor_router.h"
#include "AI/neural_network/compute/compute_context.h"

namespace AI::neural_network::runtime {

void TensorRouter::store(const std::string& name, const Tensor& t) {
    tensors_[name] = t;
}

const Tensor& TensorRouter::get(const std::string& name) const {
    static const Tensor empty;
    auto it = tensors_.find(name);
    if (it != tensors_.end()) {
        return it->second;
    }
    return empty;
}

std::vector<Tensor> TensorRouter::get_multi(const std::vector<std::string>& names) const {
    std::vector<Tensor> result;
    result.reserve(names.size());
    for (const auto& name : names) {
        result.push_back(get(name));
    }
    return result;
}

bool TensorRouter::has(const std::string& name) const {
    return tensors_.count(name) > 0 || compute_outputs_.count(name) > 0;
}

void TensorRouter::store_compute(const std::string& name, const gpu::ComputeOutput& co) {
    compute_outputs_[name] = co;
    // 同步到 CPU 张量（供 backward 等需要 CPU 数据的场景）
    if (co.has_cpu()) {
        tensors_[name] = co.cpu;
    } else if (co.has_gpu()) {
        // GPU 数据：下载到 CPU 镜像存入 tensors_（按需下载，不立即执行）
        // 延迟到 get_as_cpu 时下载
    }
}

bool TensorRouter::has_compute(const std::string& name) const {
    return compute_outputs_.count(name) > 0;
}

const gpu::ComputeOutput& TensorRouter::get_compute(const std::string& name) const {
    static const gpu::ComputeOutput empty;
    auto it = compute_outputs_.find(name);
    if (it != compute_outputs_.end()) {
        return it->second;
    }
    return empty;
}

Tensor TensorRouter::get_as_cpu(const std::string& name) const {
    // 优先从 CPU 张量获取
    auto it = tensors_.find(name);
    if (it != tensors_.end() && it->second.size() > 0) {
        return it->second;
    }
    // 其次从 ComputeOutput 获取（如果有 GPU 数据则下载）
    auto ci = compute_outputs_.find(name);
    if (ci != compute_outputs_.end() && ci->second.has_gpu()) {
        auto& ctx = compute::compute_context::instance();
        if (ctx.available()) {
            auto gt = ci->second.gpu.share_buffer();
            if (ctx.download_from_gpu(gt)) {
                // shape：GPU→CPU 形态优先用 gpu 携带的 shape，否则退化为一维 [元素数]
                std::vector<size_t> shape = gt.shape();
                if (shape.empty()) shape = { gt.element_count() };
                Tensor result(shape);
                std::copy(gt.host_data().begin(), gt.host_data().end(), result.data());
                return result;
            }
        }
    }
    // 回退到 CPU 数据
    if (ci != compute_outputs_.end() && ci->second.has_cpu()) {
        return ci->second.cpu;
    }
    static const Tensor empty;
    return empty;
}

void TensorRouter::clear() {
    tensors_.clear();
    compute_outputs_.clear();
}

} // namespace AI::neural_network::runtime
