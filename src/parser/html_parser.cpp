/// @file html_parser.cpp
/// @brief HTML 解析器实现

#include "parser/html/html_parser.h"
#include "message/print.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>

namespace parser::html {

html_parser::html_parser() : options_{} {}

html_parser::html_parser(const html_parse_options& options)
    : options_(options) {}

void html_parser::set_custom_tag_handler(const std::string& tag,
    std::function<void(const char*&, dom_ptr)> handler) {
    custom_handlers_[tag] = std::move(handler);
}

parser_result<dom_ptr> html_parser::parse(std::string_view html) {
    print(MES::_log, "[parser::html] 开始解析, 输入长度={}", html.size());

    input_ = html;
    pos_ = 0;
    last_error_.clear();

    document_ = std::make_shared<dom_node>(node_type::document);

    skip_whitespace();

    if (pos_ + 9 <= input_.size() &&
        input_.substr(pos_, 9) == "<!DOCTYPE") {
        parseDOCTYPE();
    }

    parse_document();

    if (!last_error_.empty() && !options_.tolerant) {
        print(MES::_war, "[parser::html] 解析失败: {}", last_error_);
        return parser_result<dom_ptr>::failure(error::syntax_error, last_error_);
    }

    if (!last_error_.empty()) {
        print(MES::_log, "[parser::html] 解析完成（宽容模式，存在警告: {}）", last_error_);
    } else {
        print(MES::_log, "[parser::html] 解析完成, 子节点数={}", document_->child_count());
    }

    return parser_result<dom_ptr>::success(std::move(document_));
}

parser_result<dom_ptr> html_parser::parse_file(const std::string& file_path) {
    print(MES::_log, "[parser::html] 解析文件: {}", file_path);

    std::ifstream file(file_path);
    if (!file.is_open()) {
        print(MES::_war, "[parser::html] 无法打开文件: {}", file_path);
        return parser_result<dom_ptr>::failure(error::io_error, "无法打开文件: " + file_path);
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    return parse(ss.str());
}

void html_parser::parseDOCTYPE() {
    pos_ += 9;
    while (pos_ < input_.size() && input_[pos_] != '>')
        pos_++;
    if (pos_ < input_.size()) pos_++;
    skip_whitespace();
}

void html_parser::parse_document() {
    while (pos_ < input_.size()) {
        skip_whitespace();
        if (pos_ >= input_.size()) break;

        if (input_[pos_] == '<') {
            if (pos_ + 1 < input_.size() && input_[pos_ + 1] == '/') {
                break;
            }
            if (pos_ + 3 < input_.size() && input_.substr(pos_, 4) == "<!--") {
                if (!options_.strip_comments) {
                    auto comment = parse_comment();
                    if (comment) document_->append_child(std::move(comment));
                } else {
                    pos_ += 4;
                    while (pos_ + 3 <= input_.size()) {
                        if (input_.substr(pos_, 3) == "-->") { pos_ += 3; break; }
                        pos_++;
                    }
                }
            } else {
                auto element = parse_element();
                if (element) document_->append_child(std::move(element));
            }
        } else {
            auto text = parse_text();
            if (text) document_->append_child(std::move(text));
        }
    }
}

dom_ptr html_parser::parse_element() {
    if (pos_ >= input_.size() || input_[pos_] != '<')
        return nullptr;

    pos_++;
    auto node = std::make_shared<dom_node>(node_type::element);

    node->set_tag_name(read_tag_name());

    parse_attributes(*node);

    skip_whitespace();
    if (pos_ >= input_.size()) {
        last_error_ = "意外的文件结束";
        return node;
    }

    if (input_[pos_] == '/' && pos_ + 1 < input_.size() && input_[pos_ + 1] == '>') {
        pos_ += 2;
        return node;
    }

    if (input_[pos_] == '>') {
        pos_++;
    }

    if (dom_node::is_self_closing(node->tag_name()) || dom_node::is_void_element(node->tag_name())) {
        return node;
    }

    while (pos_ < input_.size()) {
        skip_whitespace();
        if (pos_ >= input_.size()) break;

        if (input_[pos_] == '<' && pos_ + 1 < input_.size() && input_[pos_ + 1] == '/') {
            pos_ += 2;
            std::string closing_tag;
            while (pos_ < input_.size() && input_[pos_] != '>' && input_[pos_] != ' ')
                closing_tag += input_[pos_++];

            while (pos_ < input_.size() && input_[pos_] != '>')
                pos_++;
            if (pos_ < input_.size()) pos_++;

            std::string expected = node->tag_name();
            if (options_.lower_tag_names) {
                std::transform(expected.begin(), expected.end(), expected.begin(), ::tolower);
                std::transform(closing_tag.begin(), closing_tag.end(), closing_tag.begin(), ::tolower);
            }

            if (closing_tag != expected && options_.tolerant) {
                last_error_ = "不匹配的闭合标签: " + closing_tag + " (期望: " + expected + ")";
            }
            break;
        }

        if (input_[pos_] == '<') {
            if (pos_ + 3 < input_.size() && input_.substr(pos_, 4) == "<!--") {
                if (!options_.strip_comments) {
                    auto comment = parse_comment();
                    if (comment) node->append_child(std::move(comment));
                } else {
                    pos_ += 4;
                    while (pos_ + 3 <= input_.size()) {
                        if (input_.substr(pos_, 3) == "-->") { pos_ += 3; break; }
                        pos_++;
                    }
                }
            } else {
                auto child = parse_element();
                if (child) node->append_child(std::move(child));
            }
        } else {
            auto text = parse_text();
            if (text) node->append_child(std::move(text));
        }
    }

    return node;
}

dom_ptr html_parser::parse_text() {
    std::size_t start = pos_;
    while (pos_ < input_.size() && input_[pos_] != '<')
        pos_++;

    if (pos_ == start) return nullptr;

    auto node = std::make_shared<dom_node>(node_type::text);
    node->set_text_content(std::string(input_.substr(start, pos_ - start)));
    return node;
}

dom_ptr html_parser::parse_comment() {
    pos_ += 4;
    std::size_t start = pos_;

    while (pos_ + 3 <= input_.size()) {
        if (input_.substr(pos_, 3) == "-->") {
            auto node = std::make_shared<dom_node>(node_type::comment);
            node->set_text_content(std::string(input_.substr(start, pos_ - start)));
            pos_ += 3;
            return node;
        }
        pos_++;
    }

    auto node = std::make_shared<dom_node>(node_type::comment);
    node->set_text_content(std::string(input_.substr(start)));
    pos_ = input_.size();
    return node;
}

void html_parser::parse_attributes(dom_node& node) {
    while (pos_ < input_.size()) {
        skip_whitespace();
        if (pos_ >= input_.size()) break;

        char c = input_[pos_];
        if (c == '>' || c == '/') break;

        std::string name = read_attr_name();
        if (name.empty()) break;

        skip_whitespace();

        if (pos_ < input_.size() && input_[pos_] == '=') {
            pos_++;
            skip_whitespace();
            std::string value = read_attr_value();
            node.set_attribute(std::move(name), std::move(value));
        } else {
            node.set_attribute(std::move(name), "");
        }
    }
}

void html_parser::skip_whitespace() {
    while (pos_ < input_.size() &&
           (input_[pos_] == ' ' || input_[pos_] == '\t' ||
            input_[pos_] == '\r' || input_[pos_] == '\n'))
        pos_++;
}

std::string html_parser::read_tag_name() {
    std::string name;
    while (pos_ < input_.size() &&
           input_[pos_] != ' ' && input_[pos_] != '\t' &&
           input_[pos_] != '>' && input_[pos_] != '/' &&
           input_[pos_] != '\r' && input_[pos_] != '\n') {
        name += input_[pos_++];
    }
    if (options_.lower_tag_names) {
        std::transform(name.begin(), name.end(), name.begin(), ::tolower);
    }
    return name;
}

std::string html_parser::read_attr_name() {
    std::string name;
    while (pos_ < input_.size() &&
           input_[pos_] != '=' && input_[pos_] != ' ' &&
           input_[pos_] != '>' && input_[pos_] != '\t' &&
           input_[pos_] != '\r' && input_[pos_] != '\n') {
        name += input_[pos_++];
    }
    if (options_.lower_tag_names) {
        std::transform(name.begin(), name.end(), name.begin(), ::tolower);
    }
    return name;
}

std::string html_parser::read_attr_value() {
    if (pos_ >= input_.size()) return "";

    char quote = input_[pos_];
    if (quote == '"' || quote == '\'') {
        pos_++;
        std::size_t start = pos_;
        while (pos_ < input_.size() && input_[pos_] != quote)
            pos_++;
        std::string value(input_.substr(start, pos_ - start));
        if (pos_ < input_.size()) pos_++;
        return value;
    }

    std::size_t start = pos_;
    while (pos_ < input_.size() &&
           input_[pos_] != ' ' && input_[pos_] != '>' &&
           input_[pos_] != '\t' && input_[pos_] != '\r' &&
           input_[pos_] != '\n') {
        pos_++;
    }
    return std::string(input_.substr(start, pos_ - start));
}

} // namespace parser::html
