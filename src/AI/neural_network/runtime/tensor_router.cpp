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
    // CPU 数据通过 get_as_cpu() 惰性访问 compute_outputs_，避免重复存储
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

void TensorRouter::erase_cpu(const std::string& name) {
    // 只删 CPU 侧：compute 侧（可能持权威 GPU 值 / cpu 字段）保持不动
    // ⇒ has() 仍为真（它是 `tensors_ || compute_outputs_`），get_as_cpu() 不再命中残留旧值。
    tensors_.erase(name);
}

void TensorRouter::clear() {
    tensors_.clear();
    compute_outputs_.clear();
}

} // namespace AI::neural_network::runtime
