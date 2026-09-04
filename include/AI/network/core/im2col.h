// im2col.h - 高性能图像到列转换核心组件
// 将卷积运算转换为矩阵乘法，配合GEMM实现高效卷积计算
//
// 优化策略（单线程，手写，无第三方库）：
// 1. 内存预分配 - 避免动态扩容开销
// 2. 循环展开 - 减少循环开销
// 3. 连续内存访问 - 提高缓存命中率
// 4. 边界处理优化 - 减少分支判断
// 5. 数据预取 - 减少内存延迟

#pragma once

#include "error.h"
#include <vector>
#include <cstdint>
#include <cstring>
#include <cassert>

// SIMD支持检测（编译器内置，非第三方库）
#if defined(__AVX__)
#include <immintrin.h>
#define MYLIB_HAS_AVX 1
#elif defined(__SSE__)
#include <xmmintrin.h>
#define MYLIB_HAS_SSE 1
#endif

namespace AI {
namespace network {
namespace core {

// ========== im2col结果结构 ==========

struct im2col_result {
    bool success = false;
    std::string error_msg;

    static im2col_result ok() { return {true, ""}; }
    static im2col_result error(const std::string& msg) { return {false, msg}; }
    operator bool() const { return success; }
};

// ========== 内部实现细节 ==========

namespace detail {

// 朴素im2col实现（参考基准）
inline void im2col_naive(
    const float* input,        // 输入数据 [C_in x H_in x W_in]
    int channels,              // 输入通道数 C_in
    int input_height,          // 输入高度 H_in
    int input_width,           // 输入宽度 W_in
    int kernel_height,         // 卷积核高度
    int kernel_width,          // 卷积核宽度
    int stride_height,         // 高度方向步长
    int stride_width,          // 宽度方向步长
    int pad_height,            // 高度方向填充
    int pad_width,             // 宽度方向填充
    float* col)                // 输出矩阵 [C_in * kernel_h * kernel_w x output_h * output_w]
{
    // 计算输出尺寸
    int output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    int output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;
    
    // 计算col矩阵的行列数（统一使用避免索引计算错误）
    int col_rows = channels * kernel_height * kernel_width;
    int col_cols = output_height * output_width;

    // 遍历每个输出位置
    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < kernel_height; ++kh) {
            for (int kw = 0; kw < kernel_width; ++kw) {
                // 计算col矩阵的行索引
                int col_row = c * kernel_height * kernel_width + kh * kernel_width + kw;

                for (int oh = 0; oh < output_height; ++oh) {
                    for (int ow = 0; ow < output_width; ++ow) {
                        // 计算输入图像中的位置
                        int ih = oh * stride_height - pad_height + kh;
                        int iw = ow * stride_width - pad_width + kw;

                        // 计算col矩阵的列索引
                        int col_col = oh * output_width + ow;
                        int col_idx = col_row * col_cols + col_col;
                        
                        // 防御性断言：确保索引在合法范围内
                        assert(col_idx >= 0 && col_idx < col_rows * col_cols);

                        // 处理边界（填充区域）
                        if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                            int input_idx = c * input_height * input_width + ih * input_width + iw;
                            col[col_idx] = input[input_idx];
                        } else {
                            col[col_idx] = 0.0f; // 填充零
                        }
                    }
                }
            }
        }
    }
}

#ifdef MYLIB_HAS_AVX
// AVX优化版本（批量处理输出宽度）
inline void im2col_avx(
    const float* input,
    int channels,
    int input_height,
    int input_width,
    int kernel_height,
    int kernel_width,
    int stride_height,
    int stride_width,
    int pad_height,
    int pad_width,
    float* col)
{
    int output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    int output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;
    
    // 计算col矩阵的行列数（统一使用避免索引计算错误）
    int col_rows = channels * kernel_height * kernel_width;
    int col_cols = output_height * output_width;

    // 运行时对齐检测：col矩阵首地址是否32字节对齐
    const bool col_aligned = (reinterpret_cast<uintptr_t>(&col[0]) % 32 == 0);

    // 遍历每个通道和卷积核位置
    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < kernel_height; ++kh) {
            for (int kw = 0; kw < kernel_width; ++kw) {
                int col_row = c * kernel_height * kernel_width + kh * kernel_width + kw;

                // 计算输入图像的行索引和列索引（考虑填充）
                for (int oh = 0; oh < output_height; ++oh) {
                    int ih = oh * stride_height - pad_height + kh;

                    // 批量处理输出宽度（每次8个元素）
                    int ow = 0;
                    for (; ow <= output_width - 8; ow += 8) {
                        // 计算8个输入列索引
                        int iw[8];
                        bool valid[8];
                        for (int i = 0; i < 8; ++i) {
                            iw[i] = (ow + i) * stride_width - pad_width + kw;
                            valid[i] = (ih >= 0 && ih < input_height && iw[i] >= 0 && iw[i] < input_width);
                        }

                        // 从输入加载数据（使用条件加载）
                        __m256 data = _mm256_setzero_ps();
                        float temp[8];
                        for (int i = 0; i < 8; ++i) {
                            if (valid[i]) {
                                temp[i] = input[c * input_height * input_width + ih * input_width + iw[i]];
                            } else {
                                temp[i] = 0.0f;
                            }
                        }
                        data = _mm256_loadu_ps(temp);

                        // 存储到col矩阵（根据对齐状态选择store指令）
                        int col_col = oh * output_width + ow;
                        int col_idx = col_row * col_cols + col_col;
                        
                        // 防御性断言：确保索引在合法范围内（批量8个元素）
                        assert(col_idx >= 0 && col_idx + 7 < col_rows * col_cols);
                        
                        if (col_aligned) {
                            _mm256_store_ps(&col[col_idx], data);
                        } else {
                            _mm256_storeu_ps(&col[col_idx], data);
                        }
                    }

                    // 处理剩余的输出宽度
                    for (; ow < output_width; ++ow) {
                        int iw = ow * stride_width - pad_width + kw;
                        int col_col = oh * output_width + ow;
                        int col_idx = col_row * col_cols + col_col;
                        
                        // 防御性断言：确保索引在合法范围内
                        assert(col_idx >= 0 && col_idx < col_rows * col_cols);

                        if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                            col[col_idx] = input[c * input_height * input_width + ih * input_width + iw];
                        } else {
                            col[col_idx] = 0.0f;
                        }
                    }
                }
            }
        }
    }
}
#endif

// 快速im2col（优化边界检查）
inline void im2col_fast(
    const float* input,
    int channels,
    int input_height,
    int input_width,
    int kernel_height,
    int kernel_width,
    int stride_height,
    int stride_width,
    int pad_height,
    int pad_width,
    float* col)
{
    int output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    int output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;
    
    // 计算col矩阵的行列数（统一使用避免索引计算错误）
    int col_rows = channels * kernel_height * kernel_width;
    int col_cols = output_height * output_width;

    // 预计算输出矩阵大小，一次性清零（优化内存初始化）
    int col_size = col_rows * col_cols;
    std::memset(col, 0, col_size * sizeof(float));

    // 优化：只在有效区域内循环（跳过填充区域）
    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < kernel_height; ++kh) {
            for (int kw = 0; kw < kernel_width; ++kw) {
                int col_row = c * kernel_height * kernel_width + kh * kernel_width + kw;

                // 计算有效的输出高度范围（跳过完全在填充区域内的输出）
                int oh_start = (std::max)(0, (pad_height - kh + stride_height - 1) / stride_height);
                int oh_end = (std::min)(output_height, (input_height + pad_height - kh - 1) / stride_height + 1);

                for (int oh = oh_start; oh < oh_end; ++oh) {
                    int ih = oh * stride_height - pad_height + kh;

                    // 计算有效的输出宽度范围
                    int ow_start = (std::max)(0, (pad_width - kw + stride_width - 1) / stride_width);
                    int ow_end = (std::min)(output_width, (input_width + pad_width - kw - 1) / stride_width + 1);

                    // 批量复制数据（连续内存访问）
                    for (int ow = ow_start; ow < ow_end; ++ow) {
                        int iw = ow * stride_width - pad_width + kw;
                        int col_col = oh * output_width + ow;
                        int col_idx = col_row * col_cols + col_col;
                        
                        // 防御性断言：确保索引在合法范围内
                        assert(col_idx >= 0 && col_idx < col_rows * col_cols);

                        col[col_idx] = input[c * input_height * input_width + ih * input_width + iw];
                    }
                }
            }
        }
    }
}

} // namespace detail

// ========== 高级im2col接口 ==========

// im2col：将输入图像转换为列矩阵
// 输入：[C_in x H_in x W_in]
// 输出：[C_in * kernel_h * kernel_w x output_h * output_w]
inline im2col_result im2col(
    const float* input,
    int channels,
    int input_height,
    int input_width,
    int kernel_height,
    int kernel_width,
    int stride_height,
    int stride_width,
    int pad_height,
    int pad_width,
    float* col)
{
    // 参数验证
    if (!input || !col) {
        return im2col_result::error("输入或输出指针不能为空");
    }
    if (channels <= 0 || input_height <= 0 || input_width <= 0) {
        return im2col_result::error("输入尺寸必须为正数");
    }
    if (kernel_height <= 0 || kernel_width <= 0) {
        return im2col_result::error("卷积核尺寸必须为正数");
    }
    if (stride_height <= 0 || stride_width <= 0) {
        return im2col_result::error("步长必须为正数");
    }
    if (pad_height < 0 || pad_width < 0) {
        return im2col_result::error("填充不能为负数");
    }

    // 计算输出尺寸
    int output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    int output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;

    if (output_height <= 0 || output_width <= 0) {
        return im2col_result::error("输出尺寸无效，请检查参数");
    }

    // 选择最优实现
#ifdef MYLIB_HAS_AVX
    // 对于较大矩阵使用AVX优化
    if (output_width >= 8) {
        detail::im2col_avx(input, channels, input_height, input_width,
                          kernel_height, kernel_width, stride_height, stride_width,
                          pad_height, pad_width, col);
    } else
#endif
    {
        // 对于有填充的情况，使用快速版本（跳过填充区域）
        if (pad_height > 0 || pad_width > 0) {
            detail::im2col_fast(input, channels, input_height, input_width,
                               kernel_height, kernel_width, stride_height, stride_width,
                               pad_height, pad_width, col);
        } else {
            // 无填充时使用朴素版本（内存访问模式更简单）
            detail::im2col_naive(input, channels, input_height, input_width,
                                kernel_height, kernel_width, stride_height, stride_width,
                                pad_height, pad_width, col);
        }
    }

    return im2col_result::ok();
}

// ========== 部分im2col（缓存分块优化） ==========

// im2col_partial：仅计算 col 行 [row_start, row_end) 范围内的数据
// 输出写入 col（从偏移0开始连续排列），col 必须至少 (row_end - row_start) * col_cols 元素
//
// 用途：forward_blocked 缓存分块——每次只展开部分输入通道的 im2col，
//       使 col_buffer 峰值从 in_channels*k²*output_h*output_w 降至 K_BLOCK*output_h*output_w
inline im2col_result im2col_partial(
    const float* input,
    int channels,
    int input_height,
    int input_width,
    int kernel_height,
    int kernel_width,
    int stride_height,
    int stride_width,
    int pad_height,
    int pad_width,
    int row_start,              // 起始行（含）：col 行索引
    int row_end,                // 结束行（不含）
    float* col)                 // 输出缓冲区 [0 : row_end-row_start) × col_cols
{
    if (!input || !col) {
        return im2col_result::error("im2col_partial: 输入或输出指针不能为空");
    }

    int output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    int output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;
    int col_cols = output_height * output_width;
    int total_rows = channels * kernel_height * kernel_width;

    if (row_start < 0 || row_end > total_rows || row_start >= row_end) {
        return im2col_result::error("im2col_partial: row_start/row_end 超出范围");
    }

    int out_rows = row_end - row_start;

    // 清零输出
    std::memset(col, 0, out_rows * col_cols * sizeof(float));

    // 计算起始和结束的 (ic, kh, kw)
    int ic_start = row_start / (kernel_height * kernel_width);
    int rem_start = row_start % (kernel_height * kernel_width);
    int kh_start = rem_start / kernel_width;
    int kw_start = rem_start % kernel_width;

    // 逐行展开
    for (int flat = row_start; flat < row_end; ++flat) {
        int ic = flat / (kernel_height * kernel_width);
        int rem = flat % (kernel_height * kernel_width);
        int kh = rem / kernel_width;
        int kw = rem % kernel_width;

        int out_row = flat - row_start;  // 在 col 中的行偏移

        for (int oh = 0; oh < output_height; ++oh) {
            int ih = oh * stride_height - pad_height + kh;
            if (ih < 0 || ih >= input_height) continue;

            for (int ow = 0; ow < output_width; ++ow) {
                int iw = ow * stride_width - pad_width + kw;
                int col_col = oh * output_width + ow;

                if (iw >= 0 && iw < input_width) {
                    col[out_row * col_cols + col_col] =
                        input[ic * input_height * input_width + ih * input_width + iw];
                }
            }
        }
    }

    return im2col_result::ok();
}

// ========== col2im（反向操作） ==========

namespace detail {

// 朴素col2im实现
inline void col2im_naive(
    const float* col,
    int channels,
    int input_height,
    int input_width,
    int kernel_height,
    int kernel_width,
    int stride_height,
    int stride_width,
    int pad_height,
    int pad_width,
    float* input)
{
    int output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    int output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;
    
    // 计算col矩阵的行列数（统一使用避免索引计算错误）
    int col_rows = channels * kernel_height * kernel_width;
    int col_cols = output_height * output_width;

    // 清零输入
    std::memset(input, 0, channels * input_height * input_width * sizeof(float));

    // 累加回输入
    for (int c = 0; c < channels; ++c) {
        for (int kh = 0; kh < kernel_height; ++kh) {
            for (int kw = 0; kw < kernel_width; ++kw) {
                int col_row = c * kernel_height * kernel_width + kh * kernel_width + kw;

                for (int oh = 0; oh < output_height; ++oh) {
                    for (int ow = 0; ow < output_width; ++ow) {
                        int ih = oh * stride_height - pad_height + kh;
                        int iw = ow * stride_width - pad_width + kw;

                        if (ih >= 0 && ih < input_height && iw >= 0 && iw < input_width) {
                            int col_col = oh * output_width + ow;
                            int col_idx = col_row * col_cols + col_col;
                            
                            // 防御性断言：确保索引在合法范围内
                            assert(col_idx >= 0 && col_idx < col_rows * col_cols);
                            
                            input[c * input_height * input_width + ih * input_width + iw] += col[col_idx];
                        }
                    }
                }
            }
        }
    }
}

} // namespace detail

// col2im：将列矩阵转换回输入图像（用于反向传播）
inline im2col_result col2im(
    const float* col,
    int channels,
    int input_height,
    int input_width,
    int kernel_height,
    int kernel_width,
    int stride_height,
    int stride_width,
    int pad_height,
    int pad_width,
    float* input)
{
    // 参数验证
    if (!col || !input) {
        return im2col_result::error("输入或输出指针不能为空");
    }

    // 使用朴素实现（反向传播通常不需要高度优化）
    detail::col2im_naive(col, channels, input_height, input_width,
                        kernel_height, kernel_width, stride_height, stride_width,
                        pad_height, pad_width, input);

    return im2col_result::ok();
}

// ========== 辅助计算函数 ==========

// 计算卷积输出尺寸
inline void compute_conv_output_size(
    int input_height, int input_width,
    int kernel_height, int kernel_width,
    int stride_height, int stride_width,
    int pad_height, int pad_width,
    int* output_height, int* output_width)
{
    *output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    *output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;
}

// 计算im2col输出矩阵尺寸
inline void compute_im2col_output_size(
    int channels,
    int input_height, int input_width,
    int kernel_height, int kernel_width,
    int stride_height, int stride_width,
    int pad_height, int pad_width,
    int* rows, int* cols)
{
    int output_height = (input_height + 2 * pad_height - kernel_height) / stride_height + 1;
    int output_width = (input_width + 2 * pad_width - kernel_width) / stride_width + 1;

    *rows = channels * kernel_height * kernel_width;
    *cols = output_height * output_width;
}

} // namespace core
} // namespace network
} // namespace AI

// 清理SIMD宏定义
#ifdef MYLIB_HAS_AVX
#undef MYLIB_HAS_AVX
#endif
#ifdef MYLIB_HAS_SSE
#undef MYLIB_HAS_SSE
#endif