#pragma once

/// @file html_parser.h
/// @brief HTML 宽容模式解析器
///
/// 将 HTML 文本解析为 DOM 树，支持自定义标签、属性解析、嵌套结构。

#include <string>
#include <string_view>
#include <memory>
#include <map>
#include <functional>
#include "dom_node.h"
#include "../parser_error.hpp"

namespace parser::html {

struct html_parse_options {
    bool tolerant = true;
    bool strip_comments = false;
    bool lower_tag_names = true;
};

class html_parser {
public:
    using dom_ptr = std::shared_ptr<dom_node>;

    html_parser();
    explicit html_parser(const html_parse_options& options);

    parser_result<dom_ptr> parse(std::string_view html);
    parser_result<dom_ptr> parse_file(const std::string& file_path);

    void set_custom_tag_handler(const std::string& tag,
        std::function<void(const char*&, dom_ptr)> handler);

    const std::string& last_error() const { return last_error_; }

private:
    void parse_document();
    dom_ptr parse_element();
    dom_ptr parse_text();
    dom_ptr parse_comment();
    void parse_attributes(dom_node& node);
    void parseDOCTYPE();

    void skip_whitespace();
    std::string read_tag_name();
    std::string read_attr_name();
    std::string read_attr_value();

    html_parse_options options_;
    std::string_view input_;
    std::size_t pos_ = 0;
    dom_ptr document_;
    std::string last_error_;
    std::map<std::string, std::function<void(const char*&, dom_ptr)>> custom_handlers_;
};

} // namespace parser::html
