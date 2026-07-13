/// @file dom_node.cpp
/// @brief DOM 节点实现

#include "parser/html/dom_node.h"
#include "message/print.hpp"
#include <sstream>

namespace parser::html {

dom_node::dom_node() : type_(node_type::element) {}

dom_node::dom_node(node_type t) : type_(t) {}

dom_ptr dom_node::create_element(const std::string& tag_name) {
    auto node = std::make_shared<dom_node>(node_type::element);
    node->tag_name_ = tag_name;
    return node;
}

dom_ptr dom_node::create_text(const std::string& text) {
    auto node = std::make_shared<dom_node>(node_type::text);
    node->text_content_ = text;
    return node;
}

dom_ptr dom_node::create_comment(const std::string& comment) {
    auto node = std::make_shared<dom_node>(node_type::comment);
    node->text_content_ = comment;
    return node;
}

dom_ptr dom_node::create_document() {
    return std::make_shared<dom_node>(node_type::document);
}

void dom_node::set_attribute(const std::string& name, const std::string& value) {
    attributes_[name] = value;
}

std::optional<std::string> dom_node::get_attribute(const std::string& name) const {
    auto it = attributes_.find(name);
    if (it != attributes_.end()) return it->second;
    return std::nullopt;
}

bool dom_node::has_attribute(const std::string& name) const {
    return attributes_.find(name) != attributes_.end();
}

void dom_node::remove_attribute(const std::string& name) {
    attributes_.erase(name);
}

void dom_node::append_child(ptr child) {
    if (child) {
        print(MES::_log, "[parser::dom] 追加子节点: {}", child->tag_name());
        child->parent_ = shared_from_this();
        children_.push_back(std::move(child));
    }
}

void dom_node::insert_child(size_t index, ptr child) {
    if (child && index <= children_.size()) {
        child->parent_ = shared_from_this();
        children_.insert(children_.begin() + index, std::move(child));
    }
}

void dom_node::remove_child(ptr child) {
    for (auto it = children_.begin(); it != children_.end(); ++it) {
        if (*it == child) {
            (*it)->parent_.reset();
            children_.erase(it);
            return;
        }
    }
}

void dom_node::clear_children() {
    for (auto& child : children_) {
        child->parent_.reset();
    }
    children_.clear();
}

dom_ptr dom_node::first_child() const {
    return children_.empty() ? nullptr : children_.front();
}

dom_ptr dom_node::find_by_tag(const std::string& tag) const {
    for (const auto& child : children_) {
        if (child->type_ == node_type::element && child->tag_name_ == tag)
            return child;
        auto found = child->find_by_tag(tag);
        if (found) return found;
    }
    return nullptr;
}

std::vector<dom_ptr> dom_node::find_all_by_tag(const std::string& tag) const {
    std::vector<dom_ptr> result;
    for (const auto& child : children_) {
        if (child->type_ == node_type::element && child->tag_name_ == tag)
            result.push_back(child);
        auto nested = child->find_all_by_tag(tag);
        result.insert(result.end(), nested.begin(), nested.end());
    }
    return result;
}

dom_ptr dom_node::find_by_id(const std::string& id) const {
    for (const auto& child : children_) {
        if (child->type_ == node_type::element) {
            auto id_attr = child->get_attribute("id");
            if (id_attr && *id_attr == id) return child;
            auto found = child->find_by_id(id);
            if (found) return found;
        }
    }
    return nullptr;
}

std::vector<dom_ptr> dom_node::find_by_class(const std::string& cls) const {
    std::vector<dom_ptr> result;
    for (const auto& child : children_) {
        if (child->type_ == node_type::element) {
            auto class_attr = child->get_attribute("class");
            if (class_attr) {
                const std::string& classes = *class_attr;
                size_t pos = 0;
                while (pos < classes.size()) {
                    size_t next = classes.find(' ', pos);
                    if (next == std::string::npos) next = classes.size();
                    if (classes.substr(pos, next - pos) == cls) {
                        result.push_back(child);
                        break;
                    }
                    pos = next + 1;
                }
            }
            auto nested = child->find_by_class(cls);
            result.insert(result.end(), nested.begin(), nested.end());
        }
    }
    return result;
}

void dom_node::find_by_tag_impl(const std::string& tag, std::vector<ptr>& result) const {
    for (const auto& child : children_) {
        if (child->type_ == node_type::element) {
            if (child->tag_name_ == tag) result.push_back(child);
            child->find_by_tag_impl(tag, result);
        }
    }
}

void dom_node::find_by_class_impl(const std::string& cls, std::vector<ptr>& result) const {
    for (const auto& child : children_) {
        if (child->type_ == node_type::element) {
            auto class_attr = child->get_attribute("class");
            if (class_attr) {
                const std::string& classes = *class_attr;
                size_t pos = 0;
                while (pos < classes.size()) {
                    size_t next = classes.find(' ', pos);
                    if (next == std::string::npos) next = classes.size();
                    if (classes.substr(pos, next - pos) == cls) {
                        result.push_back(child);
                        break;
                    }
                    pos = next + 1;
                }
            }
            child->find_by_class_impl(cls, result);
        }
    }
}

static std::string escape_html_text(const std::string& text) {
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

std::string dom_node::inner_html() const {
    std::ostringstream oss;
    for (const auto& child : children_) {
        switch (child->type_) {
            case node_type::element:
                oss << child->outer_html();
                break;
            case node_type::text:
                oss << child->text_content_;
                break;
            case node_type::comment:
                oss << "<!--" << child->text_content_ << "-->";
                break;
            case node_type::document:
                oss << child->inner_html();
                break;
        }
    }
    return oss.str();
}

std::string dom_node::outer_html() const {
    if (type_ == node_type::text)
        return escape_html_text(text_content_);
    if (type_ == node_type::comment)
        return "<!--" + text_content_ + "-->";
    if (type_ == node_type::document)
        return inner_html();

    std::ostringstream oss;
    oss << "<" << tag_name_;

    for (const auto& [key, value] : attributes_) {
        oss << " " << key << "=\"" << escape_html_text(value) << "\"";
    }

    if (children_.empty() && is_self_closing(tag_name_)) {
        oss << " />";
        return oss.str();
    }

    oss << ">";
    oss << inner_html();
    oss << "</" << tag_name_ << ">";
    return oss.str();
}

bool dom_node::is_self_closing(const std::string& tag) {
    static const std::vector<std::string> tags = {
        "area", "base", "br", "col", "embed", "hr", "img", "input",
        "link", "meta", "param", "source", "track", "wbr"
    };
    for (const auto& s : tags) {
        if (tag == s) return true;
    }
    return false;
}

bool dom_node::is_void_element(const std::string& tag) {
    return is_self_closing(tag);
}

} // namespace parser::html
