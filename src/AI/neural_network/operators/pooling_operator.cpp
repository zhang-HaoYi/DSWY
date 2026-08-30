// pooling_operator.cpp - 池化算子实现
// 实现 MaxPoolOperator / AvgPoolOperator 的前向传播、反向传播和注册
//
// 实现说明：
// - 池化无训练参数，parameters() 返回空列表
// - 输入格式 [C, H, W]（NCHW 单样本），输出 [C, H_out, W_out]
// - H_out = (H + 2*padding - kernel_size) / stride + 1
// - MaxPool: forward 记录最大值的扁平索引，backward 按索引回传梯度
// - AvgPool: forward 逐窗口求均值，backward 梯度均匀分回窗口内每个位置
// - serialize/deserialize 仅序列化结构参数（kernel_size, stride, padding）
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <algorithm>
#include <limits>
#include <sstream>
#include <nlohmann/json.hpp>

namespace AI::neural_network::operators {

// ==============================================================================
// MaxPoolOperator
// ==============================================================================

MaxPoolOperator::MaxPoolOperator()
    : kernel_size_(2), stride_(2), padding_(0) {}

MaxPoolOperator::MaxPoolOperator(size_t kernel_size, size_t stride, size_t padding)
    : kernel_size_(kernel_size),
      stride_(stride == 0 ? kernel_size : stride),
      padding_(padding) {}

const std::vector<Parameter*>& MaxPoolOperator::parameters() {
    return parameters_;
}

std::string MaxPoolOperator::type() const {
    return "max_pool2d";
}

mylib::result<Tensor> MaxPoolOperator::forward(const Tensor& input) {
    // 输入必须是 [C, H, W]
    if (input.ndim() != 3) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "MaxPoolOperator::forward: 输入维度必须为 3 [C, H, W]");
    }

    cached_input_ = input;

    size_t C = input.dim(0);
    size_t H = input.dim(1);
    size_t W = input.dim(2);
    size_t k = kernel_size_;
    size_t s = stride_;
    size_t p = padding_;

    // 计算输出尺寸
    int out_h = static_cast<int>((H + 2 * p - k) / s + 1);
    int out_w = static_cast<int>((W + 2 * p - k) / s + 1);
    out_h_ = out_h;
    out_w_ = out_w;

    if (out_h <= 0 || out_w <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "MaxPoolOperator::forward: 输出尺寸无效（输入太小或参数不匹配）");
    }

    Tensor output({C, static_cast<size_t>(out_h), static_cast<size_t>(out_w)});

    // 预分配最大值索引缓存：C * out_h * out_w
    cached_max_indices_.resize(C * out_h * out_w);

    const float* in_data = input.data();
    float* out_data = output.data();

    for (size_t c = 0; c < C; ++c) {
        for (int oh = 0; oh < out_h; ++oh) {
            for (int ow = 0; ow < out_w; ++ow) {
                // 窗口左上角在原始输入中的坐标（考虑 padding 后的坐标）
                int h_start = static_cast<int>(oh * s) - static_cast<int>(p);
                int w_start = static_cast<int>(ow * s) - static_cast<int>(p);

                float max_val = -std::numeric_limits<float>::max();
                size_t max_idx = SIZE_MAX;  // SENTINEL: 全 padding 窗口时保持 SIZE_MAX

                for (size_t kh = 0; kh < k; ++kh) {
                    for (size_t kw = 0; kw < k; ++kw) {
                        int ih = h_start + static_cast<int>(kh);
                        int iw = w_start + static_cast<int>(kw);

                        // 跳过 padding 区域
                        if (ih < 0 || ih >= static_cast<int>(H) ||
                            iw < 0 || iw >= static_cast<int>(W)) {
                            continue;
                        }

                        size_t flat_idx = c * H * W + static_cast<size_t>(ih) * W + static_cast<size_t>(iw);
                        float val = in_data[flat_idx];
                        if (val > max_val) {
                            max_val = val;
                            max_idx = flat_idx;
                        }
                    }
                }

                // 全 padding 窗口：输出 0，不记录有效索引
                if (max_idx == SIZE_MAX) {
                    max_val = 0.0f;
                }

                size_t out_idx = c * static_cast<size_t>(out_h) * static_cast<size_t>(out_w)
                               + static_cast<size_t>(oh) * static_cast<size_t>(out_w)
                               + static_cast<size_t>(ow);
                out_data[out_idx] = max_val;
                cached_max_indices_[out_idx] = max_idx;
            }
        }
    }

    return mylib::result<Tensor>::success(std::move(output));
}

mylib::result<Tensor> MaxPoolOperator::backward(const Tensor& grad_output) {
    if (cached_input_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "MaxPoolOperator::backward: 未执行前向传播或缓存已失效");
    }

    // 初始化梯度为与缓存输入同形状的零张量
    Tensor grad_input(cached_input_.shape());

    size_t C = cached_input_.dim(0);
    size_t out_h = static_cast<size_t>(out_h_);
    size_t out_w = static_cast<size_t>(out_w_);

    const float* grad_out_data = grad_output.data();
    float* grad_in_data = grad_input.data();

    for (size_t c = 0; c < C; ++c) {
        for (size_t oh = 0; oh < out_h; ++oh) {
            for (size_t ow = 0; ow < out_w; ++ow) {
                size_t out_idx = c * out_h * out_w + oh * out_w + ow;
                size_t in_idx = cached_max_indices_[out_idx];

                // 跳过全 padding 窗口（SENTINEL）
                if (in_idx == SIZE_MAX) continue;

                // 将梯度回传到最大值所在的位置
                grad_in_data[in_idx] += grad_out_data[out_idx];
            }
        }
    }

    return mylib::result<Tensor>::success(std::move(grad_input));
}

mylib::result<std::string> MaxPoolOperator::serialize() const {
    nlohmann::json j;
    j["kernel_size"] = kernel_size_;
    j["stride"] = stride_;
    j["padding"] = padding_;
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> MaxPoolOperator::deserialize(const std::string& data) {
    try {
        auto j = nlohmann::json::parse(data);
        if (j.contains("kernel_size")) kernel_size_ = j["kernel_size"].get<size_t>();
        if (j.contains("stride")) stride_ = j["stride"].get<size_t>();
        if (j.contains("padding")) padding_ = j["padding"].get<size_t>();
    } catch (const nlohmann::json::exception&) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "MaxPoolOperator::deserialize: JSON 解析失败");
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// AvgPoolOperator
// ==============================================================================

AvgPoolOperator::AvgPoolOperator()
    : kernel_size_(2), stride_(2), padding_(0) {}

AvgPoolOperator::AvgPoolOperator(size_t kernel_size, size_t stride, size_t padding)
    : kernel_size_(kernel_size),
      stride_(stride == 0 ? kernel_size : stride),
      padding_(padding) {}

const std::vector<Parameter*>& AvgPoolOperator::parameters() {
    return parameters_;
}

std::string AvgPoolOperator::type() const {
    return "avg_pool2d";
}

mylib::result<Tensor> AvgPoolOperator::forward(const Tensor& input) {
    // 输入必须是 [C, H, W]
    if (input.ndim() != 3) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AvgPoolOperator::forward: 输入维度必须为 3 [C, H, W]");
    }

    cached_input_ = input;

    size_t C = input.dim(0);
    size_t H = input.dim(1);
    size_t W = input.dim(2);
    size_t k = kernel_size_;
    size_t s = stride_;
    size_t p = padding_;

    // 计算输出尺寸
    int out_h = static_cast<int>((H + 2 * p - k) / s + 1);
    int out_w = static_cast<int>((W + 2 * p - k) / s + 1);
    out_h_ = out_h;
    out_w_ = out_w;

    if (out_h <= 0 || out_w <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "AvgPoolOperator::forward: 输出尺寸无效（输入太小或参数不匹配）");
    }

    Tensor output({C, static_cast<size_t>(out_h), static_cast<size_t>(out_w)});

    const float* in_data = input.data();
    float* out_data = output.data();

    for (size_t c = 0; c < C; ++c) {
        for (int oh = 0; oh < out_h; ++oh) {
            for (int ow = 0; ow < out_w; ++ow) {
                int h_start = static_cast<int>(oh * s) - static_cast<int>(p);
                int w_start = static_cast<int>(ow * s) - static_cast<int>(p);

                float sum = 0.0f;
                int count = 0;

                for (size_t kh = 0; kh < k; ++kh) {
                    for (size_t kw = 0; kw < k; ++kw) {
                        int ih = h_start + static_cast<int>(kh);
                        int iw = w_start + static_cast<int>(kw);

                        if (ih < 0 || ih >= static_cast<int>(H) ||
                            iw < 0 || iw >= static_cast<int>(W)) {
                            continue;
                        }

                        size_t flat_idx = c * H * W + static_cast<size_t>(ih) * W + static_cast<size_t>(iw);
                        sum += in_data[flat_idx];
                        count++;
                    }
                }

                size_t out_idx = c * static_cast<size_t>(out_h) * static_cast<size_t>(out_w)
                               + static_cast<size_t>(oh) * static_cast<size_t>(out_w)
                               + static_cast<size_t>(ow);
                out_data[out_idx] = (count > 0) ? (sum / static_cast<float>(count)) : 0.0f;
            }
        }
    }

    return mylib::result<Tensor>::success(std::move(output));
}

mylib::result<Tensor> AvgPoolOperator::backward(const Tensor& grad_output) {
    if (cached_input_.size() == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "AvgPoolOperator::backward: 未执行前向传播或缓存已失效");
    }

    Tensor grad_input(cached_input_.shape());

    size_t C = cached_input_.dim(0);
    size_t H = cached_input_.dim(1);
    size_t W = cached_input_.dim(2);
    size_t k = kernel_size_;
    size_t s = stride_;
    size_t p = padding_;
    size_t out_h = static_cast<size_t>(out_h_);
    size_t out_w = static_cast<size_t>(out_w_);

    const float* grad_out_data = grad_output.data();
    float* grad_in_data = grad_input.data();

    for (size_t c = 0; c < C; ++c) {
        for (size_t oh = 0; oh < out_h; ++oh) {
            for (size_t ow = 0; ow < out_w; ++ow) {
                int h_start = static_cast<int>(oh * s) - static_cast<int>(p);
                int w_start = static_cast<int>(ow * s) - static_cast<int>(p);

                // 统计该窗口内有效元素个数
                int count = 0;
                for (size_t kh = 0; kh < k; ++kh) {
                    for (size_t kw = 0; kw < k; ++kw) {
                        int ih = h_start + static_cast<int>(kh);
                        int iw = w_start + static_cast<int>(kw);
                        if (ih >= 0 && ih < static_cast<int>(H) &&
                            iw >= 0 && iw < static_cast<int>(W)) {
                            count++;
                        }
                    }
                }

                if (count == 0) continue;

                float grad_val = grad_out_data[c * out_h * out_w + oh * out_w + ow];
                float share = grad_val / static_cast<float>(count);

                // 将梯度均匀分回窗口内的每个有效位置
                for (size_t kh = 0; kh < k; ++kh) {
                    for (size_t kw = 0; kw < k; ++kw) {
                        int ih = h_start + static_cast<int>(kh);
                        int iw = w_start + static_cast<int>(kw);
                        if (ih >= 0 && ih < static_cast<int>(H) &&
                            iw >= 0 && iw < static_cast<int>(W)) {
                            size_t flat_idx = c * H * W + static_cast<size_t>(ih) * W + static_cast<size_t>(iw);
                            grad_in_data[flat_idx] += share;
                        }
                    }
                }
            }
        }
    }

    return mylib::result<Tensor>::success(std::move(grad_input));
}

mylib::result<std::string> AvgPoolOperator::serialize() const {
    nlohmann::json j;
    j["kernel_size"] = kernel_size_;
    j["stride"] = stride_;
    j["padding"] = padding_;
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> AvgPoolOperator::deserialize(const std::string& data) {
    try {
        auto j = nlohmann::json::parse(data);
        if (j.contains("kernel_size")) kernel_size_ = j["kernel_size"].get<size_t>();
        if (j.contains("stride")) stride_ = j["stride"].get<size_t>();
        if (j.contains("padding")) padding_ = j["padding"].get<size_t>();
    } catch (const nlohmann::json::exception&) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "AvgPoolOperator::deserialize: JSON 解析失败");
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 静态注册
// ==============================================================================

struct MaxPoolRelay {
    MaxPoolRelay() {
        registry::OperatorRegistry::register_operator("max_pool2d",
            []() { return std::make_unique<MaxPoolOperator>(); });
    }
};

static MaxPoolRelay max_pool_relay;

struct AvgPoolRelay {
    AvgPoolRelay() {
        registry::OperatorRegistry::register_operator("avg_pool2d",
            []() { return std::make_unique<AvgPoolOperator>(); });
    }
};

static AvgPoolRelay avg_pool_relay;

} // namespace AI::neural_network::operators
