#pragma once
#include <string>
#include <map>
#include <vector>
#include "AI/neural_network/core/tensor.h"

namespace AI::neural_network::runtime {

class TensorRouter {
public:
    void store(const std::string& name, const Tensor& t);
    const Tensor& get(const std::string& name) const;
    std::vector<Tensor> get_multi(const std::vector<std::string>& names) const;
    bool has(const std::string& name) const;
    void clear();

private:
    std::map<std::string, Tensor> tensors_;
};

} // namespace AI::neural_network::runtime
