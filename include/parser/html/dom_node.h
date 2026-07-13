#pragma once

/// @file dom_node.h
/// @brief DOM 节点抽象
///
/// 定义 HTML 文档对象模型的节点类型，支持树形结构表示。

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <optional>

namespace parser::html {

enum class node_type {
    element,
    text,
    comment,
    document
};

class dom_node : public std::enable_shared_from_this<dom_node> {
public:
    using ptr = std::shared_ptr<dom_node>;
    using weak_ptr = std::weak_ptr<dom_node>;
    using child_list = std::vector<ptr>;
    using attr_map = std::map<std::string, std::string>;

    dom_node();
    explicit dom_node(node_type t);

    static ptr create_element(const std::string& tag_name);
    static ptr create_text(const std::string& text);
    static ptr create_comment(const std::string& comment);
    static ptr create_document();

    node_type type() const { return type_; }
    const std::string& tag_name() const { return tag_name_; }
    const std::string& text_content() const { return text_content_; }
    const attr_map& attributes() const { return attributes_; }
    const child_list& children() const { return children_; }

    void set_tag_name(const std::string& name) { tag_name_ = name; }
    void set_text_content(const std::string& text) { text_content_ = text; }

    void set_attribute(const std::string& name, const std::string& value);
    std::optional<std::string> get_attribute(const std::string& name) const;
    bool has_attribute(const std::string& name) const;
    void remove_attribute(const std::string& name);

    void append_child(ptr child);
    void insert_child(size_t index, ptr child);
    void remove_child(ptr child);
    void clear_children();

    size_t child_count() const { return children_.size(); }
    ptr first_child() const;

    ptr find_by_tag(const std::string& tag) const;
    std::vector<ptr> find_all_by_tag(const std::string& tag) const;
    ptr find_by_id(const std::string& id) const;
    std::vector<ptr> find_by_class(const std::string& cls) const;

    std::string inner_html() const;
    std::string outer_html() const;

    static bool is_self_closing(const std::string& tag);
    static bool is_void_element(const std::string& tag);

    weak_ptr parent() const { return parent_; }

private:
    void find_by_tag_impl(const std::string& tag, std::vector<ptr>& result) const;
    void find_by_class_impl(const std::string& cls, std::vector<ptr>& result) const;

    node_type type_ = node_type::element;
    std::string tag_name_;
    std::string text_content_;
    attr_map attributes_;
    child_list children_;
    weak_ptr parent_;
};

using dom_ptr = std::shared_ptr<dom_node>;

} // namespace parser::html
