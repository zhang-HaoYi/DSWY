// conv2d_operator.cpp - 卷积算子实现
// 实现 Conv2dOperator 的有状态前向/反向与注册
//
// 实现要点：
// - 卷积实现为 im2col + core::gemm：
//     前向：输出 [Cout,Hout,Wout]，先 im2col 展开 [Cin*k*k, Hout*Wout]
//           再 y = W * col + bias（W 形状 [Cout, Cin*k*k]）
//     反向：dw = grad * col^T，db = 沿空间求和 grad，
//           grad_col = W^T * grad，col2im 还原 dx
// - 输入为单样本 [C,H,W]（NCHW），梯度纯累积（不除 batch）
// - init_params 用 He 初始化（std = sqrt(2 / (Cin*k*k))），bias 归零

#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/core/gemm.h"

#include <cmath>
#include <any>
#include <random>
#include <cstring>

namespace AI::neural_network::operators {

namespace {

// 从配置读取整数结构参数（支持 int / double），缺失返回默认值
size_t get_uint_param(const OperatorConfig& config, const std::string& key, size_t default_val) {
    auto it = config.params.find(key);
    if (it == config.params.end()) {
        return default_val;
    }
    try {
        if (auto p = std::any_cast<int>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<double>(&it->second)) {
            return static_cast<size_t>(*p);
        }
        if (auto p = std::any_cast<float>(&it->second)) {
            return static_cast<size_t>(*p);
        }
    } catch (...) {}
    return default_val;
}

} // namespace

Conv2dOperator::Conv2dOperator() = default;

Conv2dOperator::Conv2dOperator(size_t in_channels, size_t out_channels,
                               size_t kernel_size, size_t stride, size_t padding) {
    allocate_params(in_channels, out_channels, kernel_size, stride, padding);
}

void Conv2dOperator::allocate_params(size_t in_channels, size_t out_channels,
                                     size_t kernel_size, size_t stride, size_t padding) {
    in_channels_ = in_channels;
    out_channels_ = out_channels;
    kernel_size_ = kernel_size;
    stride_ = stride;
    padding_ = padding;
    // 权重 [out, in*k*k]，偏置 [out]
    weight_ = Parameter(Tensor({out_channels, in_channels * kernel_size * kernel_size}));
    bias_ = Parameter(Tensor({out_channels}));
    // 组装参数指针列表
    parameters_.clear();
    parameters_.push_back(&weight_);
    parameters_.push_back(&bias_);
}

mylib::result<void> Conv2dOperator::setup(const OperatorConfig& config) {
    size_t in = get_uint_param(config, "in_channels", 0);
    size_t out = get_uint_param(config, "out_channels", 0);
    size_t kernel = get_uint_param(config, "kernel_size", 0);
    size_t stride = get_uint_param(config, "stride", 1);
    size_t padding = get_uint_param(config, "padding", 0);
    if (in == 0 || out == 0 || kernel == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::setup: 缺少有效的 in_channels/out_channels/kernel_size");
    }
    allocate_params(in, out, kernel, stride, padding);
    return mylib::result<void>::success();
}

mylib::result<Tensor> Conv2dOperator::forward(const Tensor& input) {
    // 结构未配置时直接失败
    if (in_channels_ == 0 || out_channels_ == 0 || kernel_size_ == 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 算子未配置结构参数");
    }

    // 输入须为 [C,H,W] 单样本（NCHW）
    if (input.ndim() != 3) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 输入须为 3D [C,H,W]");
    }
    size_t cin = input.dim(0);
    int H = static_cast<int>(input.dim(1));
    int W = static_cast<int>(input.dim(2));
    if (cin != in_channels_) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 输入通道数不匹配");
    }

    int k = static_cast<int>(kernel_size_);
    int s = static_cast<int>(stride_);
    int p = static_cast<int>(padding_);
    int Hout = (H + 2 * p - k) / s + 1;
    int Wout = (W + 2 * p - k) / s + 1;
    if (Hout <= 0 || Wout <= 0) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: 输出尺寸非法");
    }

    // 缓存输入与 im2col 列缓冲
    cached_input_ = input;
    out_h_ = Hout;
    out_w_ = Wout;
    size_t cnk = in_channels_ * kernel_size_ * kernel_size_;   // 单样本 in*k*k
    size_t col_size = cnk * static_cast<size_t>(Hout) * static_cast<size_t>(Wout);
    cached_col_.assign(col_size, 0.0f);

    // im2col：将 [C,H,W] 展开为列矩阵 [Cin*k*k, Hout*Wout]
    im2col(input.data(), static_cast<int>(in_channels_), H, W,
           k, k, p, p, s, s,
           cached_col_.data(), Hout, Wout);

    // 常量矩阵乘的 K = Cin*k*k
    int M = static_cast<int>(out_channels_);
    int N = Hout * Wout;
    int K = static_cast<int>(cnk);

    // 输出缓冲 [Cout, Hout*Wout]（对齐分配，供 GEMM 使用）
    core::aligned_vector<float> out_buf(static_cast<size_t>(M) * static_cast<size_t>(N), 0.0f);

    // core::gemm 计算 out = W * col + bias（C = alpha*A*B + beta*C）
    auto gr = core::gemm(M, N, K,
                         weight_.value().data(), K,          // A: [Cout, Cin*k*k], lda=K
                         cached_col_.data(), N,              // B: [Cin*k*k, Hout*Wout], ldb=N
                         out_buf.data(), N);                 // C: [Cout, Hout*Wout], ldc=N
    if (!gr.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::forward: gemm 失败: " + gr.error_msg);
    }

    const float* b = bias_.value().data();
    // 加偏置：第 co 行所有列加 bias[co]
    for (int co = 0; co < M; ++co) {
        float bval = b[co];
        for (int n = 0; n < N; ++n) {
            out_buf[co * N + n] += bval;
        }
    }

    // 输出整理为 [Cout, Hout, Wout]
    Tensor out({out_channels_, static_cast<size_t>(Hout), static_cast<size_t>(Wout)});
    std::copy(out_buf.begin(), out_buf.end(), out.data());

    return mylib::result<Tensor>::success(std::move(out));
}

mylib::result<Tensor> Conv2dOperator::backward(const Tensor& grad_output) {
    // 校验梯度形状 [Cout, Hout, Wout]
    if (grad_output.ndim() != 3 ||
        grad_output.dim(0) != out_channels_ ||
        grad_output.dim(1) != static_cast<size_t>(out_h_) ||
        grad_output.dim(2) != static_cast<size_t>(out_w_)) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::backward: 梯度形状不匹配");
    }

    int H = static_cast<int>(cached_input_.dim(1));
    int W = static_cast<int>(cached_input_.dim(2));
    int M = static_cast<int>(out_channels_);
    int N = out_h_ * out_w_;
    int K = static_cast<int>(in_channels_ * kernel_size_ * kernel_size_);

    const float* grad = grad_output.data();   // [Cout, Hout*Wout]
    const float* col = cached_col_.data();    // [Cin*k*k, Hout*Wout]
    const float* Wmat = weight_.value().data(); // [Cout, Cin*k*k]

    // ---- 计算 db：沿空间求和 ----
    core::aligned_vector<float> db(out_channels_, 0.0f);
    for (int co = 0; co < M; ++co) {
        float sum = 0.0f;
        for (int n = 0; n < N; ++n) {
            sum += grad[co * N + n];
        }
        db[co] = sum;
    }

    // ---- 计算 dw = grad * col^T，形状 [Cout, Cin*k*k] ----
    // 先构造 col^T：[Hout*Wout, Cin*k*k]
    core::aligned_vector<float> colT(static_cast<size_t>(N) * static_cast<size_t>(K), 0.0f);
    for (int r = 0; r < K; ++r) {
        for (int sp = 0; sp < N; ++sp) {
            colT[sp * K + r] = col[r * N + sp];
        }
    }
    // gemm: dw[M,K] = grad[M,N] * colT[N,K]
    core::aligned_vector<float> dw(static_cast<size_t>(M) * static_cast<size_t>(K), 0.0f);
    auto gr_dw = core::gemm(M, K, N,
                            grad, N,           // A: [Cout, Hout*Wout], lda=N
                            colT.data(), K,    // B: [Hout*Wout, Cin*k*k], ldb=K
                            dw.data(), K);     // C: [Cout, Cin*k*k], ldc=K
    if (!gr_dw.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::backward: gemm(dw) 失败: " + gr_dw.error_msg);
    }

    // ---- 计算 grad_col = W^T * grad，形状 [Cin*k*k, Hout*Wout] ----
    // 构造 W^T：[Cin*k*k, Cout]
    core::aligned_vector<float> Wt(static_cast<size_t>(K) * static_cast<size_t>(M), 0.0f);
    for (int co = 0; co < M; ++co) {
        for (int r = 0; r < K; ++r) {
            Wt[r * M + co] = Wmat[co * K + r];
        }
    }
    // gemm: grad_col[K,N] = Wt[K,M] * grad[M,N]
    core::aligned_vector<float> grad_col(static_cast<size_t>(K) * static_cast<size_t>(N), 0.0f);
    auto gr_dx = core::gemm(K, N, M,
                            Wt.data(), M,      // A: [Cin*k*k, Cout], lda=M
                            grad, N,           // B: [Cout, Hout*Wout], ldb=N
                            grad_col.data(), N); // C: [Cin*k*k, Hout*Wout], ldc=N
    if (!gr_dx.success) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::backward: gemm(dx) 失败: " + gr_dx.error_msg);
    }

    // ---- col2im 还原 dx [Cin, H, W] ----
    int k = static_cast<int>(kernel_size_);
    int s = static_cast<int>(stride_);
    int p = static_cast<int>(padding_);
    Tensor dx({in_channels_, static_cast<size_t>(H), static_cast<size_t>(W)});
    col2im(grad_col.data(), static_cast<int>(in_channels_), H, W,
           k, k, p, p, s, s,
           dx.data());

    // 累积到参数梯度（纯累积，不除 batch）
    weight_.add_grad_inplace(dw);
    bias_.add_grad_inplace(db);

    return mylib::result<Tensor>::success(std::move(dx));
}

const std::vector<Parameter*>& Conv2dOperator::parameters() {
    return parameters_;
}

std::string Conv2dOperator::type() const { return "conv2d"; }

mylib::result<void> Conv2dOperator::init_params(std::mt19937& rng) {
    if (in_channels_ == 0 || kernel_size_ == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "Conv2dOperator::init_params: 算子未配置");
    }
    // He 初始化（对 ReLU）：std = sqrt(2 / fan_in)，fan_in = in*k*k
    float fan_in = static_cast<float>(in_channels_ * kernel_size_ * kernel_size_);
    float std_val = std::sqrt(2.0f / fan_in);
    std::normal_distribution<float> dist(0.0f, std_val);
    auto& wval = weight_.value().values();
    for (auto& v : wval) {
        v = dist(rng);
    }
    // bias 归零
    auto& bval = bias_.value().values();
    std::fill(bval.begin(), bval.end(), 0.0f);
    return mylib::result<void>::success();
}

mylib::result<std::string> Conv2dOperator::serialize() const {
    return mylib::result<std::string>::success("{}");
}

mylib::result<void> Conv2dOperator::deserialize(const std::string& /*data*/) {
    return mylib::result<void>::success();
}

// ==============================================================================
// im2col 变换：将输入特征图 (C,H,W) 展开为列矩阵 (C*kH*kW, outH*outW)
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
                // 列缓冲行步长为 col_h*col_w（而非 col_w），缓冲区为 [K, col_h*col_w]
                int row_stride = col_h * col_w;
                for (int oh = 0; oh < col_h; ++oh) {
                    for (int ow = 0; ow < col_w; ++ow) {
                        int im_h = oh * stride_h + kh - pad_h;
                        int im_w = ow * stride_w + kw - pad_w;
                        float val = 0.0f;
                        if (im_h >= 0 && im_h < height && im_w >= 0 && im_w < width) {
                            val = data_im[(c * height + im_h) * width + im_w];
                        }
                        data_col[col_row * row_stride + oh * col_w + ow] = val;
                    }
                }
            }
        }
    }
}

// ==============================================================================
// col2im 逆变换：将梯度列矩阵还原为特征图梯度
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
                int row_stride = col_h * col_w;
                for (int oh = 0; oh < col_h; ++oh) {
                    for (int ow = 0; ow < col_w; ++ow) {
                        int im_h = oh * stride_h + kh - pad_h;
                        int im_w = ow * stride_w + kw - pad_w;
                        if (im_h >= 0 && im_h < height && im_w >= 0 && im_w < width) {
                            data_im[(c * height + im_h) * width + im_w] +=
                                data_col[col_row * row_stride + oh * col_w + ow];
                        }
                    }
                }
            }
        }
    }
}

// ------------------------------------------------------------------------------
// 静态注册算子
// ------------------------------------------------------------------------------
struct Conv2dRegistrar {
    Conv2dRegistrar() {
        registry::OperatorRegistry::register_operator("conv2d",
            []() { return std::make_unique<Conv2dOperator>(); });
    }
};

static Conv2dRegistrar conv2d_registrar;

} // namespace AI::neural_network::operators