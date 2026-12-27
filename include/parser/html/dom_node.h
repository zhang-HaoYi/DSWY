#pragma once

/// @file dom_node.h
/// @brief DOM 节点抽象
///
/// 定义 HTML 文档对象模型的节点类型，支持树形结构表示。

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <optional>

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

// 定义DOM节点的类型，包括元素、文本、注释和文档
enum class node_type {
    element,
    text,
    comment,
    document
};

// 表示HTML文档中的一个DOM节点，支持共享指针以管理内存
class DSWY_API dom_node : public std::enable_shared_from_this<dom_node> {
public:
    // 使用shared_ptr和weak_ptr来管理节点的生命周期
    using ptr = std::shared_ptr<dom_node>;
    using weak_ptr = std::weak_ptr<dom_node>;
    // 子节点列表
    using child_list = std::vector<ptr>;
    // 属性映射
    using attr_map = std::map<std::string, std::string>;

    // 默认构造函数
    dom_node();
    // 带类型参数的构造函数
    explicit dom_node(node_type t);

    // 创建不同类型的DOM节点的静态方法
    static ptr create_element(const std::string& tag_name);
    static ptr create_text(const std::string& text);
    static ptr create_comment(const std::string& comment);
    static ptr create_document();

    // 获取节点类型
    node_type type() const { return type_; }
    // 获取元素的标签名
    const std::string& tag_name() const { return tag_name_; }
    // 获取文本节点的内容
    const std::string& text_content() const { return text_content_; }
    // 获取元素的所有属性
    const attr_map& attributes() const { return attributes_; }
    // 获取节点的所有子节点
    const child_list& children() const { return children_; }

    // 设置元素的标签名
    void set_tag_name(const std::string& name) { tag_name_ = name; }
    // 设置文本节点的内容
    void set_text_content(const std::string& text) { text_content_ = text; }

    // 设置或更新元素的属性
    void set_attribute(const std::string& name, const std::string& value);
    // 根据属性名获取属性值
    std::optional<std::string> get_attribute(const std::string& name) const;
    // 检查元素是否具有某个属性
    bool has_attribute(const std::string& name) const;
    // 根据属性名移除属性
    void remove_attribute(const std::string& name);

    // 添加一个子节点到当前节点的子节点列表末尾
    void append_child(ptr child);
    // 在指定位置插入一个子节点
    void insert_child(size_t index, ptr child);
    // 从子节点列表中移除一个子节点
    void remove_child(ptr child);
    // 清空子节点列表
    void clear_children();

    // 获取子节点的数量
    size_t child_count() const { return children_.size(); }
    // 获取第一个子节点
    ptr first_child() const;

    // 根据标签名查找第一个匹配的子节点
    ptr find_by_tag(const std::string& tag) const;
    // 根据标签名查找所有匹配的子节点
    std::vector<ptr> find_all_by_tag(const std::string& tag) const;
    // 根据id查找第一个匹配的子节点
    ptr find_by_id(const std::string& id) const;
    // 根据class查找所有匹配的子节点
    std::vector<ptr> find_by_class(const std::string& cls) const;

    // 获取当前节点的内部HTML字符串
    std::string inner_html() const;
    // 获取当前节点的外部HTML字符串
    std::string outer_html() const;

    // 检查给定的标签是否是自闭合标签
    static bool is_self_closing(const std::string& tag);
    // 检查给定的标签是否是空元素
    static bool is_void_element(const std::string& tag);

    // 获取当前节点的父节点
    weak_ptr parent() const { return parent_; }

private:
    // 实现根据标签名查找子节点的辅助方法
    void find_by_tag_impl(const std::string& tag, std::vector<ptr>& result) const;
    // 实现根据class查找子节点的辅助方法
    void find_by_class_impl(const std::string& cls, std::vector<ptr>& result) const;

    // 节点类型，默认为元素
    node_type type_ = node_type::element;
    // 元素的标签名
    std::string tag_name_;
    // 文本节点的内容
    std::string text_content_;
    // 元素的属性映射
    attr_map attributes_;
    // 子节点列表
    child_list children_;
    // 父节点的弱引用
    weak_ptr parent_;
};

// DOM节点的共享指针类型别名
using dom_ptr = std::shared_ptr<dom_node>;

} // namespace parser::html
