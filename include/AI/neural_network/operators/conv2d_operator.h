// conv2d_operator.h - 卷积算子声明
// 提供 Conv2dOperator 类声明，继承 OperatorBase 接口
//
// 集成了优化的 GEMM 核心（来自 neural_network::core::gemm），
// 用于卷积 im2col + GEMM 实现中的矩阵乘法。

#pragma once

#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/core/gemm.h"

namespace AI::neural_network::operators {

// 卷积算子
class Conv2dOperator : public OperatorBase {
public:
    Conv2dOperator();
    ~Conv2dOperator() override = default;

    // 前向传播（使用优化的 GEMM）
    mylib::result<Tensor> forward(const Tensor& input, const OperatorConfig& config) override;

    // 反向传播（使用优化的 GEMM）
    mylib::result<Tensor> backward(const Tensor& grad, const OperatorConfig& config) override;

    // 获取算子类型
    std::string type() const override;

    // 获取参数数量
    size_t param_count() const override;

    // 序列化/反序列化
    mylib::result<std::string> serialize() const override;
    mylib::result<void> deserialize(const std::string& data) override;

private:
    // im2col 变换：将输入特征图展开为列矩阵，供 GEMM 使用
    static void im2col(
        const float* data_im, int channels, int height, int width,
        int ksize_h, int ksize_w, int pad_h, int pad_w,
        int stride_h, int stride_w,
        float* data_col, int col_h, int col_w);

    // col2im 逆变换：将梯度列矩阵还原为特征图
    static void col2im(
        const float* data_col, int channels, int height, int width,
        int ksize_h, int ksize_w, int pad_h, int pad_w,
        int stride_h, int stride_w,
        float* data_im);
};

} // namespace AI::neural_network::operators
