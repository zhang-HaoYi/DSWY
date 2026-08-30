#include "AI/neural_network/runtime/tensor_router.h"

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
    return tensors_.count(name) > 0;
}

void TensorRouter::clear() {
    tensors_.clear();
}

} // namespace AI::neural_network::runtime
