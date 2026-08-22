#pragma once

/**
 * @file i18n_label.h
 * @brief 国际化标签控件 - 支持多语言文本切换
 *
 * terminal_i18n_label：继承 terminal_widget 基类，提供：
 *   - 直接文本设置（set_text / get_text）
 *   - 多语言键值对设置（set_source_text + set_translations）
 *   - 语言切换（set_language）
 *   - 主题兼容渲染
 */

#include "widget.h"
#include "../primitives.h"
#include <string>
#include <unordered_map>

namespace ui {
namespace terminal {

/// @brief 国际化标签控件
class terminal_i18n_label : public terminal_widget {
public:
    terminal_i18n_label() = default;
    explicit terminal_i18n_label(const rect& r) { set_bounds(r); }

    // ===== 文本设置 =====

    /// @brief 设置直接文本（不走翻译）
    void set_text_direct(const std::string& text) {
        direct_text_ = text;
        use_direct_ = true;
    }

    /// @brief 设置/获取文本（兼容基类接口）
    void set_text(const std::string& text) override {
        direct_text_ = text;
        use_direct_ = true;
    }

    const std::string& get_text() const override {
        if (use_direct_) return direct_text_;
        // 查找当前语言的翻译
        auto it = translations_.find(current_lang_);
        if (it != translations_.end()) return it->second;
        // 回退到源文本
        return source_text_;
    }

    // ===== 多语言支持 =====

    /// @brief 设置源文本（中文）并注册翻译
    void set_source_text(const std::string& text) {
        source_text_ = text;
        use_direct_ = false;
    }

    const std::string& get_source_text() const { return source_text_; }

    /// @brief 设置特定语言的翻译
    void set_translation(const std::string& lang, const std::string& text) {
        translations_[lang] = text;
    }

    /// @brief 设置当前语言
    void set_language(const std::string& lang) {
        current_lang_ = lang;
    }

    const std::string& get_language() const { return current_lang_; }

    // ===== 更新与渲染 =====

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        terminal_color fg = pal.fg;
        terminal_color bg = pal.bg;

        // 背景填充
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', fg, bg});

        // 绘制文本
        cvs.draw_text_bounded(b.x, b.y, b.width, get_text(), fg, bg);
    }

private:
    std::string direct_text_;
    std::string source_text_;
    std::string current_lang_ = "en";
    std::unordered_map<std::string, std::string> translations_;
    bool use_direct_ = true;
};

} // namespace terminal
} // namespace ui
