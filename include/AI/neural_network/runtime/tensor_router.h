#pragma once
#include <string>
#include <map>
#include <vector>
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/gpu/compute_io.h"

namespace AI::neural_network::runtime {

class TensorRouter {
public:
    // CPU Tensor 接口（原有）
    void store(const std::string& name, const Tensor& t);
    const Tensor& get(const std::string& name) const;
    std::vector<Tensor> get_multi(const std::vector<std::string>& names) const;
    bool has(const std::string& name) const;

    // ComputeOutput 接口（GPU 最少传输：存储 GPU/CPU 混合结果）
    void store_compute(const std::string& name, const gpu::ComputeOutput& co);
    bool has_compute(const std::string& name) const;
    const gpu::ComputeOutput& get_compute(const std::string& name) const;
    // 获取 CPU 版本：如果有 GPU 数据则下载，返回 CPU Tensor
    Tensor get_as_cpu(const std::string& name) const;

    void clear();

private:
    std::map<std::string, Tensor> tensors_;
    std::map<std::string, gpu::ComputeOutput> compute_outputs_;
};

} // namespace AI::neural_network::runtime
