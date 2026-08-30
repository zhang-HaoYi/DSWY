// upsample_operator.cpp - 上采样算子实现
// 实现 UpsampleOperator 的前向传播、反向传播和注册
//
// 实现说明：
// - 上采样无训练参数，parameters() 返回空列表
// - 输入格式 [C,H,W] 或 [N,C,H,W]，输出对应放大 shape
// - nearest 模式：每个输入像素复制 scale_factor x scale_factor 块
// - backward nearest：将 scale_factor x scale_factor 块的梯度求和还原
// - serialize/deserialize 仅序列化结构参数（scale_factor, mode）
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <nlohmann/json.hpp>

namespace AI::neural_network::operators {

// ==============================================================================
// UpsampleOperator
// ==============================================================================

UpsampleOperator::UpsampleOperator()
    : scale_factor_(2), mode_("nearest") {}

UpsampleOperator::UpsampleOperator(int scale_factor, const std::string& mode)
    : scale_factor_(scale_factor), mode_(mode) {}

const std::vector<Parameter*>& UpsampleOperator::parameters() {
    return parameters_;
}

std::string UpsampleOperator::type() const {
    return "upsample";
}

mylib::result<Tensor> UpsampleOperator::forward(const Tensor& input) {
    // 支持 [C,H,W] 和 [N,C,H,W] 两种输入格式
    if (input.ndim() != 3 && input.ndim() != 4) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "UpsampleOperator::forward: 输入维度必须为 3 [C,H,W] 或 4 [N,C,H,W]");
    }

    if (mode_ != "nearest") {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unsupported,
            "UpsampleOperator::forward: 仅支持 nearest 模式");
    }

    if (scale_factor_ <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "UpsampleOperator::forward: scale_factor 必须大于 0");
    }

    // 缓存输入形状供 backward 使用
    cached_input_shape_ = input.shape();

    int sf = scale_factor_;
    size_t ndim = input.ndim();

    if (ndim == 3) {
        // [C, H, W] -> [C, H*sf, W*sf]
        size_t C = input.dim(0);
        size_t H = input.dim(1);
        size_t W = input.dim(2);
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        Tensor output({C, H_out, W_out});
        const float* in = input.data();
        float* out = output.data();

        for (size_t c = 0; c < C; ++c) {
            for (size_t h = 0; h < H; ++h) {
                for (size_t w = 0; w < W; ++w) {
                    float val = in[c * H * W + h * W + w];
                    for (int sh = 0; sh < sf; ++sh) {
                        for (int sw = 0; sw < sf; ++sw) {
                            size_t out_idx = c * H_out * W_out
                                           + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                           + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                            out[out_idx] = val;
                        }
                    }
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(output));
    }
    else {
        // [N, C, H, W] -> [N, C, H*sf, W*sf]
        size_t N = input.dim(0);
        size_t C = input.dim(1);
        size_t H = input.dim(2);
        size_t W = input.dim(3);
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        Tensor output({N, C, H_out, W_out});
        const float* in = input.data();
        float* out = output.data();

        for (size_t n = 0; n < N; ++n) {
            for (size_t c = 0; c < C; ++c) {
                for (size_t h = 0; h < H; ++h) {
                    for (size_t w = 0; w < W; ++w) {
                        float val = in[(n * C + c) * H * W + h * W + w];
                        for (int sh = 0; sh < sf; ++sh) {
                            for (int sw = 0; sw < sf; ++sw) {
                                size_t out_idx = (n * C + c) * H_out * W_out
                                               + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                               + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                                out[out_idx] = val;
                            }
                        }
                    }
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(output));
    }
}

mylib::result<Tensor> UpsampleOperator::backward(const Tensor& grad_output) {
    if (cached_input_shape_.empty()) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::not_initialized,
            "UpsampleOperator::backward: 未执行前向传播或缓存已失效");
    }

    if (mode_ != "nearest") {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unsupported,
            "UpsampleOperator::backward: 仅支持 nearest 模式");
    }

    int sf = scale_factor_;
    size_t ndim = cached_input_shape_.size();

    if (ndim == 3) {
        // grad_output [C, H*sf, W*sf] -> grad_input [C, H, W]
        size_t C = cached_input_shape_[0];
        size_t H = cached_input_shape_[1];
        size_t W = cached_input_shape_[2];
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        // 验证梯度形状
        if (grad_output.dim(0) != C ||
            grad_output.dim(1) != H_out ||
            grad_output.dim(2) != W_out) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "UpsampleOperator::backward: 梯度形状不匹配缓存输入形状");
        }

        Tensor grad_input({C, H, W});
        const float* gout = grad_output.data();
        float* gin = grad_input.data();

        for (size_t c = 0; c < C; ++c) {
            for (size_t h = 0; h < H; ++h) {
                for (size_t w = 0; w < W; ++w) {
                    float sum = 0.0f;
                    for (int sh = 0; sh < sf; ++sh) {
                        for (int sw = 0; sw < sf; ++sw) {
                            size_t idx = c * H_out * W_out
                                       + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                       + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                            sum += gout[idx];
                        }
                    }
                    gin[c * H * W + h * W + w] = sum;
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(grad_input));
    }
    else {
        // grad_output [N, C, H*sf, W*sf] -> grad_input [N, C, H, W]
        size_t N = cached_input_shape_[0];
        size_t C = cached_input_shape_[1];
        size_t H = cached_input_shape_[2];
        size_t W = cached_input_shape_[3];
        size_t H_out = H * static_cast<size_t>(sf);
        size_t W_out = W * static_cast<size_t>(sf);

        // 验证梯度形状
        if (grad_output.dim(0) != N ||
            grad_output.dim(1) != C ||
            grad_output.dim(2) != H_out ||
            grad_output.dim(3) != W_out) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "UpsampleOperator::backward: 梯度形状不匹配缓存输入形状");
        }

        Tensor grad_input({N, C, H, W});
        const float* gout = grad_output.data();
        float* gin = grad_input.data();

        for (size_t n = 0; n < N; ++n) {
            for (size_t c = 0; c < C; ++c) {
                for (size_t h = 0; h < H; ++h) {
                    for (size_t w = 0; w < W; ++w) {
                        float sum = 0.0f;
                        for (int sh = 0; sh < sf; ++sh) {
                            for (int sw = 0; sw < sf; ++sw) {
                                size_t idx = (n * C + c) * H_out * W_out
                                           + (h * static_cast<size_t>(sf) + static_cast<size_t>(sh)) * W_out
                                           + (w * static_cast<size_t>(sf) + static_cast<size_t>(sw));
                                sum += gout[idx];
                            }
                        }
                        gin[(n * C + c) * H * W + h * W + w] = sum;
                    }
                }
            }
        }

        return mylib::result<Tensor>::success(std::move(grad_input));
    }
}

mylib::result<std::string> UpsampleOperator::serialize() const {
    nlohmann::json j;
    j["scale_factor"] = scale_factor_;
    j["mode"] = mode_;
    return mylib::result<std::string>::success(j.dump());
}

mylib::result<void> UpsampleOperator::deserialize(const std::string& data) {
    try {
        auto j = nlohmann::json::parse(data);
        if (j.contains("scale_factor")) scale_factor_ = j["scale_factor"].get<int>();
        if (j.contains("mode")) mode_ = j["mode"].get<std::string>();
    } catch (const nlohmann::json::exception&) {
        return mylib::result<void>::failure(
            mylib::error_code::parse_error,
            "UpsampleOperator::deserialize: JSON 解析失败");
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 静态注册
// ==============================================================================
namespace {
struct UpsampleRelay {
    UpsampleRelay() {
        registry::OperatorRegistry::register_operator("upsample",
            []() -> std::unique_ptr<OperatorBase> {
                return std::make_unique<UpsampleOperator>();
            });
    }
};
static UpsampleRelay upsample_relay;
}

} // namespace AI::neural_network::operators
