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

Tensor* TensorRouter::get_cpu_mut(const std::string& name) {
    // 谓词与 get_as_cpu 的 CPU 命中分支一致（存在且 size()>0）：
    // size()==0 空条目同样视为未命中，调用方据此回退 get_as_cpu 旧路径。
    auto it = tensors_.find(name);
    if (it != tensors_.end() && it->second.size() > 0) {
        return &it->second;
    }
    return nullptr;
}

bool TensorRouter::needs_gpu_download(const std::string& name) const {
    auto it = tensors_.find(name);
    if (it != tensors_.end() && it->second.size() > 0) return false;
    auto ci = compute_outputs_.find(name);
    return ci != compute_outputs_.end() && ci->second.has_gpu();
}

namespace {
// 单条结果：CPU 直取，或由已下载的 host 缓冲组装
template <typename HostVec>
Tensor make_cpu_tensor(const std::vector<size_t>& shape, const HostVec& host) {
    if (shape.empty()) {
        Tensor t({host.size()});
        if (!host.empty()) std::copy(host.begin(), host.end(), t.data());
        return t;
    }
    Tensor t(shape);
    const size_t n = std::min(host.size(), t.size());
    if (n > 0) std::copy(host.begin(), host.begin() + static_cast<std::ptrdiff_t>(n), t.data());
    return t;
}
}  // namespace

std::vector<Tensor> TensorRouter::get_as_cpu_multi(const std::vector<std::string>& names) const {
    std::vector<Tensor> out(names.size());
    std::vector<size_t> dl_idx;   // 需下载的名字下标
    std::vector<gpu::GpuTensor> dl_gts;  // 与 dl_idx 一一对应的 share_buffer 视图

    for (size_t i = 0; i < names.size(); ++i) {
        const std::string& name = names[i];
        auto it = tensors_.find(name);
        if (it != tensors_.end() && it->second.size() > 0) {
            out[i] = it->second;
            continue;
        }
        auto ci = compute_outputs_.find(name);
        if (ci == compute_outputs_.end()) {
            out[i] = Tensor{};
            continue;
        }
        if (ci->second.has_gpu()) {
            dl_idx.push_back(i);
            dl_gts.push_back(ci->second.gpu.share_buffer());
            continue;
        }
        if (ci->second.has_cpu()) {
            out[i] = ci->second.cpu;
            continue;
        }
        out[i] = Tensor{};
    }

    if (!dl_gts.empty()) {
        auto& ctx = compute::compute_context::instance();
        if (ctx.available() && dl_gts.size() > 1) {
            // DX2：多缓冲合并读回（一次三段 fence，而非每张 3 次）
            ctx.download_from_gpu_multi(dl_gts);
        }
        for (size_t k = 0; k < dl_gts.size(); ++k) {
            auto& gt = dl_gts[k];
            // 单条路径兜底：multi 失败或单缓冲时仍逐条下载
            if (gt.host_data().empty() || gt.host_data().size() != gt.element_count()) {
                (void)ctx.download_from_gpu(gt);
            }
            out[dl_idx[k]] = make_cpu_tensor(gt.shape(), gt.host_data());
        }
    }
    return out;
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
