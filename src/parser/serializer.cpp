/// @file serializer.cpp
/// @brief DOM 树序列化实现

#include "parser/html/serializer.h"
#include "message/print.hpp"

namespace parser::html {

serializer::serializer() : options_{} {}

serializer::serializer(const serialize_options& options)
    : options_(options) {}

std::string serializer::serialize(const dom_ptr& root) const {
    if (!root) return "";
    print(MES::_log, "[parser::serializer] 序列化 DOM 树");
    std::string output;
    serialize_node_impl(root, output, 0);
    print(MES::_log, "[parser::serializer] 序列化完成, 输出长度={}", output.size());
    return output;
}

std::string serializer::serialize_node(const dom_ptr& node) const {
    if (!node) return "";
    std::string output;
    serialize_node_impl(node, output, 0);
    return output;
}

void serializer::serialize_node_impl(const dom_ptr& node, std::string& output, int depth) const {
    if (!node) return;

    switch (node->type()) {
        case node_type::document:
            for (const auto& child : node->children()) {
                serialize_node_impl(child, output, depth);
            }
            break;

        case node_type::text: {
            std::string text = escape_html(node->text_content());
            if (options_.format) {
                output += indent(depth) + text + "\n";
            } else {
                output += text;
            }
            break;
        }

        case node_type::comment:
            if (options_.format) {
                output += indent(depth) + "<!--" + node->text_content() + "-->\n";
            } else {
                output += "<!--" + node->text_content() + "-->";
            }
            break;

        case node_type::element: {
            const std::string& tag = node->tag_name();

            if (node->children().empty() &&
                (dom_node::is_self_closing(tag) || options_.self_closing)) {
                output += indent(depth) + "<" + tag;
                serialize_attributes(*node, output);
                if (options_.self_closing) {
                    output += " />";
                } else {
                    output += ">";
                }
                if (options_.format) output += "\n";
                break;
            }

            output += indent(depth) + "<" + tag;
            serialize_attributes(*node, output);
            output += ">";

            bool has_block_child = false;
            for (const auto& child : node->children()) {
                if (child->type() == node_type::element) {
                    has_block_child = true;
                    break;
                }
            }

            if (options_.format && has_block_child) {
                output += "\n";
                for (const auto& child : node->children()) {
                    serialize_node_impl(child, output, depth + 1);
                }
                output += indent(depth);
            } else {
                for (const auto& child : node->children()) {
                    serialize_node_impl(child, output, 0);
                }
            }

            output += "</" + tag + ">";
            if (options_.format) output += "\n";
            break;
        }
    }
}

void serializer::serialize_attributes(const dom_node& node, std::string& output) const {
    for (const auto& [key, value] : node.attributes()) {
        if (value.empty()) {
            output += " " + key;
        } else {
            output += " " + key + "=\"" + escape_html(value) + "\"";
        }
    }
}

std::string serializer::indent(int depth) const {
    return std::string(depth * options_.indent_size, ' ');
}

std::string serializer::escape_html(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (char c : text) {
        switch (c) {
            case '&':  result += "&amp;";  break;
            case '<':  result += "&lt;";   break;
            case '>':  result += "&gt;";   break;
            case '"':  result += "&quot;"; break;
            case '\'': result += "&#39;";  break;
            default:   result += c;        break;
        }
    }
    return result;
}

} // namespace parser::html
