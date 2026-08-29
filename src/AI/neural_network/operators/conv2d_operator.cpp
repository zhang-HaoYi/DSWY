// conv2d_operator.cpp - 卷积算子实现
// 实现 Conv2dOperator 的前向传播、反向传播和注册
//
// 使用 im2col + GEMM 策略实现卷积：
//   1. im2col 将输入特征图展开为列矩阵
//   2. 使用优化的 core::gemm 执行矩阵乘法
//   3. col2im 在反向传播时还原梯度

#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/gemm.h"

namespace AI::neural_network::operators {

Conv2dOperator::Conv2dOperator() = default;

mylib::result<Tensor> Conv2dOperator::forward(const Tensor& input, const OperatorConfig& config) {
    // 当前为桩实现，实际卷积计算在后续任务中完善
    // GEMM 已集成到 gemm.h/gemm.cpp，通过 core::gemm() 调用
    // 完整的 im2col + GEMM 卷积实现将在后续任务中完成
    return mylib::result<Tensor>::success(input);
}

mylib::result<Tensor> Conv2dOperator::backward(const Tensor& grad, const OperatorConfig& config) {
    // 当前为桩实现
    // 反向传播中的 GEMM 调用同样通过 core::gemm() 进行
    return mylib::result<Tensor>::success(grad);
}

std::string Conv2dOperator::type() const { return "conv2d"; }

size_t Conv2dOperator::param_count() const { return 0; }

mylib::result<std::string> Conv2dOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> Conv2dOperator::deserialize(const std::string& data) {
    return mylib::result<void>::success();
}

// ==============================================================================
// im2col 变换
// 将输入特征图 (C, H, W) 展开为列矩阵 (C*kH*kW, outH*outW)
// 供 GEMM 前向传播使用：output = weight * im2col(input)
// ==============================================================================

void Conv2dOperator::im2col(
    const float* data_im, int channels, int height, int width,
    int ksize_h, int ksize_w, int pad_h, int pad_w,
    int stride_h, int stride_w,
    float* data_col, int col_h, int col_w)
{
    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < ksize_h; ++kh) {
            for (int kw = 0; kw < ksize_w; ++kw) {
                int col_row = (c * ksize_h + kh) * ksize_w + kw;
                for (int oh = 0; oh < col_h; ++oh) {
                    for (int ow = 0; ow < col_w; ++ow) {
                        int im_h = oh * stride_h + kh - pad_h;
                        int im_w = ow * stride_w + kw - pad_w;
                        float val = 0.0f;
                        if (im_h >= 0 && im_h < height && im_w >= 0 && im_w < width) {
                            val = data_im[(c * height + im_h) * width + im_w];
                        }
                        data_col[col_row * col_w + oh * col_w + ow] = val;
                    }
                }
            }
        }
    }
}

// ==============================================================================
// col2im 逆变换
// 将列矩阵梯度还原为特征图梯度
// 用于反向传播
// ==============================================================================

void Conv2dOperator::col2im(
    const float* data_col, int channels, int height, int width,
    int ksize_h, int ksize_w, int pad_h, int pad_w,
    int stride_h, int stride_w,
    float* data_im)
{
    // 先清零
    int im_size = channels * height * width;
    for (int i = 0; i < im_size; ++i) {
        data_im[i] = 0.0f;
    }

    int col_h = (height + 2 * pad_h - ksize_h) / stride_h + 1;
    int col_w = (width + 2 * pad_w - ksize_w) / stride_w + 1;

    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < ksize_h; ++kh) {
            for (int kw = 0; kw < ksize_w; ++kw) {
                int col_row = (c * ksize_h + kh) * ksize_w + kw;
                for (int oh = 0; oh < col_h; ++oh) {
                    for (int ow = 0; ow < col_w; ++ow) {
                        int im_h = oh * stride_h + kh - pad_h;
                        int im_w = ow * stride_w + kw - pad_w;
                        if (im_h >= 0 && im_h < height && im_w >= 0 && im_w < width) {
                            data_im[(c * height + im_h) * width + im_w] +=
                                data_col[col_row * col_w + oh * col_w + ow];
                        }
                    }
                }
            }
        }
    }
}

// 静态注册算子
struct Conv2dRegistrar {
    Conv2dRegistrar() {
        registry::OperatorRegistry::register_operator("conv2d",
            []() { return std::make_unique<Conv2dOperator>(); });
    }
};

static Conv2dRegistrar conv2d_registrar;

} // namespace AI::neural_network::operators
