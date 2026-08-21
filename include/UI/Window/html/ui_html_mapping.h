#pragma once

/// @file ui_html_mapping.h
/// @brief Window UI 控件与 HTML 标签/属性的双向映射规则
///
/// 提供标签到 control_type 的转换、HTML 属性名到 Mixin 属性的转换工具、
/// 颜色/stretch_mode/布尔值的字符串序列化与反序列化。

#include <string>
#include <unordered_map>
#include <functional>
#include <optional>
#include <cstdint>

#include "ui_html_error.hpp"
#include "../control/model.h"
#include "../control/base.h"
#include <parser/html/dom_node.h>
#include "../../Widget/widget_tree.h"
#include "../control/model/panel.h"
#include "../control/model/container.h"
#include "../control/model/button.h"
#include "../control/model/label.h"
#include "../control/model/text_display.h"
#include "../control/model/text_editor.h"
#include "../control/text_input.h"
#include "../control/model/tree_view.h"
#include "../control/model/console_output.h"
#include "../control/model/dock_system.h"
#include "../core/ui_types.h"
#include "../utils/color.h"

namespace ui::html {

using namespace ui;
using namespace ui::control;

// =============================================================================
// 标签与控件类型映射
// =============================================================================

/// @brief 根据 HTML 标签名获取对应控件类型
inline std::optional<control_type> tag_to_control_type(const std::string& tag) {
    static const std::unordered_map<std::string, control_type> mapping = {
        {"window",        control_type::panel},       ///< 场景根节点，用 panel 占位（仅用于加载时根容器）
        {"panel",         control_type::panel},
        {"container",     control_type::container},
        {"button",        control_type::button},
        {"label",         control_type::label},
        {"text-input",    control_type::text_input},
        {"text-display",  control_type::text_display},
        {"text-editor",   control_type::text_editor},
        {"tree-view",     control_type::tree_view},
        {"console-output",control_type::console_output},
        {"split-panel",   control_type::split_panel},
        {"dock-system",   control_type::dock_system},
        {"sidebar",       control_type::sidebar},
    };
    auto it = mapping.find(tag);
    if (it != mapping.end()) return it->second;
    return std::nullopt;
}

/// @brief 根据控件类型获取 HTML 标签名
inline std::string control_type_to_tag(control_type type) {
    switch (type) {
        case control_type::panel:          return "panel";
        case control_type::container:      return "container";
        case control_type::button:         return "button";
        case control_type::label:          return "label";
        case control_type::text_input:     return "text-input";
        case control_type::text_display:   return "text-display";
        case control_type::text_editor:    return "text-editor";
        case control_type::tree_view:      return "tree-view";
        case control_type::console_output: return "console-output";
        case control_type::split_panel:    return "split-panel";
        case control_type::dock_system:    return "dock-system";
        case control_type::sidebar:        return "sidebar";
        default:                           return "control";
    }
}

/// @brief 判断控件类型是否支持容纳子控件
/// @note 当前仅 panel / container 支持 HTML 子控件挂载；sidebar 等控件使用
///       自身数据结构管理子项，不通过 control_base* children 暴露。
inline bool is_container_control(control_type type) {
    switch (type) {
        case control_type::panel:
        case control_type::container:
            return true;
        default:
            return false;
    }
}

// =============================================================================
// 基础类型字符串转换
// =============================================================================

/// @brief 将颜色序列化为 #RRGGBB 或 #RRGGBBAA 字符串
inline std::string color_to_hex(const color& c) {
    char buf[16];
    if (c.a == 255) {
        std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", c.r, c.g, c.b);
    } else {
        std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", c.r, c.g, c.b, c.a);
    }
    return buf;
}

/// @brief 从 Hex 颜色字符串解析 color（支持 #RGB, #RGBA, #RRGGBB, #RRGGBBAA）
inline ui_html_result<color> color_from_hex_string(const std::string& s) {
    if (s.empty() || s[0] != '#') {
        return ui_html_result<color>::failure(error::invalid_attribute, "颜色格式错误: " + s);
    }
    std::string hex = s.substr(1);
    if (hex.length() == 3 || hex.length() == 4) {
        // #RGB / #RGBA 扩展为 #RRGGBB(AA)
        std::string expanded;
        expanded.reserve(hex.length() * 2);
        for (char ch : hex) {
            expanded.push_back(ch);
            expanded.push_back(ch);
        }
        hex = std::move(expanded);
    }
    if (hex.length() != 6 && hex.length() != 8) {
        return ui_html_result<color>::failure(error::invalid_attribute, "颜色长度错误: " + s);
    }
    try {
        uint32_t value = static_cast<uint32_t>(std::stoul(hex, nullptr, 16));
        return ui_html_result<color>::success(color::from_hex(value));
    } catch (...) {
        return ui_html_result<color>::failure(error::invalid_attribute, "颜色解析失败: " + s);
    }
}

/// @brief stretch_mode 转字符串
inline std::string stretch_mode_to_string(stretch_mode m) {
    switch (m) {
        case stretch_mode::fill:    return "fill";
        case stretch_mode::fill_h:  return "fill-h";
        case stretch_mode::fill_v:  return "fill-v";
        case stretch_mode::anchor:  return "anchor";
        case stretch_mode::manual:
        default:                    return "manual";
    }
}

/// @brief 字符串转 stretch_mode
inline ui_html_result<stretch_mode> stretch_mode_from_string(const std::string& s) {
    if (s == "fill")    return ui_html_result<stretch_mode>::success(stretch_mode::fill);
    if (s == "fill-h")  return ui_html_result<stretch_mode>::success(stretch_mode::fill_h);
    if (s == "fill-v")  return ui_html_result<stretch_mode>::success(stretch_mode::fill_v);
    if (s == "anchor")  return ui_html_result<stretch_mode>::success(stretch_mode::anchor);
    if (s == "manual")  return ui_html_result<stretch_mode>::success(stretch_mode::manual);
    return ui_html_result<stretch_mode>::failure(error::invalid_attribute, "未知 stretch 值: " + s);
}

/// @brief 布尔值转字符串
inline std::string bool_to_string(bool v) {
    return v ? "true" : "false";
}

/// @brief 字符串转布尔值
inline ui_html_result<bool> bool_from_string(const std::string& s) {
    if (s == "true"  || s == "1" || s == "yes")  return ui_html_result<bool>::success(true);
    if (s == "false" || s == "0" || s == "no")   return ui_html_result<bool>::success(false);
    return ui_html_result<bool>::failure(error::invalid_attribute, "未知布尔值: " + s);
}

/// @brief 整数解析辅助
inline ui_html_result<int> parse_int(const std::string& s, const std::string& context) {
    try {
        size_t pos = 0;
        int value = std::stoi(s, &pos);
        if (pos != s.length()) {
            return ui_html_result<int>::failure(error::invalid_attribute,
                context + " 包含非法字符: " + s);
        }
        return ui_html_result<int>::success(value);
    } catch (...) {
        return ui_html_result<int>::failure(error::invalid_attribute,
            context + " 解析失败: " + s);
    }
}

/// @brief 浮点数解析辅助
inline ui_html_result<float> parse_float(const std::string& s, const std::string& context) {
    try {
        size_t pos = 0;
        float value = std::stof(s, &pos);
        if (pos != s.length()) {
            return ui_html_result<float>::failure(error::invalid_attribute,
                context + " 包含非法字符: " + s);
        }
        return ui_html_result<float>::success(value);
    } catch (...) {
        return ui_html_result<float>::failure(error::invalid_attribute,
            context + " 解析失败: " + s);
    }
}

// =============================================================================
// 样式同步：Mixin 属性与各控件真实 style_ 结构双向映射
// =============================================================================

/// @brief 将 Mixin 样式同步到控件真实 style_，确保渲染可见
inline void sync_style_to_control(control_base* ctrl, control_type type) {
    if (!ctrl) return;
    const color bg = ctrl->get_background_color();
    const color tc = ctrl->get_text_color();
    const color bc = ctrl->get_border_color();
    const int bw = ctrl->get_border_width();

    switch (type) {
        case control_type::button: {
            auto* b = static_cast<button*>(ctrl);
            if (bg.a > 0) b->get_style().normal_bg = bg;
            if (tc.a > 0) b->get_style().text_color = tc;
            if (bc.a > 0) b->get_style().border_color = bc;
            if (bw > 0)   b->get_style().border_width = bw;
            break;
        }
        case control_type::label: {
            auto* l = static_cast<label*>(ctrl);
            if (bg.a > 0) l->get_style().bg_color = bg;
            if (tc.a > 0) l->get_style().text_color = tc;
            if (bc.a > 0) l->get_style().border_color = bc;
            if (bw > 0)   l->get_style().border_width = bw;
            break;
        }
        case control_type::container: {
            auto* c = static_cast<container*>(ctrl);
            if (bg.a > 0) c->get_style().fill_color = bg;
            if (bc.a > 0) c->get_style().border_color = bc;
            if (bw > 0)   c->get_style().border_width = bw;
            break;
        }
        // panel 通过 override set_background_color 等直接映射到私有成员，
        // 这里不再通过 container* 强转，避免未定义行为和内存损坏。
        default:
            break;
    }
}

/// @brief 将控件真实 style_ 同步回 Mixin，确保序列化正确
inline void sync_style_from_control(control_base* ctrl, control_type type) {
    if (!ctrl) return;
    switch (type) {
        case control_type::button: {
            auto* b = static_cast<const button*>(ctrl);
            ctrl->set_background_color(b->get_style().normal_bg);
            ctrl->set_text_color(b->get_style().text_color);
            ctrl->set_border_color(b->get_style().border_color);
            ctrl->set_border_width(b->get_style().border_width);
            break;
        }
        case control_type::label: {
            auto* l = static_cast<const label*>(ctrl);
            ctrl->set_background_color(l->get_style().bg_color);
            ctrl->set_text_color(l->get_style().text_color);
            ctrl->set_border_color(l->get_style().border_color);
            ctrl->set_border_width(l->get_style().border_width);
            break;
        }
        case control_type::container: {
            auto* c = static_cast<const container*>(ctrl);
            ctrl->set_background_color(c->get_style().fill_color);
            ctrl->set_border_color(c->get_style().border_color);
            ctrl->set_border_width(c->get_style().border_width);
            break;
        }
        // panel 的 get_background_color 等 override 已直接读取私有成员，
        // 无需再反向同步；同时避免 panel 被错误强转为 container*。
        default:
            break;
    }
}

// =============================================================================
// 属性应用：通用 Mixin 属性
// =============================================================================

/// @brief 将通用属性应用到 control_base
inline ui_html_result<void> apply_common_attributes(control_base* ctrl,
                                                    control_type type,
                                                    const std::string& name,
                                                    const std::string& value) {
    if (!ctrl) {
        return ui_html_result<void>::failure(error::factory_create_failed, "空控件指针");
    }

    if (name == "id" || name == "name") {
        ctrl->set_name(value);
    } else if (name == "text") {
        ctrl->set_text(value);
    } else if (name == "visible") {
        auto r = bool_from_string(value);
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_visible(r.value());
    } else if (name == "enabled") {
        auto r = bool_from_string(value);
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_enabled(r.value());
    } else if (name == "x") {
        auto r = parse_int(value, "x");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_position(r.value(), ctrl->get_y());
    } else if (name == "y") {
        auto r = parse_int(value, "y");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_position(ctrl->get_x(), r.value());
    } else if (name == "width") {
        auto r = parse_int(value, "width");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_size(r.value(), ctrl->get_height());
    } else if (name == "height") {
        auto r = parse_int(value, "height");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_size(ctrl->get_width(), r.value());
    } else if (name == "stretch") {
        auto r = stretch_mode_from_string(value);
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_stretch_mode(r.value());
    } else if (name == "anchor-x") {
        auto r = parse_int(value, "anchor-x");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_anchor(r.value(), ctrl->get_anchor_y());
    } else if (name == "anchor-y") {
        auto r = parse_int(value, "anchor-y");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_anchor(ctrl->get_anchor_x(), r.value());
    } else if (name == "bg-color") {
        auto r = color_from_hex_string(value);
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_background_color(r.value());
    } else if (name == "text-color") {
        auto r = color_from_hex_string(value);
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_text_color(r.value());
    } else if (name == "border-color") {
        auto r = color_from_hex_string(value);
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_border_color(r.value());
    } else if (name == "border-width") {
        auto r = parse_int(value, "border-width");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        ctrl->set_border_width(r.value());
    }
    // 同步到控件真实 style_，确保渲染可见
    sync_style_to_control(ctrl, type);
    // 其他未知通用属性忽略（保持宽容）
    return ui_html_result<void>::success();
}

/// @brief 从控件提取通用属性到 DOM 节点
inline void extract_common_attributes(const control_base* ctrl,
                                      control_type type,
                                      parser::html::dom_ptr node) {
    if (!ctrl || !node) return;
    // 先从真实 style_ 同步回 Mixin，确保序列化读取正确
    sync_style_from_control(const_cast<control_base*>(ctrl), type);

    if (!ctrl->get_name().empty()) {
        node->set_attribute("id", ctrl->get_name());
    }
    if (!ctrl->get_text().empty()) {
        node->set_attribute("text", ctrl->get_text());
    }
    if (!ctrl->is_visible()) {
        node->set_attribute("visible", "false");
    }
    if (!ctrl->is_enabled()) {
        node->set_attribute("enabled", "false");
    }

    const rect& b = ctrl->get_bounds();
    if (b.x != 0)     node->set_attribute("x", std::to_string(b.x));
    if (b.y != 0)     node->set_attribute("y", std::to_string(b.y));
    if (b.width != 0) node->set_attribute("width", std::to_string(b.width));
    if (b.height != 0)node->set_attribute("height", std::to_string(b.height));

    auto sm = ctrl->get_stretch_mode();
    if (sm != stretch_mode::manual) {
        node->set_attribute("stretch", stretch_mode_to_string(sm));
    }
    if (sm == stretch_mode::anchor) {
        node->set_attribute("anchor-x", std::to_string(ctrl->get_anchor_x()));
        node->set_attribute("anchor-y", std::to_string(ctrl->get_anchor_y()));
    }

    auto bg = ctrl->get_background_color();
    if (bg.a > 0) node->set_attribute("bg-color", color_to_hex(bg));

    auto tc = ctrl->get_text_color();
    if (tc.a > 0 && tc != color::white()) {
        node->set_attribute("text-color", color_to_hex(tc));
    }

    auto bc = ctrl->get_border_color();
    if (bc.a > 0) node->set_attribute("border-color", color_to_hex(bc));

    int bw = ctrl->get_border_width();
    if (bw > 0) node->set_attribute("border-width", std::to_string(bw));
}

// =============================================================================
// 特定控件属性
// =============================================================================

/// @brief 提取 split_panel 特有属性
inline void extract_split_panel_attributes(const control::split_panel* sp,
                                           parser::html::dom_ptr node) {
    if (!sp || !node) return;
    node->set_attribute("split-ratio", std::to_string(sp->get_split_ratio()));
}

/// @brief 应用 split_panel 特有属性
inline ui_html_result<void> apply_split_panel_attributes(control::split_panel* sp,
                                                         const std::string& name,
                                                         const std::string& value) {
    if (name == "split-ratio") {
        auto r = parse_float(value, "split-ratio");
        if (!r.ok()) return ui_html_result<void>::failure(r.error(), r.message());
        sp->set_split_ratio(r.value());
    }
    return ui_html_result<void>::success();
}

// =============================================================================
// 统一控件树（ui::widget）提取重载
// 窗口映射逻辑接入 ui::widget 控件文本保存模块：控件 -> 统一控件节点
// =============================================================================

/// @brief 从控件提取通用属性到统一控件树节点
inline void extract_common_attributes(const control_base* ctrl,
                                      control_type type,
                                      widget::widget_node& node) {
    if (!ctrl) return;
    // 先从真实 style_ 同步回 Mixin，确保序列化读取正确
    sync_style_from_control(const_cast<control_base*>(ctrl), type);

    if (!ctrl->get_name().empty()) {
        node.set_attr("id", ctrl->get_name());
    }
    if (!ctrl->get_text().empty()) {
        node.set_attr("text", ctrl->get_text());
    }
    if (!ctrl->is_visible()) {
        node.set_attr("visible", "false");
    }
    if (!ctrl->is_enabled()) {
        node.set_attr("enabled", "false");
    }

    const rect& b = ctrl->get_bounds();
    if (b.x != 0)     node.set_attr("x", std::to_string(b.x));
    if (b.y != 0)     node.set_attr("y", std::to_string(b.y));
    if (b.width != 0) node.set_attr("width", std::to_string(b.width));
    if (b.height != 0)node.set_attr("height", std::to_string(b.height));

    auto sm = ctrl->get_stretch_mode();
    if (sm != stretch_mode::manual) {
        node.set_attr("stretch", stretch_mode_to_string(sm));
    }
    if (sm == stretch_mode::anchor) {
        node.set_attr("anchor-x", std::to_string(ctrl->get_anchor_x()));
        node.set_attr("anchor-y", std::to_string(ctrl->get_anchor_y()));
    }

    auto bg = ctrl->get_background_color();
    if (bg.a > 0) node.set_attr("bg-color", color_to_hex(bg));

    auto tc = ctrl->get_text_color();
    if (tc.a > 0 && tc != color::white()) {
        node.set_attr("text-color", color_to_hex(tc));
    }

    auto bc = ctrl->get_border_color();
    if (bc.a > 0) node.set_attr("border-color", color_to_hex(bc));

    int bw = ctrl->get_border_width();
    if (bw > 0) node.set_attr("border-width", std::to_string(bw));
}

/// @brief 提取 split_panel 特有属性到统一控件树节点
inline void extract_split_panel_attributes(const control::split_panel* sp,
                                           widget::widget_node& node) {
    if (!sp) return;
    node.set_attr("split-ratio", std::to_string(sp->get_split_ratio()));
}

} // namespace ui::html
