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


/**
 * @file image_concepts.h
 * @brief cv-frame图像容器Concept定义
 *
 * 定义ReadableImage和ContiguousImage两层concept，
 * 支持任意STL容器和自定义帧类型。
 */

#include <concepts>
#include <cstddef>

namespace CV {

// 基础读取Concept - 统一为函数调用语义
template<typename T, typename Pixel>
concept ReadableImage = requires(T img, int r, int c) {
    { img.rows() } -> std::convertible_to<int>;
    { img.cols() } -> std::convertible_to<int>;
    { img.channels() } -> std::convertible_to<int>;
    { img.template at<Pixel>(r, c) } -> std::convertible_to<Pixel>;
};

// 连续内存优化Concept - 用于GPU上传/SIMD处理
// 支持data()函数或data成员变量
template<typename T, typename Pixel>
concept HasDataAccess = requires(T img) {
    { img.data } -> std::convertible_to<const Pixel*>;
} || requires(T img) {
    { img.data() } -> std::convertible_to<const Pixel*>;
};

template<typename T, typename Pixel>
concept ContiguousImage = ReadableImage<T, Pixel> && HasDataAccess<T, Pixel> && requires(T img) {
    { img.pitch() } -> std::convertible_to<size_t>;
    { img.is_continuous() } -> std::convertible_to<bool>;
};

} // namespace CV
