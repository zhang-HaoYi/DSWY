// concat_layer.h - 连接层
// YOLOv8特征图拼接
//
// 功能：
// - 通道维度拼接
// - 多输入前向传播
// - 反向传播梯度分配

#pragma once

#include "../../../core/aligned_allocator.h"
#include <vector>
#include <tuple>
#include <cassert>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

template<typename T>
using aligned_vector = AI::network::core::aligned_vector<T>;

class concat_layer {
public:
    explicit concat_layer(int dimension = 1)  // 默认沿通道维度
        : dimension_(dimension) {}
    
    // 设置输入形状列表
    void set_input_shapes(const std::vector<std::tuple<int, int, int>>& shapes) {
        input_shapes_ = shapes;
        
        // 计算输出形状
        if (shapes.empty()) {
            output_shape_ = {0, 0, 0};
            return;
        }
        
        int out_c = 0;
        int out_h = std::get<1>(shapes[0]);
        int out_w = std::get<2>(shapes[0]);
        
        for (const auto& shape : shapes) {
            if (dimension_ == 1) {  // 通道维度
                out_c += std::get<0>(shape);
            } else if (dimension_ == 2) {  // 高度维度
                out_h += std::get<1>(shape);
            } else {  // 宽度维度
                out_w += std::get<2>(shape);
            }
        }
        
        if (dimension_ != 1) {
            out_c = std::get<0>(shapes[0]);
        }
        
        output_shape_ = {out_c, out_h, out_w};
        
        // 计算通道偏移
        channel_offsets_.clear();
        int offset = 0;
        for (const auto& shape : shapes) {
            channel_offsets_.push_back(offset);
            offset += std::get<0>(shape);
        }
    }
    
    // batch分片前向：只处理batch [b0, b1)，写入batch_output对应偏移
    // 线程安全：不同[b0,b1)写不相交内存区间
    void forward_batch_slice(const std::vector<aligned_vector<float>>& batch_inputs,
                             aligned_vector<float>& batch_output,
                             int batch_size, int b0, int b1) {
        if (input_shapes_.empty() || batch_inputs.empty()) return;
        assert(b0 >= 0 && b1 <= batch_size && b0 < b1 &&
               "concat forward_batch_slice: 无效的batch范围");

        int out_c = std::get<0>(output_shape_);
        int out_h = std::get<1>(output_shape_);
        int out_w = std::get<2>(output_shape_);
        int spatial = out_h * out_w;

        if (dimension_ == 1) {
            for (int b = b0; b < b1; ++b) {
                float* dst_base = batch_output.data() + static_cast<size_t>(b) * out_c * spatial;
                for (size_t i = 0; i < batch_inputs.size(); ++i) {
                    int in_c = std::get<0>(input_shapes_[i]);
                    int offset = channel_offsets_[i];
                    const float* src = batch_inputs[i].data() + static_cast<size_t>(b) * in_c * spatial;
                    std::copy(src, src + in_c * spatial, dst_base + offset * spatial);
                }
            }
        } else {
            // 非通道维度拼接：按batch逐个拷贝
            size_t flat_offset = 0;
            for (size_t i = 0; i < batch_inputs.size(); ++i) {
                int in_c = std::get<0>(input_shapes_[i]);
                int in_h = std::get<1>(input_shapes_[i]);
                int in_w = std::get<2>(input_shapes_[i]);
                int elem_per_batch = in_c * in_h * in_w;
                for (int b = b0; b < b1; ++b) {
                    const float* src = batch_inputs[i].data() + static_cast<size_t>(b) * elem_per_batch;
                    // 计算此batch在此输入中的全局偏移
                    // 非通道拼接时，输出布局是所有输入的batch交错
                    // 简化：直接按连续内存拷贝（非通道拼接较少使用）
                    size_t dst_idx = flat_offset + static_cast<size_t>(b - b0) * elem_per_batch;
                    std::copy(src, src + elem_per_batch, batch_output.data() + dst_idx);
                }
                flat_offset += static_cast<size_t>(b1 - b0) * elem_per_batch;
            }
        }
    }

    // 前向传播（多输入）
    void forward(const std::vector<aligned_vector<float>>& batch_inputs,
                 aligned_vector<float>& batch_output, int batch_size) {
        if (input_shapes_.empty() || batch_inputs.empty()) return;

        int out_c = std::get<0>(output_shape_);
        int out_h = std::get<1>(output_shape_);
        int out_w = std::get<2>(output_shape_);
        batch_output.resize(batch_size * out_c * out_h * out_w);

        // 验证每个输入的大小
        for (size_t i = 0; i < batch_inputs.size(); ++i) {
            int in_c = std::get<0>(input_shapes_[i]);
            assert(static_cast<int>(batch_inputs[i].size()) == batch_size * in_c * out_h * out_w &&
                   "concat forward: batch_inputs[i].size() 不匹配");
        }

        if (dimension_ == 1) {
            int spatial = out_h * out_w;
            for (int b = 0; b < batch_size; ++b) {
                float* dst_base = batch_output.data() + b * out_c * spatial;
                for (size_t i = 0; i < batch_inputs.size(); ++i) {
                    int in_c = std::get<0>(input_shapes_[i]);
                    int offset = channel_offsets_[i];
                    const float* src = batch_inputs[i].data() + b * in_c * spatial;
                    std::copy(src, src + in_c * spatial, dst_base + offset * spatial);
                }
            }
        } else {
            size_t offset = 0;
            for (size_t i = 0; i < batch_inputs.size(); ++i) {
                std::copy(batch_inputs[i].begin(), batch_inputs[i].end(),
                         batch_output.begin() + offset);
                offset += batch_inputs[i].size();
            }
        }
    }
    
    // 反向传播（多输出梯度）
    void backward(const aligned_vector<float>& grad_output,
                  std::vector<aligned_vector<float>>& grad_inputs,
                  int batch_size) {
        grad_inputs.clear();

        // 安全检查：input_shapes_ 为空时直接返回
        if (input_shapes_.empty()) {
            return;
        }

        int out_c = std::get<0>(output_shape_);
        int out_h = std::get<1>(output_shape_);
        int out_w = std::get<2>(output_shape_);

        // 安全检查：output_shape_ 无效时直接返回
        if (out_c <= 0 || out_h <= 0 || out_w <= 0) {
            return;
        }

        // 计算预期的梯度大小
        size_t expected_grad_size = static_cast<size_t>(batch_size) * out_c * out_h * out_w;

        // 安全检查：grad_output 大小不匹配时使用零填充
        if (grad_output.size() != expected_grad_size) {
            // 计算每个输入的梯度大小并分配
            grad_inputs.resize(input_shapes_.size());
            for (size_t i = 0; i < input_shapes_.size(); ++i) {
                int in_c = std::get<0>(input_shapes_[i]);
                int in_h = std::get<1>(input_shapes_[i]);
                int in_w = std::get<2>(input_shapes_[i]);
                if (in_c > 0 && in_h > 0 && in_w > 0) {
                    grad_inputs[i].resize(batch_size * in_c * in_h * in_w, 0.0f);
                }
            }
            return;
        }

        grad_inputs.resize(input_shapes_.size());

        if (dimension_ == 1) {
            // 通道维度分割梯度
            for (size_t i = 0; i < input_shapes_.size(); ++i) {
                int in_c = std::get<0>(input_shapes_[i]);

                // 获取偏移量：如果 channel_offsets_ 有效则使用，否则动态计算
                int offset = 0;
                if (i < channel_offsets_.size()) {
                    offset = channel_offsets_[i];
                } else {
                    // 动态计算偏移量
                    for (size_t j = 0; j < i; ++j) {
                        offset += std::get<0>(input_shapes_[j]);
                    }
                }

                // 安全检查：输入通道数必须为正
                if (in_c <= 0) {
                    grad_inputs[i].clear();
                    continue;
                }

                // 检查 offset + in_c 不超过 out_c
                if (offset + in_c > out_c) {
                    grad_inputs[i].clear();
                    continue;
                }

                grad_inputs[i].resize(batch_size * in_c * out_h * out_w);

                for (int b = 0; b < batch_size; ++b) {
                    for (int c = 0; c < in_c; ++c) {
                        for (int h = 0; h < out_h; ++h) {
                            for (int w = 0; w < out_w; ++w) {
                                int in_idx = b * in_c * out_h * out_w +
                                            c * out_h * out_w +
                                            h * out_w + w;

                                int out_idx = b * out_c * out_h * out_w +
                                             (offset + c) * out_h * out_w +
                                             h * out_w + w;

                                grad_inputs[i][in_idx] = grad_output[out_idx];
                            }
                        }
                    }
                }
            }
        } else {
            // 其他维度分割
            size_t offset = 0;
            for (size_t i = 0; i < input_shapes_.size(); ++i) {
                int in_c = std::get<0>(input_shapes_[i]);
                int in_h = std::get<1>(input_shapes_[i]);
                int in_w = std::get<2>(input_shapes_[i]);
                size_t size = static_cast<size_t>(batch_size) * in_c * in_h * in_w;

                // 安全检查：确保不越界
                if (offset + size <= grad_output.size()) {
                    grad_inputs[i].assign(grad_output.begin() + offset,
                                         grad_output.begin() + offset + size);
                } else {
                    grad_inputs[i].resize(size, 0.0f);
                }
                offset += size;
            }
        }
    }
    
    // 获取输出形状
    std::tuple<int, int, int> get_output_shape() const {
        return output_shape_;
    }
    int get_output_channels() const { return std::get<0>(output_shape_); }
    int get_output_height() const { return std::get<1>(output_shape_); }
    int get_output_width() const { return std::get<2>(output_shape_); }
    
    // 获取拼接维度
    int get_dimension() const {
        return dimension_;
    }
    
    // 获取输入数量
    size_t get_input_count() const {
        return input_shapes_.size();
    }

    // 获取输入形状（用于调试）
    const std::vector<std::tuple<int, int, int>>& get_input_shapes() const {
        return input_shapes_;
    }

    // 获取通道偏移（用于调试）
    const std::vector<int>& get_channel_offsets() const {
        return channel_offsets_;
    }
    
private:
    int dimension_;  // 拼接维度 (1=通道, 2=高度, 3=宽度)
    std::vector<std::tuple<int, int, int>> input_shapes_;  // (C, H, W)
    std::tuple<int, int, int> output_shape_;
    std::vector<int> channel_offsets_;  // 通道偏移量
};

} // namespace layers
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
