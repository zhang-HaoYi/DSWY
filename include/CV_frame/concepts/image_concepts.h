#pragma once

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
