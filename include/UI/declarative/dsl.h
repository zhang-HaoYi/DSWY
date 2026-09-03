// ============================================================================
// 代码内联 DSL（不依赖 HTML）—— WindowUI 声明式重构 S1 阶段（声明式地基）
// ----------------------------------------------------------------------------
// 提供链式/嵌套的 builder，让 C++ 原生语法即可描述一棵 ui_node 树：
//
//   using namespace ui::declarative;
//   auto tree = dsl::node("container")
//                   .id("root").attr("w", "300").attr("h", "200")
//                   .child(dsl::node("label").id("title").text("Hello"))
//                   .build();
//
// 所有类型名/命名与 C++17 兼容（仅使用标准库），简洁、无需外部解析器。
// ============================================================================

#pragma once

#include "ui_node.h"
#include <string>

namespace ui {
namespace declarative {
namespace dsl {

    // ========================================================================
    // 链式构建器 —— 亦可用向左（child 参数）嵌套孩子节点
    // ========================================================================
    class node_builder {
    public:
        node_builder() = default;
        explicit node_builder(node_type t) : node_(t) {}
        node_builder(node_type t, std::string tid) : node_(t, std::move(tid)) {}

        // 设置控件标识（映射 set_name）
        node_builder& id(std::string v) { node_.id = std::move(v); return *this; }
        // 设置文本（映射 set_text）
        node_builder& text(std::string v) { node_.text = std::move(v); return *this; }
        // 写入属性表（键名如 "x"/"y"/"w"/"h"/"bg"/"color"，值可为 ${token} 或 @{state}）
        node_builder& attr(std::string k, std::string v) {
            node_.attrs[std::move(k)] = std::move(v);
            return *this;
        }
        // 挂子节点：接收子构建器（可继续链式嵌套）
        node_builder& child(const node_builder& c) {
            node_.children.push_back(c.node_);
            return *this;
        }
        // 挂子节点：接收已构建的 ui_node
        node_builder& child(const ui::declarative::ui_node& c) {
            node_.children.push_back(c);
            return *this;
        }
        node_builder& add_child(const node_builder& c) { return child(c); }

        // 取对应 ui_node 副本（深拷贝）
        ui::declarative::ui_node build() const { return node_; }
        explicit operator ui::declarative::ui_node() const { return node_; }

    private:
        ui::declarative::ui_node node_;
    };

    // ========================================================================
    // 便捷创建入口
    // ========================================================================

    // 按字符串类型名创建（内部转枚举；不识别→node_type::undefined，保留原名）
    inline node_builder node(std::string type_name) {
        return node_builder(node_type_from_name(type_name));
    }
    // 按枚举类型创建
    inline node_builder node(node_type t) { return node_builder(t); }
    // 按枚举类型 + 初始 id 创建
    inline node_builder node(node_type t, std::string tid) { return node_builder(t, std::move(tid)); }

} // namespace dsl
} // namespace declarative
} // namespace ui