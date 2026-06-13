// image_utils.h - YOLOv8图像预处理工具
// 提供图像预处理和后处理功能
//
// 功能：
// - 图像缩放和填充
// - 格式转换（HWC -> CHW）
// - 归一化
// - 检测结果绘制

#pragma once

#include <vector>
#include <tuple>
#include <algorithm>
#include <cmath>

#ifdef CV_FRAME_ENABLED
#include <opencv2/opencv.hpp>
#endif

namespace AI {
namespace network {
namespace compatible {
namespace yolov8 {
namespace utils {

// 预处理参数
struct preprocess_params {
    int target_size = 640;      // 目标尺寸
    bool normalize = true;      // 是否归一化
    float mean = 0.0f;          // 均值
    float std = 1.0f;           // 标准差
    bool to_rgb = true;         // BGR转RGB
    bool to_chw = true;         // HWC转CHW
};

// 预处理结果
struct preprocess_result {
    std::vector<float> tensor;  // 输出张量
    float scale;                // 缩放比例
    int pad_x;                  // X方向填充
    int pad_y;                  // Y方向填充
    int orig_w;                 // 原始宽度
    int orig_h;                 // 原始高度
};

#ifdef CV_FRAME_ENABLED

// 图像预处理（OpenCV版本）
inline preprocess_result preprocess_image(
    const cv::Mat& image,
    const preprocess_params& params = {}
) {
    preprocess_result result;
    result.orig_w = image.cols;
    result.orig_h = image.rows;
    
    // 计算缩放比例（保持宽高比）
    result.scale = static_cast<float>(params.target_size) / 
                   std::max(image.cols, image.rows);
    
    int new_w = static_cast<int>(image.cols * result.scale);
    int new_h = static_cast<int>(image.rows * result.scale);
    
    // 缩放图像
    cv::Mat resized;
    cv::resize(image, resized, cv::Size(new_w, new_h));
    
    // 计算填充
    result.pad_x = (params.target_size - new_w) / 2;
    result.pad_y = (params.target_size - new_h) / 2;
    
    // 创建正方形画布并填充
    cv::Mat padded = cv::Mat::zeros(params.target_size, params.target_size, CV_8UC3);
    resized.copyTo(padded(cv::Rect(result.pad_x, result.pad_y, new_w, new_h)));
    
    // 转换为张量
    int size = params.target_size * params.target_size;
    result.tensor.reserve(3 * size);
    
    // CHW格式
    for (int c = 0; c < 3; ++c) {
        int src_c = params.to_rgb ? (2 - c) : c;
        for (int h = 0; h < params.target_size; ++h) {
            for (int w = 0; w < params.target_size; ++w) {
                float val = static_cast<float>(padded.at<cv::Vec3b>(h, w)[src_c]);
                if (params.normalize) {
                    val = (val / 255.0f - params.mean) / params.std;
                }
                result.tensor.push_back(val);
            }
        }
    }
    
    return result;
}

// 绘制检测结果
inline void draw_detections(
    cv::Mat& image,
    const std::vector<struct layers::detection>& detections,
    float scale,
    int pad_x,
    int pad_y,
    const std::vector<std::string>& class_names = {},
    float conf_threshold = 0.25f
) {
    for (const auto& det : detections) {
        if (det.confidence < conf_threshold) continue;
        
        // 将坐标从模型空间转换回原图空间
        float x1 = (det.x - det.w / 2 - pad_x) / scale;
        float y1 = (det.y - det.h / 2 - pad_y) / scale;
        float x2 = (det.x + det.w / 2 - pad_x) / scale;
        float y2 = (det.y + det.h / 2 - pad_y) / scale;
        
        // 裁剪到图像范围
        x1 = std::max(0.0f, std::min(x1, static_cast<float>(image.cols)));
        y1 = std::max(0.0f, std::min(y1, static_cast<float>(image.rows)));
        x2 = std::max(0.0f, std::min(x2, static_cast<float>(image.cols)));
        y2 = std::max(0.0f, std::min(y2, static_cast<float>(image.rows)));
        
        // 生成颜色
        int color_idx = det.class_id % 10;
        cv::Scalar color(255 * (color_idx & 1), 
                        255 * ((color_idx >> 1) & 1), 
                        255 * ((color_idx >> 2) & 1));
        
        // 绘制边界框
        cv::rectangle(image, 
                     cv::Point(static_cast<int>(x1), static_cast<int>(y1)),
                     cv::Point(static_cast<int>(x2), static_cast<int>(y2)),
                     color, 2);
        
        // 绘制标签
        std::string label;
        if (det.class_id >= 0 && det.class_id < static_cast<int>(class_names.size())) {
            label = class_names[det.class_id];
        } else {
            label = std::to_string(det.class_id);
        }
        label += " " + std::to_string(static_cast<int>(det.confidence * 100)) + "%";
        
        int baseline = 0;
        cv::Size label_size = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX, 0.6, 1, &baseline);
        
        cv::rectangle(image,
                     cv::Point(static_cast<int>(x1), static_cast<int>(y1) - label_size.height - 5),
                     cv::Point(static_cast<int>(x1) + label_size.width, static_cast<int>(y1)),
                     color, -1);
        
        cv::putText(image, label,
                   cv::Point(static_cast<int>(x1), static_cast<int>(y1) - 3),
                   cv::FONT_HERSHEY_SIMPLEX, 0.6, cv::Scalar(255, 255, 255), 1);
    }
}

// 保存检测结果图像
inline void save_result(
    const cv::Mat& image,
    const std::vector<struct layers::detection>& detections,
    float scale,
    int pad_x,
    int pad_y,
    const std::string& output_path,
    const std::vector<std::string>& class_names = {}
) {
    cv::Mat result = image.clone();
    draw_detections(result, detections, scale, pad_x, pad_y, class_names);
    cv::imwrite(output_path, result);
}

#endif // CV_FRAME_ENABLED

// 纯C++版本的预处理（无OpenCV依赖）
inline std::vector<float> preprocess_tensor(
    const std::vector<float>& image_data,
    int orig_w,
    int orig_h,
    int target_size,
    float& scale,
    int& pad_x,
    int& pad_y
) {
    // 计算缩放比例
    scale = static_cast<float>(target_size) / std::max(orig_w, orig_h);
    
    int new_w = static_cast<int>(orig_w * scale);
    int new_h = static_cast<int>(orig_h * scale);
    
    pad_x = (target_size - new_w) / 2;
    pad_y = (target_size - new_h) / 2;
    
    // 创建输出张量
    std::vector<float> output(3 * target_size * target_size, 0.0f);
    
    // 双线性插值缩放
    for (int c = 0; c < 3; ++c) {
        for (int y = 0; y < new_h; ++y) {
            for (int x = 0; x < new_w; ++x) {
                // 计算原图坐标
                float src_x = x / scale;
                float src_y = y / scale;
                
                int x0 = std::min(static_cast<int>(src_x), orig_w - 1);
                int y0 = std::min(static_cast<int>(src_y), orig_h - 1);
                int x1 = std::min(x0 + 1, orig_w - 1);
                int y1 = std::min(y0 + 1, orig_h - 1);
                
                float dx = src_x - x0;
                float dy = src_y - y0;
                
                // 双线性插值
                int idx00 = c * orig_h * orig_w + y0 * orig_w + x0;
                int idx01 = c * orig_h * orig_w + y0 * orig_w + x1;
                int idx10 = c * orig_h * orig_w + y1 * orig_w + x0;
                int idx11 = c * orig_h * orig_w + y1 * orig_w + x1;
                
                float val = (1.0f - dx) * (1.0f - dy) * image_data[idx00] +
                           dx * (1.0f - dy) * image_data[idx01] +
                           (1.0f - dx) * dy * image_data[idx10] +
                           dx * dy * image_data[idx11];
                
                // 写入输出（CHW格式）
                int out_idx = c * target_size * target_size + 
                             (y + pad_y) * target_size + (x + pad_x);
                output[out_idx] = val;
            }
        }
    }
    
    return output;
}

// 坐标转换：模型空间 -> 原图空间
inline std::tuple<float, float, float, float> model_to_image_coords(
    float x, float y, float w, float h,
    float scale, int pad_x, int pad_y
) {
    float x1 = (x - w / 2 - pad_x) / scale;
    float y1 = (y - h / 2 - pad_y) / scale;
    float x2 = (x + w / 2 - pad_x) / scale;
    float y2 = (y + h / 2 - pad_y) / scale;
    
    return {x1, y1, x2, y2};
}

// 坐标转换：原图空间 -> 模型空间
inline std::tuple<float, float, float, float> image_to_model_coords(
    float x1, float y1, float x2, float y2,
    float scale, int pad_x, int pad_y
) {
    float x = (x1 + x2) / 2 * scale + pad_x;
    float y = (y1 + y2) / 2 * scale + pad_y;
    float w = (x2 - x1) * scale;
    float h = (y2 - y1) * scale;
    
    return {x, y, w, h};
}

} // namespace utils
} // namespace yolov8
} // namespace compatible
} // namespace network
} // namespace AI
