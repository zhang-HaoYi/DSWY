#pragma once

// 通用样式结构体（S13: CSS-like 样式系统基础 + 主题驱动）
// 统一控件的外观属性，button_style / label_style 等通过组合使用

#include "font_manager.h"
#include "../control/model/layout.h"
#include "../utils/color.h"
#include "../theme.h"
#include <string>

namespace ui {

// 外观变体（Fluent/Material 风格控制）
enum class style_variant {
    filled,     // 实心按钮/面板
    outlined,   // 描边按钮/面板
    text,       // 纯文字按钮
    elevated,   // 带阴影卡片
    subtle      // 轻量（无边框/无背景）
};

// 通用样式属性（主题化默认值）
struct style {
    // 颜色（默认跟随当前主题）
    color bg_color = color::transparent();
    color text_color = color::transparent();  // 运行时取 theme.palette.on_surface
    color border_color = color::transparent();

    // 边框
    int border_width = 0;
    int border_radius = 4;        // 默认小圆角

    // 阴影
    int elevation = 0;            // 0-5, 0=无阴影

    // 外观变体
    style_variant variant = style_variant::filled;

    // 字体
    std::string font_family = "default";
    int font_size = 14;

    // 内边距
    layout::layout_margin padding{8, 12, 8, 12};

    // 获取有效字体
    ui_font* get_effective_font() const {
        return font_manager::instance().get_default_font(font_size);
    }

    // 获取主题化默认颜色
    static color default_bg() {
        return theme_manager::get().palette().surface;
    }
    static color default_text() {
        return theme_manager::get().palette().on_surface;
    }
    static color default_border() {
        return theme_manager::get().palette().outline;
    }
    static color default_primary() {
        return theme_manager::get().palette().primary;
    }
    static color default_primary_text() {
        return theme_manager::get().palette().on_primary;
    }

    // 应用主题默认值（当字段为 transparent 时填充）
    void apply_theme_defaults() {
        if (bg_color.a == 0) bg_color = default_bg();
        if (text_color.a == 0) text_color = default_text();
        if (border_color.a == 0) border_color = default_border();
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