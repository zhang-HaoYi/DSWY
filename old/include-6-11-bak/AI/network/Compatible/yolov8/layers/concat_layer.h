// concat_layer.h - 连接层
// YOLOv8特征图拼接
//
// 功能：
// - 通道维度拼接
// - 多输入前向传播
// - 反向传播梯度分配

#pragma once

#include <vector>
#include <tuple>

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace layers {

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
    
    // 前向传播（多输入）
    void forward(const std::vector<std::vector<float>>& batch_inputs,
                 std::vector<float>& batch_output, int batch_size) {
        if (input_shapes_.empty() || batch_inputs.empty()) {
            return;
        }
        
        int out_c = std::get<0>(output_shape_);
        int out_h = std::get<1>(output_shape_);
        int out_w = std::get<2>(output_shape_);
        
        batch_output.resize(batch_size * out_c * out_h * out_w);
        
        if (dimension_ == 1) {
            // 通道维度拼接
            for (size_t i = 0; i < batch_inputs.size(); ++i) {
                int in_c = std::get<0>(input_shapes_[i]);
                int offset = channel_offsets_[i];
                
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
                                
                                batch_output[out_idx] = batch_inputs[i][in_idx];
                            }
                        }
                    }
                }
            }
        } else {
            // 其他维度拼接（简化实现）
            size_t offset = 0;
            for (size_t i = 0; i < batch_inputs.size(); ++i) {
                std::copy(batch_inputs[i].begin(), batch_inputs[i].end(),
                         batch_output.begin() + offset);
                offset += batch_inputs[i].size();
            }
        }
    }
    
    // 反向传播（多输出梯度）
    void backward(const std::vector<float>& grad_output,
                  std::vector<std::vector<float>>& grad_inputs, 
                  int batch_size) {
        grad_inputs.resize(input_shapes_.size());
        
        int out_c = std::get<0>(output_shape_);
        int out_h = std::get<1>(output_shape_);
        int out_w = std::get<2>(output_shape_);
        
        if (dimension_ == 1) {
            // 通道维度分割梯度
            for (size_t i = 0; i < input_shapes_.size(); ++i) {
                int in_c = std::get<0>(input_shapes_[i]);
                int offset = channel_offsets_[i];
                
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
                size_t size = batch_size * std::get<0>(input_shapes_[i]) * 
                             std::get<1>(input_shapes_[i]) * 
                             std::get<2>(input_shapes_[i]);
                grad_inputs[i].assign(grad_output.begin() + offset,
                                     grad_output.begin() + offset + size);
                offset += size;
            }
        }
    }
    
    // 获取输出形状
    std::tuple<int, int, int> get_output_shape() const {
        return output_shape_;
    }
    
    // 获取拼接维度
    int get_dimension() const {
        return dimension_;
    }
    
    // 获取输入数量
    size_t get_input_count() const {
        return input_shapes_.size();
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
