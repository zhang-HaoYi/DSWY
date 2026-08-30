// concat_operator.cpp - 通道拼接算子实现
// 实现 ConcatOperator 的前向传播、反向传播和注册
//
// 支持沿指定维度拼接多个输入张量
//
// 实现说明：
// - forward_multi 沿 dim 拼接多个输入张量
// - backward_multi 按原尺寸沿 dim split 梯度
// - 无训练参数，parameters() 返回空
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "mylib/result.hpp"

#include <sstream>
#include <algorithm>
#include <numeric>

namespace AI::neural_network::operators {

// ==============================================================================
// 构造函数
// ==============================================================================

ConcatOperator::ConcatOperator()
    : dim_(1) {}

ConcatOperator::ConcatOperator(int dim)
    : dim_(dim) {}

// ==============================================================================
// 参数访问
// ==============================================================================

const std::vector<Parameter*>& ConcatOperator::parameters() {
    return parameters_;
}

std::string ConcatOperator::type() const {
    return "concat";
}

// ==============================================================================
// 序列化 / 反序列化
// ==============================================================================

mylib::result<std::string> ConcatOperator::serialize() const {
    std::ostringstream oss;
    oss << "{\"dim\":" << dim_ << "}";
    return mylib::result<std::string>::success(oss.str());
}

mylib::result<void> ConcatOperator::deserialize(const std::string& data) {
    // 简单解析 dim 字段
    auto pos = data.find("\"dim\"");
    if (pos != std::string::npos) {
        auto colon = data.find(':', pos);
        if (colon != std::string::npos) {
            // 跳过空白
            auto start = colon + 1;
            while (start < data.size() && data[start] == ' ') ++start;
            // 读取数字
            std::string num;
            while (start < data.size() && (std::isdigit(data[start]) || data[start] == '-')) {
                num += data[start++];
            }
            if (!num.empty()) {
                dim_ = std::stoi(num);
            }
        }
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 前向传播
// ==============================================================================

mylib::result<Tensor> ConcatOperator::forward(const Tensor& input) {
    // 兼容接口：仅返回输入本身（单输入时 concat 无意义）
    cached_input_shape_ = input.shape();
    cached_split_sizes_ = {input.dim(dim_)};
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> ConcatOperator::forward_multi(const std::vector<Tensor>& inputs) {
    if (inputs.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "concat forward_multi: 输入列表为空");
    }

    if (inputs.size() == 1) {
        cached_input_shape_ = inputs[0].shape();
        cached_split_sizes_ = {inputs[0].dim(dim_)};
        return mylib::result<Tensor>::success(inputs[0]);
    }

    // 验证所有输入的形状（除 dim 维外必须相同）
    const auto& ref_shape = inputs[0].shape();
    if (dim_ < 0 || static_cast<size_t>(dim_) >= ref_shape.size()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "concat forward_multi: dim 超出维度范围");
    }

    for (size_t i = 1; i < inputs.size(); ++i) {
        if (inputs[i].ndim() != ref_shape.size()) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "concat forward_multi: 输入维度数不一致");
        }
        for (size_t d = 0; d < ref_shape.size(); ++d) {
            if (d != static_cast<size_t>(dim_) && inputs[i].dim(d) != ref_shape[d]) {
                return mylib::result<Tensor>::failure(
                    mylib::error_code::invalid_argument,
                    "concat forward_multi: 输入形状在非拼接维度上不一致");
            }
        }
    }

    // 缓存信息（用于 backward）
    cached_input_shape_ = ref_shape;
    cached_split_sizes_.clear();
    for (const auto& inp : inputs) {
        cached_split_sizes_.push_back(inp.dim(dim_));
    }

    // 计算输出形状
    std::vector<size_t> out_shape = ref_shape;
    size_t total_dim = 0;
    for (const auto& sz : cached_split_sizes_) {
        total_dim += sz;
    }
    out_shape[dim_] = total_dim;

    // 计算 dim 维之前的元素数（前缀乘积）
    size_t prefix = 1;
    for (int d = 0; d < dim_; ++d) {
        prefix *= ref_shape[d];
    }

    // 计算 dim 维之后的元素数（后缀乘积）
    size_t suffix = 1;
    for (size_t d = static_cast<size_t>(dim_) + 1; d < ref_shape.size(); ++d) {
        suffix *= ref_shape[d];
    }

    // 创建输出张量
    Tensor output(out_shape);

    // 拼接数据：逐 "切片" 复制
    // 对于每个前缀索引 p 和每个后缀索引 s，
    // 将每个输入在 dim 维上的数据复制到输出的对应位置
    size_t out_offset = 0;
    for (size_t i = 0; i < inputs.size(); ++i) {
        size_t dim_size = cached_split_sizes_[i];
        for (size_t p = 0; p < prefix; ++p) {
            for (size_t d = 0; d < dim_size; ++d) {
                for (size_t s = 0; s < suffix; ++s) {
                    size_t in_idx = p * dim_size * suffix + d * suffix + s;
                    size_t out_idx = p * total_dim * suffix + out_offset * suffix + d * suffix + s;
                    output.data()[out_idx] = inputs[i].data()[in_idx];
                }
            }
        }
        out_offset += dim_size;
    }

    return mylib::result<Tensor>::success(std::move(output));
}

// ==============================================================================
// 反向传播
// ==============================================================================

mylib::result<Tensor> ConcatOperator::backward(const Tensor& grad_output) {
    // 兼容接口：返回整个梯度（单输入时 split 无意义）
    return mylib::result<Tensor>::success(grad_output);
}

mylib::result<std::vector<Tensor>> ConcatOperator::backward_multi(const Tensor& grad_output) {
    if (cached_split_sizes_.empty() || cached_input_shape_.empty()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument,
            "concat backward_multi: 未找到前向缓存，请先调用 forward_multi");
    }

    // 计算 dim 维之前的元素数（前缀乘积）
    size_t prefix = 1;
    for (int d = 0; d < dim_; ++d) {
        prefix *= cached_input_shape_[d];
    }

    // 计算 dim 维之后的元素数（后缀乘积）
    size_t suffix = 1;
    for (size_t d = static_cast<size_t>(dim_) + 1; d < cached_input_shape_.size(); ++d) {
        suffix *= cached_input_shape_[d];
    }

    // 计算总 dim 大小
    size_t total_dim = 0;
    for (const auto& sz : cached_split_sizes_) {
        total_dim += sz;
    }

    // 沿 dim split 梯度
    std::vector<Tensor> grads;
    size_t offset = 0;
    for (size_t i = 0; i < cached_split_sizes_.size(); ++i) {
        size_t dim_size = cached_split_sizes_[i];

        // 构造第 i 个输入的形状
        std::vector<size_t> inp_shape = cached_input_shape_;
        inp_shape[dim_] = dim_size;
        Tensor grad_inp(inp_shape);

        for (size_t p = 0; p < prefix; ++p) {
            for (size_t d = 0; d < dim_size; ++d) {
                for (size_t s = 0; s < suffix; ++s) {
                    size_t out_idx = p * total_dim * suffix + offset * suffix + d * suffix + s;
                    size_t in_idx = p * dim_size * suffix + d * suffix + s;
                    grad_inp.data()[in_idx] = grad_output.data()[out_idx];
                }
            }
        }

        grads.push_back(std::move(grad_inp));
        offset += dim_size;
    }

    return mylib::result<std::vector<Tensor>>::success(std::move(grads));
}

// ==============================================================================
// 静态注册
// ==============================================================================

namespace {
struct ConcatRelay {
    ConcatRelay() {
        registry::OperatorRegistry::register_operator("concat",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<ConcatOperator>();
            });
    }
};
static ConcatRelay concat_relay;
}

} // namespace AI::neural_network::operators
