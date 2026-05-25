#pragma once

// 标签控件 - 重构版本
// 移除对 SDL2 的直接依赖，使用抽象渲染器接口

#include "../base.h"
#include "../../utils/color.h"
#include <unordered_map>
#include <string>

namespace ui {
namespace control {

class label : public control_base {
public:
    enum class text_align_mode {
        left,
        center,
        right
    };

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

    // ===== 颜色设置 =====
    void set_color(const color& c) {
        text_color_ = c;
    }

    color get_color() const {
        return text_color_;
    }

    void set_background_color(const color& c) {
        bg_color_ = c;
    }

    color get_background_color() const {
        return bg_color_;
    }

    // ===== 字体设置 =====
    void set_font_size(int size) {
        font_size_ = size;
    }

    int get_font_size() const {
        return font_size_;
    }

    void set_font(ui_font* font) { font_ = font; }
    ui_font* get_font() const { return font_; }

    void set_font_family(const std::string& family) { font_family_ = family; }
    const std::string& get_font_family() const { return font_family_; }

    void set_font_bold(bool bold) { font_bold_ = bold; }
    bool get_font_bold() const { return font_bold_; }

    void set_font_italic(bool italic) { font_italic_ = italic; }
    bool get_font_italic() const { return font_italic_; }

    void set_font_underline(bool underline) { font_underline_ = underline; }
    bool get_font_underline() const { return font_underline_; }

    // ===== 对齐设置 =====
    void set_align(int align) {
        align_ = align;
    }

    int get_align() const {
        return align_;
    }

    void set_text_align(text_align_mode align) { text_align_ = align; }
    text_align_mode get_text_align() const { return text_align_; }

    // ===== 文本换行和省略 =====
    void set_word_wrap(bool wrap) { word_wrap_ = wrap; }
    bool get_word_wrap() const { return word_wrap_; }

    void set_text_ellipsis(bool ellipsis) { text_ellipsis_ = ellipsis; }
    bool get_text_ellipsis() const { return text_ellipsis_; }

    // ===== 阴影效果 =====
    void set_shadow_color(const color& c) { shadow_color_ = c; }
    const color& get_shadow_color() const { return shadow_color_; }

    void set_shadow_offset(int x, int y) {
        shadow_offset_x_ = x;
        shadow_offset_y_ = y;
    }

    int get_shadow_offset_x() const { return shadow_offset_x_; }
    int get_shadow_offset_y() const { return shadow_offset_y_; }

    // ===== 数据存储 =====
    void set_data(const std::string& key, const std::string& value) override {
        custom_data_[key] = value;
    }

    std::string get_data(const std::string& key) const override {
        auto it = custom_data_.find(key);
        return (it != custom_data_.end()) ? it->second : "";
    }

    const std::unordered_map<std::string, std::string>& get_data_map() const {
        return custom_data_;
    }

    // ===== 渲染（核心改动：使用抽象渲染器） =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 绘制背景
        if (bg_color_.a > 0) {
            renderer->draw_rect(bounds_, bg_color_, color::transparent(), 0);
        }

        // 绘制文本
        if (!text_.empty()) {
            draw_text(renderer);
        }
    }

protected:
    color text_color_ = color::white();
    color bg_color_ = color::transparent();
    int font_size_ = 16;
    int align_ = 0;  // 0=left, 1=center, 2=right
    ui_font* font_ = nullptr;

    bool word_wrap_ = false;
    bool text_ellipsis_ = false;

    std::string font_family_;
    bool font_bold_ = false;
    bool font_italic_ = false;
    bool font_underline_ = false;

    text_align_mode text_align_ = text_align_mode::left;

    color shadow_color_ = color::transparent();
    int shadow_offset_x_ = 0;
    int shadow_offset_y_ = 0;

    std::unordered_map<std::string, std::string> custom_data_;

    // 绘制文本
    void draw_text(ui_renderer* renderer) {
        if (!renderer) return;

        // 计算文本位置
        int text_width = static_cast<int>(text_.length() * 7);  // 估算宽度
        int text_height = font_size_;
        int text_x = bounds_.x + 4;
        int text_y = bounds_.y + (bounds_.height - text_height) / 2;

        // 根据对齐方式调整 x 坐标
        if (align_ == 1) {  // center
            text_x = bounds_.x + (bounds_.width - text_width) / 2;
        } else if (align_ == 2) {  // right
            text_x = bounds_.x + bounds_.width - text_width - 4;
        }

        // 确保文本在边界内
        if (text_x < bounds_.x) text_x = bounds_.x + 2;
        if (text_y < bounds_.y) text_y = bounds_.y + 2;

        // 绘制阴影
        if (shadow_color_.a > 0) {
            point shadow_pos(text_x + shadow_offset_x_, text_y + shadow_offset_y_);
            renderer->draw_text(text_, shadow_pos, font_, shadow_color_);
        }

        // 绘制文本
        point text_pos(text_x, text_y);
        renderer->draw_text(text_, text_pos, font_, text_color_);
    }
};

} // namespace control
} // namespace ui
