#pragma once

/// @file html_parser.h
/// @brief HTML 宽容模式解析器
///
/// 将 HTML 文本解析为 DOM 树，支持自定义标签、属性解析、嵌套结构。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <string_view>
#include <memory>
#include <map>
#include <functional>
#include "dom_node.h"
#include "../parser_error.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名，正文不使用）
// ==============================================================================

#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================

namespace parser::html {

// HTML 解析选项结构体
struct DSWY_API html_parse_options {
    bool tolerant = true; // 是否以宽容模式解析
    bool strip_comments = false; // 是否去除注释
    bool lower_tag_names = true; // 是否将标签名转换为小写
};

// HTML 解析器类
class DSWY_API html_parser {
public:
    using dom_ptr = std::shared_ptr<dom_node>; // DOM 节点指针类型

    // 默认构造函数
    html_parser();

    // 带选项的构造函数
    explicit html_parser(const html_parse_options& options);

    // 解析 HTML 字符串
    parser_result<dom_ptr> parse(std::string_view html);

    // 解析 HTML 文件
    parser_result<dom_ptr> parse_file(const std::string& file_path);

    // 设置自定义标签处理器
    void set_custom_tag_handler(const std::string& tag,
        std::function<void(const char*&, dom_ptr)> handler);

    // 获取最近一次错误信息
    const std::string& last_error() const { return last_error_; }

private:
    // 解析整个文档
    void parse_document();

    // 解析元素节点
    dom_ptr parse_element();

    // 解析文本节点
    dom_ptr parse_text();

    // 解析注释节点
    dom_ptr parse_comment();

    // 解析元素属性
    void parse_attributes(dom_node& node);

    // 解析 DOCTYPE 声明
    void parseDOCTYPE();

    // 跳过空白字符
    void skip_whitespace();

    // 读取标签名
    std::string read_tag_name();

    // 读取属性名
    std::string read_attr_name();

    // 读取属性值
    std::string read_attr_value();

    html_parse_options options_; // 解析选项
    std::string_view input_; // 输入的 HTML 字符串
    std::size_t pos_ = 0; // 当前解析位置
    dom_ptr document_; // 解析生成的文档对象模型
    std::string last_error_; // 最近一次的错误信息
    std::map<std::string, std::function<void(const char*&, dom_ptr)>> custom_handlers_; // 自定义标签处理器映射
};

} // namespace parser::html