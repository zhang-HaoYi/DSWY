// layout_adaptor_operator.cpp - 布局转换算子实现
// 实现 LayoutAdaptorOperator 的前向/反向布局转换
//
// 数学（行主序）：
// - image→seq：输入 [B,C,H,W]（NCHW），输出 [B,T,C]，T=H*W
//     输出 out[b][t][c] = 输入 in[b][c][h][w]，t = h*W + w
//     即 in[(b*C + c)*H*W + t]，转置映射（不可简单 reshape）
// - seq→image：输入 [B,T,C]，输出 [B,C,H,W]
//     输出 out[b][c][h][w] = 输入 in[b][(h*W+w)][c]
// - 反向：两者互为转置（置换），梯度按同一索引规则 scatter-add 回填
//
// 设计约束：
// - 全程 mylib::result，不抛异常；不支持 GPU

#include "AI/neural_network/operators/layout_adaptor_operator.h"

#include <algorithm>
#include <any>
#include <cmath>

namespace AI::neural_network::operators {

LayoutAdaptorOperator::LayoutAdaptorOperator()
    : kind_(LayoutAdaptorKind::IMAGE_TO_SEQ) {}

LayoutAdaptorOperator::LayoutAdaptorOperator(LayoutAdaptorKind kind)
    : kind_(kind) {}

mylib::result<void> LayoutAdaptorOperator::setup(const OperatorConfig& config) {
    // 可选参数 "spatial"（vector<int>{H,W}），仅 seq→image 需要目标空间尺寸
    auto it = config.params.find("spatial");
    if (it != config.params.end()) {
        try {
            if (auto p = std::any_cast<std::vector<int>>(&it->second)) {
                if (p->size() == 2) {
                    spatial_ = *p;
                }
            }
        } catch (...) {}
    }
    return mylib::result<void>::success();
}

std::string LayoutAdaptorOperator::type() const {
    return kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ
        ? "_layout_adaptor_image_to_seq"
        : "_layout_adaptor_seq_to_image";
}

LayoutKind LayoutAdaptorOperator::layout() const {
    // image→seq 输出 sequence；seq→image 输出 image
    return kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ
        ? LayoutKind::sequence
        : LayoutKind::image;
}

mylib::result<Tensor> LayoutAdaptorOperator::forward(const Tensor& input) {
    if (kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ) {
        // 输入为图像布局：[B,C,H,W]（4D）或 [C,H,W]（3D，B=1）
        if (input.ndim() != 4 && input.ndim() != 3) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "LayoutAdaptorOperator::forward(image_to_seq): 输入须为 [B,C,H,W] 或 [C,H,W]");
        }
        const bool batchless = (input.ndim() == 3);
        const size_t B = batchless ? 1 : input.dim(0);
        const size_t C = batchless ? input.dim(0) : input.dim(1);
        const int H = static_cast<int>(batchless ? input.dim(1) : input.dim(2));
        const int W = static_cast<int>(batchless ? input.dim(2) : input.dim(3));
        if (C == 0 || H <= 0 || W <= 0) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "LayoutAdaptorOperator::forward: 输入空间尺寸非法");
        }
        const size_t T = static_cast<size_t>(H) * static_cast<size_t>(W);

        // 缓存输入与形状（供反向使用）
        cached_input_ = input;
        cached_b_ = B;
        cached_c_ = C;
        cached_h_ = H;
        cached_w_ = W;
        cached_t_ = static_cast<int>(T);

        // image→seq：输出 [B, H*W, C]；out[b][h*W+w][c] = in[b*C*H*W + c*H*W + (h*W+w)]
        Tensor out = batchless
            ? Tensor({T, C})
            : Tensor({B, T, C});
        const float* in = input.data();
        float* o = out.data();
        for (size_t b = 0; b < B; ++b) {
            const size_t base_in = b * C * T;
            const size_t base_out = b * T * C;
            for (size_t t = 0; t < T; ++t) {
                for (size_t c = 0; c < C; ++c) {
                    // 输入 NCHW 索引：b*C*H*W + c*H*W + t
                    o[base_out + t * C + c] = in[base_in + c * T + t];
                }
            }
        }
        out.set_layout(LayoutKind::sequence);
        return mylib::result<Tensor>::success(std::move(out));
    }

    // seq→image：输入为序列布局 [B,T,C]（3D）或 [T,C]（2D，B=1）
    if (input.ndim() != 3 && input.ndim() != 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward(seq_to_image): 输入须为 [B,T,C] 或 [T,C]");
    }
    const bool batchless = (input.ndim() == 2);
    const size_t B = batchless ? 1 : input.dim(0);
    const size_t T = batchless ? input.dim(0) : input.dim(1);
    const size_t C = batchless ? input.dim(1) : input.dim(2);
    if (C == 0 || T == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward: 输入序列尺寸非法");
    }
    // 缓存输入与形状
    cached_input_ = input;
    cached_b_ = B;
    cached_c_ = C;
    cached_h_ = 0;
    cached_w_ = 0;
    cached_t_ = static_cast<int>(T);

    // 需知 H、W（目标空间尺寸），且 H*W == T
    if (spatial_.size() != 2) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward: 缺少目标空间尺寸 spatial（无法确定 H*W）");
    }
    const int th = spatial_[0];
    const int tw = spatial_[1];
    if (th <= 0 || tw <= 0 || static_cast<size_t>(th * tw) != T) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "LayoutAdaptorOperator::forward: spatial 与序列长 T=H*W 不匹配");
    }

    // 输出 [B, C, H, W]；out[b*C*H*W + c*H*W + h*W+w] = in[b*T*C + (h*W+w)*C + c]
    Tensor out = batchless
        ? Tensor({C, static_cast<size_t>(th), static_cast<size_t>(tw)})
        : Tensor({B, C, static_cast<size_t>(th), static_cast<size_t>(tw)});
    const float* in = input.data();
    float* o = out.data();
    for (size_t b = 0; b < B; ++b) {
        const size_t base_in = b * T * C;
        const size_t base_out = b * C * T;
        for (size_t t = 0; t < T; ++t) {
            for (size_t c = 0; c < C; ++c) {
                o[base_out + c * T + t] = in[base_in + t * C + c];
            }
        }
    }
    out.set_layout(LayoutKind::image);
    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> LayoutAdaptorOperator::backward(const Tensor& grad_output) {
    // 越界防护：缺少前向缓存无法反向
    if (cached_input_.size() == 0 || cached_c_ == 0 || cached_t_ <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::unavailable,
            "LayoutAdaptorOperator::backward: 缺少前向缓存");
    }
    const size_t B = cached_b_;
    const size_t C = cached_c_;
    const size_t T = static_cast<size_t>(cached_t_);

    if (kind_ == LayoutAdaptorKind::IMAGE_TO_SEQ) {
        // 输入侧为图像 [B,C,H,W]（batchless 时 [C,H,W]）
        const bool batchless = (cached_input_.ndim() == 3);
        Tensor dx = batchless
            ? Tensor({C, static_cast<size_t>(cached_h_), static_cast<size_t>(cached_w_)})
            : Tensor({B, C, static_cast<size_t>(cached_h_), static_cast<size_t>(cached_w_)});
        const float* g = grad_output.data();
        float* o = dx.data();
        for (size_t b = 0; b < B; ++b) {
            const size_t base_g = b * T * C;
            const size_t base_o = b * C * T;
            for (size_t t = 0; t < T; ++t) {
                for (size_t c = 0; c < C; ++c) {
                    // dIn[b*C*H*W + c*H*W + t] = dGrad[b*T*C + t*C + c]（互为置换）
                    o[base_o + c * T + t] += g[base_g + t * C + c];
                }
            }
        }
        dx.set_layout(LayoutKind::image);
        return mylib::result<Tensor>::success(std::move(dx));
    }

    // seq→image 反向：输入侧为序列 [B,T,C]（batchless 时 [T,C]）
    const bool batchless = (cached_input_.ndim() == 2);
    Tensor dx = batchless
        ? Tensor({T, C})
        : Tensor({B, T, C});
    const float* g = grad_output.data();
    float* o = dx.data();
    for (size_t b = 0; b < B; ++b) {
        const size_t base_g = b * C * T;
        const size_t base_o = b * T * C;
        for (size_t t = 0; t < T; ++t) {
            for (size_t c = 0; c < C; ++c) {
                o[base_o + t * C + c] += g[base_g + c * T + t];
            }
        }
    }
    dx.set_layout(LayoutKind::sequence);
    return mylib::result<Tensor>::success(std::move(dx));
}

} // namespace AI::neural_network::operators