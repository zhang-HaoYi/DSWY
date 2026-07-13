#pragma once

/// @file serializer.h
/// @brief DOM 树序列化为 HTML 字符串

#include <string>
#include "dom_node.h"

namespace parser::html {

struct serialize_options {
    bool format = true;
    int indent_size = 2;
    bool self_closing = false;
};

class serializer {
public:
    serializer();
    explicit serializer(const serialize_options& options);

    std::string serialize(const dom_ptr& root) const;
    std::string serialize_node(const dom_ptr& node) const;

private:
    void serialize_node_impl(const dom_ptr& node, std::string& output, int depth) const;
    void serialize_attributes(const dom_node& node, std::string& output) const;
    std::string indent(int depth) const;
    static std::string escape_html(const std::string& text);

    serialize_options options_;
};

} // namespace parser::html
