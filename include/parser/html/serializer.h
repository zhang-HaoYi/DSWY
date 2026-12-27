#pragma once

/// @file serializer.h
/// @brief DOM 树序列化为 HTML 字符串

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏与 DSWY_API 导出宏）
// ==============================================================================

#include "../../config.hpp"
#include <string>
#include "dom_node.h"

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

struct DSWY_API serialize_options {
    bool format = true;
    int indent_size = 2;
    bool self_closing = false;
};

class DSWY_API serializer {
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