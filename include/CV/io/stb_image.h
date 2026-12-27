#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


// stb_image IO 工具 —— 轻量 load/save 封装
// 依赖 stb_image（include/stb_image.h），不需要 opencv highgui

#include <string>
#include <filesystem>
#include <opencv2/core.hpp>
#include "CV/error.h"
#include "dswy/result.hpp"

namespace CV::io {

// 加载图片为 cv::Mat
// desired_channels: 0=原通道数, 3=BGR, 4=BGRA
DSWY_API dswy::result<cv::Mat, cv_error> load_image(
    const std::filesystem::path& path, int desired_channels = 4);

// 保存 cv::Mat 到文件（依赖 stb_image_write，支持 png/jpg/jpeg/bmp，jpg 质量 95）
// 输入应为 BGR(3通道) / BGRA(4通道) 的 8 位图，其余深度会做饱和转换
DSWY_API dswy::result<bool, cv_error> save_image(
    const cv::Mat& image, const std::filesystem::path& path);

} // namespace CV::io
