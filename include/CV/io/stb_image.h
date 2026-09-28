#pragma once

// stb_image IO 工具 —— 轻量 load/save 封装
// 依赖 stb_image（include/stb_image.h），不需要 opencv highgui

#include <string>
#include <filesystem>
#include <opencv2/core.hpp>
#include "CV/error.h"
#include "mylib/result.hpp"

namespace CV::io {

// 加载图片为 cv::Mat
// desired_channels: 0=原通道数, 3=BGR, 4=BGRA
mylib::result<cv::Mat, cv_error> load_image(
    const std::filesystem::path& path, int desired_channels = 4);

// 保存 cv::Mat 到文件（依赖 stb_image_write，支持 png/jpg/jpeg/bmp，jpg 质量 95）
// 输入应为 BGR(3通道) / BGRA(4通道) 的 8 位图，其余深度会做饱和转换
mylib::result<bool, cv_error> save_image(
    const cv::Mat& image, const std::filesystem::path& path);

} // namespace CV::io
