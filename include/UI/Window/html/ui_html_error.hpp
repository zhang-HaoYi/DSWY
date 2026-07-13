#pragma once

/// @file ui_html_error.hpp
/// @brief Window UI HTML 文本化桥接层的错误定义
///
/// 定义 ui::html 模块的领域错误枚举与统一 result 类型，遵循项目
/// mylib::result<T, E> 与 ADL error_message(E) 规范。

#include <string>
#include "mylib/result.hpp"

namespace ui::html {

/// @brief UI HTML 桥接错误枚举
enum class error {
    success = 0,             ///< 成功
    parse_failed,            ///< HTML 解析失败
    unknown_tag,             ///< 未知的控件标签
    factory_create_failed,   ///< 控件工厂创建实例失败
    invalid_attribute,       ///< 属性值格式错误
    file_io_error,           ///< 文件读写失败
    invalid_hierarchy,       ///< 非法控件层级
    not_supported            ///< 该控件/属性暂不支持完整序列化或加载
};

/// @brief UI HTML 桥接统一结果类型
template<typename T>
using ui_html_result = mylib::result<T, error>;

/// @brief ADL 错误描述（与 error 同命名空间）
inline std::string error_message(error e) {
    switch (e) {
        case error::success:              return "成功";
        case error::parse_failed:         return "HTML 解析失败";
        case error::unknown_tag:          return "未知的 UI 标签";
        case error::factory_create_failed:return "控件工厂创建失败";
        case error::invalid_attribute:    return "属性值格式错误";
        case error::file_io_error:        return "文件 IO 错误";
        case error::invalid_hierarchy:    return "非法控件层级";
        case error::not_supported:        return "暂不支持的控件或属性";
        default:                          return "未知 UI HTML 错误";
    }
}

} // namespace ui::html
