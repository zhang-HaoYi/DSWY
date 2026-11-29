#pragma once

// 下拉菜单控件（ComboBox 风格）
// 点击显示下拉列表，选择后更新显示值
// 依赖 popup.h 实现下拉面板
// 支持键盘导航（上下箭头、Enter、Escape）
// 支持下拉方向自动适配（下方空间不足时向上展开）

#include "../base.h"
#include "../../core/ui_types.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/style.h"
#include "../../theme.h"
#include <functional>
#include <string>
#include <vector>

namespace ui {
namespace control {

// 下拉菜单样式结构体
struct dropdown_style : public style {
    color arrow_color = color::transparent();     // 默认取 theme.palette.on_surface
    color hover_item_bg = color::transparent();   // 默认取 theme.palette.surface_variant
    color selected_item_bg = color::transparent();// 默认取 theme.palette.primary_container
    color selected_text_color = color::transparent();// 默认取 theme.palette.on_primary_container
    color popup_bg = color::transparent();        // 默认取 theme.palette.surface
    color popup_border = color::transparent();    // 默认取 theme.palette.outline
    int item_height = 28;
    int popup_max_height = 200;
    int arrow_size = 12;
    int padding_left = 8;

    void apply_dropdown_theme() {
        auto& pal = theme_manager::get().palette();
        if (arrow_color.a == 0)      arrow_color = pal.on_surface;
        if (hover_item_bg.a == 0)    hover_item_bg = pal.surface_variant;
        if (selected_item_bg.a == 0) selected_item_bg = pal.primary_container;
        if (selected_text_color.a == 0) selected_text_color = pal.on_primary_container;
        if (popup_bg.a == 0)         popup_bg = pal.surface;
        if (popup_border.a == 0)     popup_border = pal.outline;
        if (text_color.a == 0)       text_color = pal.on_surface;
        if (bg_color.a == 0)         bg_color = pal.surface;  // 使用 bg_color（继承自 style）
        if (border_color.a == 0)     border_color = pal.outline;
        border_radius = theme_manager::get().metrics().border_radius_sm;
    }
};

class dropdown : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::dropdown;
    }

    static control_base* create() { return new dropdown(); }

    dropdown() = default;

    ~dropdown() override {
        // popup_ 由场景管理，不在此释放
    }

    control_type get_type() const override {
        return control_type::dropdown;
    }

    // ===== 文本属性（显示文本） =====
    void set_text(const std::string& text) override {
        // 直接设置显示文本（不改变 items）
        display_text_ = text;
    }

    const std::string& get_text() const override {
        return display_text_;
    }

    // ===== 项目管理 =====
    void add_item(const std::string& text) {
        items_.push_back({text, false});
    }

    void add_separator() {
        items_.push_back({"", true});
    }

    void clear_items() {
        items_.clear();
        selected_index_ = -1;
        display_text_ = "";
    }

    size_t item_count() const { return items_.size(); }

    const std::string& item_at(size_t idx) const {
        static std::string empty;
        if (idx >= items_.size()) return empty;
        return items_[idx].text;
    }

    // ===== 选中项管理 =====
    void set_selected_index(int idx) {
        if (idx < -1 || idx >= static_cast<int>(items_.size())) return;
        selected_index_ = idx;
        if (idx >= 0 && !items_[idx].is_separator) {
            display_text_ = items_[idx].text;
        }
        if (on_select_handler_) on_select_handler_(idx);
    }

    int selected_index() const { return selected_index_; }
    const std::string& selected_text() const {
        static std::string empty;
        if (selected_index_ < 0 || selected_index_ >= static_cast<int>(items_.size())) return empty;
        return items_[selected_index_].text;
    }

    void set_selected_text(const std::string& text) {
        for (size_t i = 0; i < items_.size(); ++i) {
            if (!items_[i].is_separator && items_[i].text == text) {
                set_selected_index(static_cast<int>(i));
                return;
            }
        }
    }

    // ===== 下拉展开/收起 =====
    bool is_open() const { return is_open_; }

    // 获取下拉方向（true = 向上展开）
    bool is_dropup() const { return is_dropup_; }

    // 设置容器边界（用于自动适配下拉方向）
    void set_container_bounds(const rect& bounds) { container_bounds_ = bounds; }

    void open_popup() {
        if (is_open_ || items_.empty()) return;
        is_open_ = true;

        // 计算弹出列表高度
        int popup_h = std::min(static_cast<int>(items_.size()) * style_.item_height, style_.popup_max_height);
        int popup_w = bounds_.width;
        int popup_x = bounds_.x;

        // 自动适配下拉方向：检查下方空间
        int space_below = container_bounds_.height > 0 
            ? container_bounds_.y + container_bounds_.height - (bounds_.y + bounds_.height)
            : 1000;  // 无容器边界时默认下方空间充足
        int space_above = container_bounds_.height > 0 
            ? bounds_.y - container_bounds_.y
            : 1000;

        is_dropup_ = (space_below < popup_h && space_above > space_below);

        int popup_y;
        if (is_dropup_) {
            // 向上展开：弹出列表在按钮上方
            popup_y = bounds_.y - popup_h;
        } else {
            // 向下展开：弹出列表在按钮下方
            popup_y = bounds_.y + bounds_.height;
        }

        // 创建临时 popup 来显示列表
        popup_rect_ = rect(popup_x, popup_y, popup_w, popup_h);

        // 初始化键盘导航索引
        keyboard_index_ = selected_index_;

        // 通知场景打开下拉
        if (on_open_handler_) on_open_handler_(&popup_rect_, this);
    }

    void close_popup() {
        if (!is_open_) return;
        is_open_ = false;
        is_dropup_ = false;
        hovered_index_ = -1;
        keyboard_index_ = -1;
        if (on_close_handler_) on_close_handler_(this);
    }

    void toggle_popup() {
        if (is_open_) close_popup();
        else open_popup();
    }

    // ===== 键盘导航 =====
    bool on_key_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* k = e.key();
        if (!k) return false;

        if (!is_open_) {
            // 未展开时，Enter/Space 打开下拉
            if (k->key_code == static_cast<int>(ui_key_code::enter) || 
                k->key_code == static_cast<int>(ui_key_code::space)) {
                open_popup();
                return true;
            }
            return false;
        }

        // 展开时的键盘导航
        if (k->key_code == static_cast<int>(ui_key_code::up)) {
            navigate_up();
            return true;
        }
        if (k->key_code == static_cast<int>(ui_key_code::down)) {
            navigate_down();
            return true;
        }
        if (k->key_code == static_cast<int>(ui_key_code::enter)) {
            confirm_selection();
            return true;
        }
        if (k->key_code == static_cast<int>(ui_key_code::escape)) {
            close_popup();
            return true;
        }
        if (k->key_code == static_cast<int>(ui_key_code::home)) {
            navigate_first();
            return true;
        }
        if (k->key_code == static_cast<int>(ui_key_code::end)) {
            navigate_last();
            return true;
        }
        return false;
    }

    // 导航到上一项（跳过分隔符）
    void navigate_up() {
        if (items_.empty()) return;
        int idx = keyboard_index_ < 0 ? 0 : keyboard_index_;
        do {
            idx--;
            if (idx < 0) idx = static_cast<int>(items_.size()) - 1;  // 循环到末尾
        } while (idx >= 0 && idx < static_cast<int>(items_.size()) && items_[idx].is_separator);
        keyboard_index_ = idx;
        hovered_index_ = idx;
    }

    // 导航到下一项（跳过分隔符）
    void navigate_down() {
        if (items_.empty()) return;
        int idx = keyboard_index_ < 0 ? 0 : keyboard_index_;
        do {
            idx++;
            if (idx >= static_cast<int>(items_.size())) idx = 0;  // 循环到开头
        } while (idx >= 0 && idx < static_cast<int>(items_.size()) && items_[idx].is_separator);
        keyboard_index_ = idx;
        hovered_index_ = idx;
    }

    // 导航到第一项（跳过分隔符）
    void navigate_first() {
        if (items_.empty()) return;
        for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
            if (!items_[i].is_separator) {
                keyboard_index_ = i;
                hovered_index_ = i;
                break;
            }
        }
    }

    // 导航到最后一项（跳过分隔符）
    void navigate_last() {
        if (items_.empty()) return;
        for (int i = static_cast<int>(items_.size()) - 1; i >= 0; --i) {
            if (!items_[i].is_separator) {
                keyboard_index_ = i;
                hovered_index_ = i;
                break;
            }
        }
    }

    // 确认当前键盘选择
    void confirm_selection() {
        if (keyboard_index_ >= 0 && keyboard_index_ < static_cast<int>(items_.size())) {
            if (!items_[keyboard_index_].is_separator) {
                set_selected_index(keyboard_index_);
            }
        }
        close_popup();
    }

    // ===== 回调 =====
    using select_handler = std::function<void(int index)>;
    using popup_handler = std::function<void(const rect* popup_rect, void* owner)>;

    void on_select(select_handler handler) { on_select_handler_ = handler; }
    void on_open(popup_handler handler) { on_open_handler_ = handler; }
    void on_close(std::function<void(void* owner)> handler) { on_close_handler_ = handler; }

    // 处理下拉列表中的点击（由外部场景协调）
    bool handle_popup_click(int mx, int my) {
        if (!is_open_) return false;
        if (!popup_rect_.contains(mx, my)) {
            close_popup();
            return false;
        }
        int rel_y = my - popup_rect_.y;
        int idx = rel_y / style_.item_height;
        if (idx >= 0 && idx < static_cast<int>(items_.size()) && !items_[idx].is_separator) {
            set_selected_index(idx);
            close_popup();
            return true;
        }
        return false;
    }

    // 处理下拉列表中的 hover
    void handle_popup_hover(int mx, int my) {
        if (!is_open_) return;
        if (!popup_rect_.contains(mx, my)) {
            hovered_index_ = -1;
            return;
        }
        int rel_y = my - popup_rect_.y;
        int idx = rel_y / style_.item_height;
        if (idx >= 0 && idx < static_cast<int>(items_.size())) {
            hovered_index_ = idx;
            keyboard_index_ = idx;  // 同步键盘索引
        }
    }

    // ===== 样式设置 =====
    void set_style(const dropdown_style& s) { style_ = s; }
    const dropdown_style& get_style() const { return style_; }
    dropdown_style& get_style() { return style_; }

    void set_font_size(int size) { style_.font_size = size; }
    int get_font_size() const { return style_.font_size; }

    // ===== 事件处理 =====
    bool on_mouse_down(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;

        // 检查是否点击了下拉列表项目
        if (is_open_ && popup_rect_.contains(m->x, m->y)) {
            return handle_popup_click(m->x, m->y);
        }

        if (!hit_test(m->x, m->y)) {
            if (is_open_) close_popup();
            return false;
        }

        state_ = control_state::pressed;
        toggle_popup();
        return true;
    }

    bool on_mouse_move(ui_event& e) override {
        if (!enabled_ || !visible_) return false;
        auto* m = e.mouse();
        if (!m) return false;

        if (is_open_) {
            handle_popup_hover(m->x, m->y);
            return true;
        }
        return false;
    }

    bool on_mouse_enter() override {
        if (!enabled_ || !visible_) return false;
        if (state_ != control_state::pressed) state_ = control_state::hovered;
        return true;
    }

    bool on_mouse_leave() override {
        if (!enabled_ || !visible_) return false;
        if (!is_open_ && state_ != control_state::pressed) state_ = control_state::normal;
        return true;
    }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        style_.apply_dropdown_theme();

        // 绘制主按钮区域（使用 bg_color 继承自 style）
        renderer->draw_rounded_rect(bounds_, style_.border_radius, style_.bg_color,
                                    style_.border_color, is_open_ ? 2 : 1);

        // 绘制选中/显示文本
        if (!display_text_.empty()) {
            int text_x = bounds_.x + style_.padding_left;
            int font_ascent = style_.font_size;
            int font_descent = 0;
            if (auto* font = style_.get_effective_font()) {
                font_ascent = font->get_ascent();
                font_descent = -font->get_descent();
            }
            int text_y = bounds_.y + (bounds_.height - (font_ascent + font_descent)) / 2;
            point text_pos(text_x, text_y);
            renderer->draw_text(display_text_, text_pos, style_.get_effective_font(), style_.text_color);
        }

        // 绘制下拉箭头（向上展开时箭头翻转）
        // 用逐行 draw_rect 拼实心三角：draw_line 的 1px 线在本后端只有约 10% 覆盖率，
        // 深底上几乎看不见（人工验收 ⑥：下拉按钮任何状态都要清晰可见）
        const int asz = style_.arrow_size < 3 ? 3 : style_.arrow_size;
        const int arrow_x = bounds_.x + bounds_.width - asz - 6;
        const int arrow_y = bounds_.y + (bounds_.height - asz) / 2;
        for (int r = 0; r < asz; ++r) {
            const int w = is_dropup_ ? (r + 1) : (asz - r);   // 展开方向决定尖端朝向
            const int x = arrow_x + (asz - w) / 2;
            renderer->draw_rect(rect(x, arrow_y + r, w, 1), style_.arrow_color);
        }

        // 绘制下拉列表框
        if (is_open_) {
            render_popup_list(renderer);
        }
    }

protected:
    void render_popup_list(ui_renderer* renderer) {
        // 绘制下拉面板背景（圆角填充 + 边框 + 阴影）
        // 注：此处曾追加一处 draw_rect 底衬（T4 人工验收 ④）。当时①本后端
        // draw_rounded_rect 的填充路径大面积缺墨（SDF 片元覆盖率方向写反，填充区
        // alpha=0，popup_bg=#2B3540 根本没上屏，非悬浮项呈异色 #12124D），②
        // draw_shadow 的多层同尺寸矩形压在弹层内部遮住内容。两处根因已分别修复：
        // 圆角填充见 src/ui_rhi/rhi_ui_renderer.cpp（几何重写）与
        // include/UI/Window/backend/rhi/shaders/ui_sdf_shader.h（覆盖率）；
        // 阴影改由 draw_shadow 在圆角矩形**外侧**扩边绘制（不再压内部）。
        // 因此这层底衬可以移除，弹层靠自身圆角填充即可正确显色。
        renderer->draw_rounded_rect(popup_rect_, style_.border_radius, style_.popup_bg, style_.popup_border, 1);

        // 绘制阴影效果
        renderer->draw_shadow(popup_rect_, 4);

        // 绘制每个项目
        for (size_t i = 0; i < items_.size(); ++i) {
            rect item_rect(
                popup_rect_.x,
                popup_rect_.y + static_cast<int>(i) * style_.item_height,
                popup_rect_.width,
                style_.item_height
            );

            if (items_[i].is_separator) {
                // 分割线
                int line_y = item_rect.y + item_rect.height / 2;
                renderer->draw_line(
                    point(item_rect.x + 4, line_y),
                    point(item_rect.x + item_rect.width - 4, line_y),
                    style_.popup_border, 1);
                continue;
            }

            bool is_hovered = (static_cast<int>(i) == hovered_index_);
            bool is_selected = (static_cast<int>(i) == selected_index_);
            bool is_keyboard_focus = (static_cast<int>(i) == keyboard_index_);

            // 键盘焦点或 hover 高亮
            if (is_keyboard_focus || is_hovered) {
                renderer->draw_rect(item_rect, style_.hover_item_bg, color::transparent(), 0);
            } else if (is_selected) {
                renderer->draw_rect(item_rect, style_.selected_item_bg, color::transparent(), 0);
            }

            color item_text_color = is_selected ? style_.selected_text_color : style_.text_color;

            int text_x = item_rect.x + style_.padding_left;
            int item_font_ascent = style_.font_size;
            int item_font_descent = 0;
            if (auto* ifont = style_.get_effective_font()) {
                item_font_ascent = ifont->get_ascent();
                item_font_descent = -ifont->get_descent();
            }
            int text_y = item_rect.y + (style_.item_height - (item_font_ascent + item_font_descent)) / 2;
            renderer->draw_text(items_[i].text, point(text_x, text_y), style_.get_effective_font(), item_text_color);
        }
    }

    struct dropdown_item {
        std::string text;
        bool is_separator = false;
    };

    std::vector<dropdown_item> items_;
    std::string display_text_;
    int selected_index_ = -1;
    int hovered_index_ = -1;
    int keyboard_index_ = -1;  // 键盘导航焦点索引
    bool is_open_ = false;
    bool is_dropup_ = false;   // 向上展开标志
    rect popup_rect_;
    rect container_bounds_;    // 容器边界（用于方向适配）
    dropdown_style style_;

    select_handler on_select_handler_;
    popup_handler on_open_handler_;
    std::function<void(void* owner)> on_close_handler_;
};

} // namespace control
} // namespace ui
