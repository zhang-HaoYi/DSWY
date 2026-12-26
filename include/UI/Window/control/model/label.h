#pragma once

// 标签控件 - 重构版本
// 移除对 SDL2 的直接依赖，使用抽象渲染器接口
// v2.1: 引入 label_style 样式结构体，统一颜色/字体/对齐属性
// v2.2: S11 字体管理器集成，控件不再直接持有 ui_font*
// v2.3: S13 CSS-like 样式系统，继承共享 style

#include "../base.h"
#include "../../utils/color.h"
#include "../../core/font_manager.h"
#include "../../core/style.h"
#include "../../core/text_metrics.h"
#include "../../../Widget/text_policy.h"
#include <algorithm>
#include <string>

namespace ui {
namespace control {

// 文本对齐模式枚举（提前定义，供label_style使用）
enum class text_align_mode {
    left,
    center,
    right
};

// 标签样式结构体（S13: 继承共享 style + 主题排版支持）
struct label_style : public style {
    // 标签特有属性
    color shadow_color = color::transparent();
    bool font_bold = false;
    bool font_italic = false;
    bool font_underline = false;
    text_align_mode text_align = text_align_mode::left;
    bool word_wrap = false;
    bool text_ellipsis = true;   // 默认超宽自动省略号截断（ASCII 三点 ...）
    int shadow_offset_x = 0;
    int shadow_offset_y = 0;

    // 排版层级设置（从主题获取字号/字重）
    void set_typography_headline() {
        auto& typo = theme_manager::get().typography();
        font_size = typo.headline_size;
        font_bold = typo.headline_weight >= 600;
    }
    void set_typography_subtitle() {
        auto& typo = theme_manager::get().typography();
        font_size = typo.subtitle_size;
        font_bold = typo.subtitle_weight >= 600;
    }
    void set_typography_body() {
        auto& typo = theme_manager::get().typography();
        font_size = typo.body_size;
        font_bold = typo.body_weight >= 600;
    }
    void set_typography_caption() {
        auto& typo = theme_manager::get().typography();
        font_size = typo.caption_size;
        font_bold = false;
    }

    // 主题默认值
    //
    // 【库级缺陷修复 T5 / 2026-11-28】旧实现直接调 apply_theme_defaults()，
    // 那里会把**透明**的 bg_color 回填成 theme.palette().surface（不透明表面色）。
    // 而 render() 是「先判 bg_explicit（a>0 才画背景）→ 再 apply_label_theme()」，
    // 于是第一帧透明不画、apply 之后 bg 变成不透明白 —— 从第二帧起每帧都画一块
    // 主题白底，暗色界面上就是「label 白底 + 浅字」，把底图/面板整片盖住。
    // 示例侧此前只能逐个 label 手动 set_background_color(与面板同色) 规避。
    //
    // 正确语义：label 是**纯文本控件**，主题只负责文字色与边框色；
    // 背景保持「未显式设置即透明」，由所在面板/容器决定底色。
    // 显式设置过背景色（alpha > 0）的调用方行为完全不变 —— 仍然画那块背景。
    void apply_label_theme() {
        if (text_color.a == 0) text_color = theme_manager::get().palette().on_background;
        if (border_color.a == 0) border_color = theme_manager::get().palette().outline;
        // bg_color 不参与主题回填：transparent 保持 transparent
    }
};

class label : public control_base {
public:

    static constexpr control_type get_static_type() {
        return control_type::label;
    }
    
    static control_base* create() { return new label(); }

    label() = default;

    control_type get_type() const override {
        return control_type::label;
    }

    // ===== 文本属性 =====
    void set_text(const std::string& text) override {
        text_ = text;
    }

    const std::string& get_text() const override {
        return text_;
    }

    // ===== 样式设置（统一入口）=====
    void set_style(const label_style& s) { style_ = s; }
    const label_style& get_style() const { return style_; }
    label_style& get_style() { return style_; }

    // ===== 颜色设置（便捷方法，转发到 style_）=====
    void set_color(const color& c) { style_.text_color = c; }
    color get_color() const { return style_.text_color; }

    void set_text_color(const color& c) override { style_.text_color = c; }
    color get_text_color() const override { return style_.text_color; }

    void set_background_color(const color& c) override { style_.bg_color = c; }
    color get_background_color() const override { return style_.bg_color; }

    void set_border_color(const color& c) override { style_.border_color = c; }
    color get_border_color() const override { return style_.border_color; }
    void set_border_width(int w) override { style_.border_width = w; }
    int get_border_width() const override { return style_.border_width; }

    // ===== 字体设置（S11: 通过 font_manager 管理）=====
    void set_font_size(int size) { style_.font_size = size; }
    int get_font_size() const { return style_.font_size; }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font(style_.font_family, style_.font_size, font);
    }
    ui_font* get_font() const { return style_.get_effective_font(); }

    void set_font_family(const std::string& family) { style_.font_family = family; }
    const std::string& get_font_family() const { return style_.font_family; }

    void set_font_bold(bool bold) { style_.font_bold = bold; }
    bool get_font_bold() const { return style_.font_bold; }

    void set_font_italic(bool italic) { style_.font_italic = italic; }
    bool get_font_italic() const { return style_.font_italic; }

    void set_font_underline(bool underline) { style_.font_underline = underline; }
    bool get_font_underline() const { return style_.font_underline; }

    // ===== 对齐设置 =====
    void set_text_align(text_align_mode align) { style_.text_align = align; }
    text_align_mode get_text_align() const { return style_.text_align; }

    // ===== 文本换行和省略 =====
    void set_word_wrap(bool wrap) { style_.word_wrap = wrap; }
    bool get_word_wrap() const { return style_.word_wrap; }

    void set_text_ellipsis(bool ellipsis) {
        style_.text_ellipsis = ellipsis;
        text_policy_.ellipsis_enabled = ellipsis;
    }
    bool get_text_ellipsis() const { return style_.text_ellipsis; }

    void set_text_policy(const ui::widget::TextPolicy& policy) {
        control_base::set_text_policy(policy);
        style_.text_ellipsis = policy.ellipsis_enabled;
    }
    void set_ellipsis_enabled(bool enabled) { set_text_ellipsis(enabled); }

    bool is_text_truncated() const override {
        auto* font = style_.get_effective_font();
        auto width_of = [font](const std::string& s) {
            return text_metrics::text_width(font, s);
        };
        return ui::widget::is_text_truncated(text_, text_max_width(), text_policy_, width_of);
    }

    // ===== 阴影效果 =====
    void set_shadow_color(const color& c) { style_.shadow_color = c; }
    const color& get_shadow_color() const { return style_.shadow_color; }

    void set_shadow_offset(int x, int y) {
        style_.shadow_offset_x = x;
        style_.shadow_offset_y = y;
    }

    int get_shadow_offset_x() const { return style_.shadow_offset_x; }
    int get_shadow_offset_y() const { return style_.shadow_offset_y; }

    // ===== 渲染（主题化 + 圆角背景） =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 透明哨兵判定须在 apply_label_theme 之前：apply 之后透明背景仍是透明
        // （T5 修复后不再被回填成主题白），这里保留 bg_explicit 以兼容
        // 「第二帧才显式设置背景色」的调用序列。
        const bool bg_explicit = style_.bg_color.a > 0;
        style_.apply_label_theme();

        // 绘制背景（仅显式设置过背景色时；支持圆角）
        // 边框保持旧行为（label 不画边框），本修复只关掉主题白底回填。
        if (bg_explicit && style_.bg_color.a > 0) {
            if (style_.border_radius > 0) {
                renderer->draw_rounded_rect(bounds_, style_.border_radius,
                    style_.bg_color, color::transparent(), 0);
            } else {
                renderer->draw_rect(bounds_, style_.bg_color, color::transparent(), 0);
            }
        }

        // 绘制文本
        if (!text_.empty()) {
            draw_text(renderer);
        }
    }

protected:
    label_style style_;

    int text_max_width() const { return (std::max)(0, bounds_.width - 8); }

    // 绘制文本
    void draw_text(ui_renderer* renderer) {
        if (!renderer) return;

        ui_font* font = style_.get_effective_font();
        const auto width_of = [font](const std::string& s) {
            return text_metrics::text_width(font, s);
        };
        ui::widget::TextPolicy policy = text_policy_;
        policy.ellipsis_enabled = policy.ellipsis_enabled && style_.text_ellipsis;
        const std::string display = ui::widget::truncate_with_ellipsis(
            text_, text_max_width(), policy, width_of);
        const int text_width = width_of(display);

        // 使用字体度量（ascent/descent）计算真实文本高度，而非仅用 font_size。
        int font_ascent = style_.font_size;
        int font_descent = 0;
        if (font) {
            font_ascent = font->get_ascent();
            font_descent = -font->get_descent();
        }
        int text_height = font_ascent + font_descent;
        int text_x = bounds_.x + 4;
        int text_y = bounds_.y + (bounds_.height - text_height) / 2;

        if (style_.text_align == text_align_mode::center) {
            text_x = bounds_.x + (bounds_.width - text_width) / 2;
        } else if (style_.text_align == text_align_mode::right) {
            text_x = bounds_.x + bounds_.width - text_width - 4;
        }

        if (text_x < bounds_.x) text_x = bounds_.x + 2;
        if (text_y < bounds_.y) text_y = bounds_.y + 2;

        if (style_.shadow_color.a > 0) {
            point shadow_pos(text_x + style_.shadow_offset_x, text_y + style_.shadow_offset_y);
            renderer->draw_text(display, shadow_pos, font, style_.shadow_color);
        }

        point text_pos(text_x, text_y);
        renderer->draw_text(display, text_pos, font, style_.text_color);
    }
};

} // namespace control
} // namespace ui
