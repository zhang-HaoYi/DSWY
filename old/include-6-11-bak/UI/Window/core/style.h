#pragma once

// 通用样式结构体（S13: CSS-like 样式系统基础）
// 统一控件的外观属性，button_style / label_style 等通过组合使用

#include "font_manager.h"
#include "../control/model/layout.h"
#include "../utils/color.h"
#include <string>

namespace ui {

// 通用样式属性（S13: 提取公共属性到共享结构体）
struct style {
    // 颜色
    color bg_color = color::transparent();
    color text_color = color::white();
    color border_color = color::transparent();

    // 边框
    int border_width = 0;
    int border_radius = 0;

    // 字体
    std::string font_family = "default";
    int font_size = 16;

    // 内边距
    layout::layout_margin padding{4, 4, 4, 4};

    // 获取有效字体
    ui_font* get_effective_font() const {
        return font_manager::instance().get_default_font(font_size);
    }
};

// 样式表（S13: 简单的样式管理）
class stylesheet {
public:
    // 设置全局默认样式
    void set_default_style(const style& s) { default_style_ = s; }
    const style& get_default_style() const { return default_style_; }

    // 按类型设置样式
    void set_style(control_type type, const style& s) {
        type_styles_[type] = s;
    }

    // 获取指定类型的样式（回退到默认）
    const style& get_style(control_type type) const {
        auto it = type_styles_.find(type);
        return it != type_styles_.end() ? it->second : default_style_;
    }

    // 按名称设置样式
    void set_style(const std::string& name, const style& s) {
        named_styles_[name] = s;
    }

    const style* get_style(const std::string& name) const {
        auto it = named_styles_.find(name);
        return it != named_styles_.end() ? &it->second : nullptr;
    }

    // 清空
    void clear() {
        type_styles_.clear();
        named_styles_.clear();
        default_style_ = style();
    }

    // 全局实例
    static stylesheet& instance() {
        static stylesheet ss;
        return ss;
    }

private:
    style default_style_;
    std::unordered_map<control_type, style> type_styles_;
    std::unordered_map<std::string, style> named_styles_;
};

} // namespace ui