#pragma once

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../core/text_metrics.h"
#include "../../theme.h"
#include <functional>
#include <string>
#include <vector>

namespace ui {
namespace control {

struct popup_button {
    std::string text;
    std::function<void()> callback;
    color bg_color = color::transparent();   // 从主题取 primary
    color text_color = color::transparent(); // 从主题取 on_primary
    int width = 80;
};

class popup : public control_base {
public:
    enum class popup_type {
        none,
        info,
        confirm,
        input,
        select,
        custom
    };

    static constexpr control_type get_static_type() {
        return control_type::popup_menu;
    }
    
    static control_base* create() { return new popup(); }

    popup() {
        visible_ = false;
        bounds_ = rect(0, 0, 400, 300);
    }

    control_type get_type() const override {
        return control_type::popup_menu;
    }

    void set_popup_type(popup_type type) { popup_type_ = type; }
    popup_type get_popup_type() const { return popup_type_; }

    void set_title(const std::string& title) { title_ = title; }
    const std::string& get_title() const { return title_; }

    // API 一致性：set_text/get_text 转发到 title
    void set_text(const std::string& text) override { set_title(text); }
    const std::string& get_text() const override { return get_title(); }

    void set_message(const std::string& msg) { message_ = msg; }
    const std::string& get_message() const { return message_; }

    void set_input_text(const std::string& text) { input_text_ = text; }
    const std::string& get_input_text() const { return input_text_; }

    void add_button(const popup_button& btn) { buttons_.push_back(btn); }
    void clear_buttons() { buttons_.clear(); }
    const std::vector<popup_button>& get_buttons() const { return buttons_; }

    void add_select_item(const std::string& item) { select_items_.push_back(item); }
    void clear_select_items() { select_items_.clear(); }
    const std::vector<std::string>& get_select_items() const { return select_items_; }
    int get_selected_index() const { return selected_index_; }

    void set_on_confirm(std::function<void(bool)> cb) { on_confirm_ = cb; }
    void set_on_input(std::function<void(const std::string&)> cb) { on_input_ = cb; }
    void set_on_select(std::function<void(int)> cb) { on_select_ = cb; }

    void show() {
        visible_ = true;
        input_focused_ = true;
        is_opening_ = true;
        is_closing_ = false;
        open_progress_ = 0.0f;
        open_scale_ = 0.9f;
    }

    void hide() {
        is_opening_ = false;
        is_closing_ = true;
        input_text_.clear();
        selected_index_ = -1;
    }

    bool is_visible() const { return visible_; }

    void set_window_size(int width, int height) {
        window_width_ = width;
        window_height_ = height;
        update_position();
    }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 更新动画状态
        update_animation();

        int overlay_w = window_width_ > 0 ? window_width_ : 800;
        int overlay_h = window_height_ > 0 ? window_height_ : 600;

        auto& pal = theme_manager::get().palette();
        renderer->set_blend_mode(blend_mode::alpha);
        
        // 绘制遮罩层（淡入动画）
        if (open_progress_ > 0.01f) {
            color mask_color = pal.scrim;
            mask_color.a = static_cast<uint8_t>(mask_color.a * open_progress_);
            renderer->draw_rect(rect(0, 0, overlay_w, overlay_h), mask_color, color::transparent(), 0);
        }

        update_position();
        
        // 应用缩放动画
        int popup_w = static_cast<int>(bounds_.width * open_scale_);
        int popup_h = static_cast<int>(bounds_.height * open_scale_);
        int popup_x = bounds_.x + (bounds_.width - popup_w) / 2;
        int popup_y = bounds_.y + (bounds_.height - popup_h) / 2;
        rect popup_rect(popup_x, popup_y, popup_w, popup_h);
        
        renderer->draw_rounded_rect(popup_rect, 8, pal.surface, pal.outline, 1);

        int tx = popup_x + 16;
        int ty = popup_y + 16;

        if (!title_.empty()) {
            renderer->draw_text(title_, point(tx, ty), font_manager::instance().get_default_font(), pal.on_surface);
            ty += 28;
        }

        if (!message_.empty()) {
            auto* font = font_manager::instance().get_default_font();
            for (const auto& line : wrap_message_lines()) {
                if (!line.empty()) {
                    renderer->draw_text(line, point(tx, ty), font, pal.on_surface_variant);
                }
                ty += kMessageLineHeight;
            }
        }

        if (popup_type_ == popup_type::input) {
            render_input_box(renderer, tx, ty);
            ty += 36;
        }

        if (popup_type_ == popup_type::select && !select_items_.empty()) {
            render_select_list(renderer, tx, ty);
            ty += static_cast<int>(select_items_.size()) * 26 + 10;
        }

        render_buttons(renderer, ty);
    }

    bool handle_event(ui_event& e) override {
        if (!visible_) return false;

        if (e.type == ui_event_type::key_down) {
            auto* k = e.key();
            if (k) {
                auto key = static_cast<ui_key_code>(k->key_code);
                if (key == ui_key_code::escape) {
                    hide();
                    if (on_confirm_) on_confirm_(false);
                    return true;
                }
                if (key == ui_key_code::enter) {
                    confirm();
                    return true;
                }
                if (key == ui_key_code::backspace && input_focused_) {
                    if (!input_text_.empty()) input_text_.pop_back();
                    return true;
                }
                if (popup_type_ == popup_type::select) {
                    if (key == ui_key_code::up) {
                        if (selected_index_ > 0) selected_index_--;
                        return true;
                    }
                    if (key == ui_key_code::down) {
                        if (selected_index_ < static_cast<int>(select_items_.size()) - 1) selected_index_++;
                        return true;
                    }
                }
            }
        }

        if (e.type == ui_event_type::text_input && input_focused_) {
            auto* t = e.text();
            if (t && !t->text.empty()) {
                input_text_ += t->text;
            }
            return true;
        }

        if (e.type == ui_event_type::mouse_button_down) {
            auto* m = e.mouse();
            if (m) return handle_mouse_click(m->x, m->y);
        }

        return true;
    }

    void set_font(ui_font* font) {
        if (font) font_manager::instance().register_font("default", 16, font);
    }
    ui_font* get_font() const { return font_manager::instance().get_default_font(); }

private:
    popup_type popup_type_ = popup_type::none;
    std::string title_;
    std::string message_;
    std::string input_text_;
    std::vector<popup_button> buttons_;
    std::vector<std::string> select_items_;
    int selected_index_ = -1;
    bool input_focused_ = false;
    static constexpr int kPopupWidth = 400;
    static constexpr int kContentPadding = 16;
    static constexpr int kMessageLineHeight = 24;
    int window_width_ = 0;
    int window_height_ = 0;

    std::function<void(bool)> on_confirm_;
    std::function<void(const std::string&)> on_input_;
    std::function<void(int)> on_select_;

    // 动画相关
    float open_progress_ = 0.0f;         // 打开进度
    float open_scale_ = 0.9f;            // 打开缩放
    bool is_opening_ = false;            // 是否正在打开
    bool is_closing_ = false;            // 是否正在关闭
    float animation_speed_ = 5.0f;       // 动画速度

    void update_position() {
        int popup_w = kPopupWidth;
        int popup_h = calculate_height();
        int px = (window_width_ - popup_w) / 2;
        int py = (window_height_ - popup_h) / 2;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        bounds_ = rect(px, py, popup_w, popup_h);
    }

    // 更新动画状态
    void update_animation() {
        if (is_opening_) {
            open_progress_ += animation_speed_ * 0.016f;
            if (open_progress_ >= 1.0f) {
                open_progress_ = 1.0f;
                is_opening_ = false;
            }
            open_scale_ = 0.9f + 0.1f * open_progress_;
        } else if (is_closing_) {
            open_progress_ -= animation_speed_ * 0.016f;
            if (open_progress_ <= 0.0f) {
                open_progress_ = 0.0f;
                is_closing_ = false;
                visible_ = false;
            }
            open_scale_ = 0.9f + 0.1f * open_progress_;
        }
    }

    // 弹窗消息按 400px 白框内宽折行，渲染与高度计算共用同一口径（UTF-8/CJK 安全）
    std::vector<std::string> wrap_message_lines() const {
        if (message_.empty()) return {};
        auto* font = font_manager::instance().get_default_font();
        return text_metrics::wrap_text(font, message_, kPopupWidth - 2 * kContentPadding, 16);
    }

    int message_line_count() const {
        return static_cast<int>(wrap_message_lines().size());
    }

    int calculate_height() const {
        int h = 32;
        if (!title_.empty()) h += 28;
        if (!message_.empty()) h += kMessageLineHeight * message_line_count();
        if (popup_type_ == popup_type::input) h += 36;
        if (popup_type_ == popup_type::select) h += static_cast<int>(select_items_.size()) * 26 + 10;
        h += 50;
        return h;
    }

    void render_input_box(ui_renderer* renderer, int x, int y) {
        auto& pal = theme_manager::get().palette();
        rect input_rect(x, y, bounds_.width - 32, 28);
        renderer->draw_rounded_rect(input_rect, 4, pal.background, pal.outline, 1);
        std::string display = input_text_ + (input_focused_ ? "|" : "");
        renderer->draw_text(display, point(x + 6, y + 5), font_manager::instance().get_default_font(), pal.on_background);
    }

    void render_select_list(ui_renderer* renderer, int x, int y) {
        auto& pal = theme_manager::get().palette();
        for (int i = 0; i < static_cast<int>(select_items_.size()); ++i) {
            rect item_rect(x - 4, y + i * 26, bounds_.width - 24, 24);
            bool is_selected = (i == selected_index_);
            if (is_selected) {
                renderer->draw_rounded_rect(item_rect, 4, pal.primary_container, color::transparent(), 0);
            }
            color text_color = is_selected ? pal.primary : pal.on_surface;
            renderer->draw_text(select_items_[i], point(x, y + i * 26 + 3), font_manager::instance().get_default_font(), text_color);
        }
    }

    void render_buttons(ui_renderer* renderer, int /*y*/) {
        auto& pal = theme_manager::get().palette();
        int btn_y = bounds_.y + bounds_.height - 46;
        int total_width = 0;
        for (const auto& btn : buttons_) {
            total_width += btn.width + 10;
        }
        total_width -= 10;

        int btn_x = bounds_.x + (bounds_.width - total_width) / 2;
        if (btn_x < bounds_.x + 16) btn_x = bounds_.x + 16;

        button_rects_.clear();
        for (const auto& btn : buttons_) {
            rect btn_rect(btn_x, btn_y, btn.width, 30);
            button_rects_.push_back(btn_rect);
            color btn_bg = btn.bg_color.a > 0 ? btn.bg_color : pal.primary;
            color btn_text = btn.text_color.a > 0 ? btn.text_color : pal.on_primary;
            renderer->draw_rounded_rect(btn_rect, 4, btn_bg, pal.outline, 1);
            int text_x = btn_x + (btn.width - static_cast<int>(btn.text.size() * 9)) / 2;
            renderer->draw_text(btn.text, point(text_x, btn_y + 6), font_manager::instance().get_default_font(), btn_text);
            btn_x += btn.width + 10;
        }
    }

    bool handle_mouse_click(int mx, int my) {
        if (popup_type_ == popup_type::select && !select_items_.empty()) {
            int list_y = bounds_.y + 16;
            if (!title_.empty()) list_y += 28;
            if (!message_.empty()) list_y += kMessageLineHeight * message_line_count();

            for (int i = 0; i < static_cast<int>(select_items_.size()); ++i) {
                rect item_rect(bounds_.x + 12, list_y + i * 26, bounds_.width - 24, 24);
                if (item_rect.contains(mx, my)) {
                    selected_index_ = i;
                    if (on_select_) on_select_(i);
                    hide();
                    return true;
                }
            }
        }

        for (size_t i = 0; i < button_rects_.size() && i < buttons_.size(); ++i) {
            if (button_rects_[i].contains(mx, my)) {
                if (buttons_[i].callback) {
                    buttons_[i].callback();
                }
                hide();
                return true;
            }
        }

        rect input_rect(bounds_.x + 16, bounds_.y + calculate_height() - 82, bounds_.width - 32, 28);
        if (popup_type_ == popup_type::input && input_rect.contains(mx, my)) {
            input_focused_ = true;
            return true;
        }

        if (!bounds_.contains(mx, my)) {
            hide();
            if (on_confirm_) on_confirm_(false);
            return true;
        }

        return true;
    }

    void confirm() {
        switch (popup_type_) {
            case popup_type::confirm:
                if (on_confirm_) on_confirm_(true);
                break;
            case popup_type::input:
                if (on_input_) on_input_(input_text_);
                break;
            case popup_type::select:
                if (selected_index_ >= 0 && on_select_) on_select_(selected_index_);
                break;
            default:
                break;
        }
        hide();
    }

    std::vector<rect> button_rects_;
};

class popup_manager {
public:
    static popup_manager& instance() {
        static popup_manager mgr;
        return mgr;
    }

    void show_info(const std::string& title, const std::string& message, std::function<void()> on_close = nullptr) {
        current_popup_ = std::make_unique<popup>();
        current_popup_->set_popup_type(popup::popup_type::info);
        current_popup_->set_title(title);
        current_popup_->set_message(message);

        popup_button ok_btn;
        ok_btn.text = "确定";
        ok_btn.bg_color = color(70, 130, 220);
        ok_btn.callback = on_close;
        current_popup_->add_button(ok_btn);

        current_popup_->set_window_size(window_width_, window_height_);
        current_popup_->show();
    }

    void show_confirm(const std::string& title, const std::string& message, std::function<void(bool)> on_result) {
        current_popup_ = std::make_unique<popup>();
        current_popup_->set_popup_type(popup::popup_type::confirm);
        current_popup_->set_title(title);
        current_popup_->set_message(message);
        current_popup_->set_on_confirm(on_result);

        popup_button yes_btn;
        yes_btn.text = "是";
        yes_btn.bg_color = color(46, 204, 113);
        yes_btn.width = 80;
        yes_btn.callback = [this, on_result]() { if (on_result) on_result(true); };
        current_popup_->add_button(yes_btn);

        popup_button no_btn;
        no_btn.text = "否";
        no_btn.bg_color = color(231, 76, 60);
        no_btn.width = 80;
        no_btn.callback = [this, on_result]() { if (on_result) on_result(false); };
        current_popup_->add_button(no_btn);

        current_popup_->set_window_size(window_width_, window_height_);
        current_popup_->show();
    }

    void show_input(const std::string& title, const std::string& placeholder, std::function<void(const std::string&)> on_submit) {
        current_popup_ = std::make_unique<popup>();
        current_popup_->set_popup_type(popup::popup_type::input);
        current_popup_->set_title(title);
        current_popup_->set_message(placeholder);
        current_popup_->set_on_input(on_submit);

        popup_button ok_btn;
        ok_btn.text = "确定";
        ok_btn.bg_color = color(70, 130, 220);
        ok_btn.callback = [this, on_submit]() {
            if (on_submit && current_popup_) {
                on_submit(current_popup_->get_input_text());
            }
        };
        current_popup_->add_button(ok_btn);

        popup_button cancel_btn;
        cancel_btn.text = "取消";
        cancel_btn.callback = []() {};
        current_popup_->add_button(cancel_btn);

        current_popup_->set_window_size(window_width_, window_height_);
        current_popup_->show();
    }

    void show_select(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> on_select) {
        current_popup_ = std::make_unique<popup>();
        current_popup_->set_popup_type(popup::popup_type::select);
        current_popup_->set_title(title);
        current_popup_->set_on_select(on_select);

        for (const auto& item : items) {
            current_popup_->add_select_item(item);
        }

        popup_button cancel_btn;
        cancel_btn.text = "取消";
        cancel_btn.callback = []() {};
        current_popup_->add_button(cancel_btn);

        current_popup_->set_window_size(window_width_, window_height_);
        current_popup_->show();
    }

    popup* get_current_popup() { return current_popup_.get(); }
    bool has_popup() const { return current_popup_ && current_popup_->is_visible(); }

    void set_window_size(int w, int h) {
        if (current_popup_) {
            current_popup_->set_window_size(w, h);
        }
        window_width_ = w;
        window_height_ = h;
    }

    void set_font(ui_font* font) {
        if (current_popup_) {
            current_popup_->set_font(font);
        }
        if (font) font_manager::instance().register_font("default", 16, font);
    }

    void render(ui_renderer* renderer) {
        if (current_popup_ && current_popup_->is_visible()) {
            current_popup_->render(renderer);
        }
    }

    bool handle_event(ui_event& e) {
        if (current_popup_ && current_popup_->is_visible()) {
            return current_popup_->handle_event(e);
        }
        return false;
    }

    void close() {
        if (current_popup_) {
            current_popup_->hide();
        }
    }

private:
    popup_manager() = default;
    std::unique_ptr<popup> current_popup_;
    int window_width_ = 0;
    int window_height_ = 0;
};

}
}
