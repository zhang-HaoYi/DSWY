// property_grid —— 绘制与编辑器布局
// 本文件：layout_editors / render / draw_row / draw_row_value / draw_toolbar /
//         draw_scrollbars（绘制契约见 API 设计定稿 §6.4：
//         弹层必须在 pop_scissor 之后画，否则被自身滚动裁剪切掉）

#include <UI/Window/control/model/property_grid.h>
#include <UI/Widget/text_policy.h>
#include <UI/Window/core/text_metrics.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace ui {
namespace control {

namespace {

// 数值 / 文本行的显示文本
std::string render_field_text(const property_row& row) {
    if (row.kind == property_row_kind::spinbox) {
        if (row.value.kind == property_value_kind::integer) {
            return std::to_string(row.value.i);
        }
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.*f", row.spin_decimals, row.value.as_real());
        return std::string(buf);
    }
    return row.value.as_string();
}

// 值列只读展示文本（label / readonly 行）
std::string render_value_text(const property_row& row) {
    switch (row.value.kind) {
        case property_value_kind::boolean:
            // ASCII 文案（SDL2 字体无 ✓/✗ 字形，渲染成方框）
            return row.value.as_boolean() ? "true" : "false";
        case property_value_kind::integer:
            return std::to_string(row.value.as_integer());
        case property_value_kind::real: {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%g", row.value.as_real());
            return std::string(buf);
        }
        case property_value_kind::string:
            return row.value.as_string();
        case property_value_kind::color: {
            color c = row.value.as_color();
            if (row.color_allow_alpha) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%d; %d; %d; %d",
                              static_cast<int>(c.r), static_cast<int>(c.g),
                              static_cast<int>(c.b), static_cast<int>(c.a));
                return std::string(buf);
            }
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%d; %d; %d",
                          static_cast<int>(c.r), static_cast<int>(c.g),
                          static_cast<int>(c.b));
            return std::string(buf);
        }
        case property_value_kind::number_list: {
            const auto& nums = row.value.as_number_list();
            std::string out;
            for (size_t i = 0; i < nums.size(); ++i) {
                if (i) out += "; ";
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%g", nums[i]);
                out += buf;
            }
            return out;
        }
        default:
            return std::string();
    }
}

int center_text_top(const rect& r, ui_font* font) {
    if (!font) return r.y + r.height / 2;
    int text_height = font->get_ascent() - font->get_descent();   // ascent>0, descent<0
    return r.y + (std::max)(0, (r.height - text_height) / 2);     // scroll_list.h:177-183 算法
}

// 标签截断：按字体实测宽度逐码点裁切并追加 ASCII 省略号 "..."
//（策略可由控件 text_policy 覆盖；标签不得越过 sep_x 与值列重叠）
std::string truncate_label(const std::string& text, ui_font* font, int max_w,
                           const ui::widget::TextPolicy& policy) {
    const auto width_of = [font](const std::string& s) {
        return text_metrics::text_width(font, s);
    };
    return ui::widget::truncate_with_ellipsis(text, max_w, policy, width_of);
}

} // namespace

// ==============================================================================
// 编辑器布局（懒创建 + bounds + 禁用态配色）
// ==============================================================================

void property_grid::layout_editors() {
    rect c = content_rect();
    auto& pal = theme_manager::get().palette();

    for (size_t i = 0; i < visible_rows_.size(); ++i) {
        const int id = visible_rows_[i];
        property_row* row = find_row(id);
        if (!row) continue;

        const int top = c.y + static_cast<int>(i) * row_height_ - scroll_offset_;
        if (top + row_height_ < c.y || top > c.get_bottom()) continue;   // 视口外不摆放

        const rect row_rect(c.x, top, c.width, row_height_);
        const rect cell = value_cell_rect(row_rect);

        // readonly 行按设计不创建编辑器（值列走文本渲染）
        const bool needs_editor = !row->readonly &&
            (row->kind == property_row_kind::checkbox ||
             row->kind == property_row_kind::dropdown ||
             row->kind == property_row_kind::text ||
             row->kind == property_row_kind::spinbox);

        if (needs_editor) {
            row_editors& ed = ensure_editors(id);
            const bool on = row->enabled;         // 非 readonly（needs_editor 已保证）

            if (ed.box) {
                ed.box->set_bounds(rect(cell.x, row_rect.y,
                                        (std::min)(cell.width, 48), row_rect.height));
                ed.box->set_enabled(on);
                // R4：checkbox 的 disabled 不换色 → 网格自己改配色
                auto& st = ed.box->get_style();
                if (on) {
                    st.unchecked_bg = color::transparent();
                    st.checked_bg   = color::transparent();
                    st.text_color   = color::transparent();
                } else {
                    st.unchecked_bg = pal.surface_variant;
                    st.checked_bg   = pal.on_surface_variant.with_alpha(140);
                    st.text_color   = pal.on_surface_variant;
                }
            }
            if (ed.combo) {
                ed.combo->set_bounds(rect(cell.x, cell.y, cell.width,
                                          (std::max)(1, cell.height)));
                ed.combo->set_enabled(on);
                ed.combo->set_container_bounds(c);      // 空间不足时上翻
                // ⑥ 下拉按钮配色：统一「暗底浅字」，任何状态（正常/悬浮/展开/禁用）
                // 都与浅色树底拉开对比；显式非零 alpha → 不被 dropdown 主题回填覆盖。
                auto& st = ed.combo->get_style();
                if (on) {
                    st.bg_color     = color::from_hex(0x25313D);   // 暗底
                    st.text_color   = color::from_hex(0xEAF1F7);   // 浅字
                    st.arrow_color  = color::from_hex(0xEAF1F7);   // 箭头同浅色
                    st.border_color = color::from_hex(0x4A5763);
                    st.popup_bg         = color::from_hex(0x2B3540);
                    st.popup_border     = color::from_hex(0x4A5763);
                    st.hover_item_bg    = color::from_hex(0x37444F);
                    st.selected_item_bg = color::from_hex(0x2F6FB2);
                    st.selected_text_color = color::from_hex(0xFFFFFF);
                } else {
                    st.bg_color     = color::from_hex(0x222930);
                    st.text_color   = color::from_hex(0x8593A0);
                    st.arrow_color  = color::from_hex(0x8593A0);
                    st.border_color = color::from_hex(0x333C45);
                    st.popup_bg         = color::from_hex(0x222930);
                    st.popup_border     = color::from_hex(0x333C45);
                    st.hover_item_bg    = color::from_hex(0x2B3540);
                    st.selected_item_bg = color::from_hex(0x333C45);
                    st.selected_text_color = color::from_hex(0x8593A0);
                }
            }
            if (ed.field) {
                int w = cell.width;
                if (row->kind == property_row_kind::spinbox) w = (std::max)(20, w - 16);
                ed.field->set_bounds(rect(cell.x, cell.y, w, cell.height));
                ed.field->set_enabled(on);
            }
        }

        // 内联改名框（左列）
        if (renaming_row_id_ == id) {
            row_editors& ed = ensure_editors(id);
            if (ed.rename) {
                int x = c.x + row->depth * indent_size_ + arrow_width_;
                int w = (std::max)(40, c.x + effective_label_width() - x - 4);
                ed.rename->set_bounds(rect(x, row_rect.y + 2, w, row_rect.height - 4));
            }
        }
    }

    // 底部按钮组 bounds / 使能 / 禁用配色（R4：button::render 对 disabled 不换色）
    if (toolbar_visible_) {
        for (int i = 0; i < 4; ++i) {
            button* b = button_ptr(i);
            if (!b) continue;
            const rect br = button_rect(i);
            if (br.width <= 0) { b->set_visible(false); continue; }   // 隐藏按钮不摆放
            b->set_visible(true);
            b->set_bounds(br);
            const bool en = button_enabled_[i];
            b->set_enabled(en);
            // 统一配色（暗底浅字，任何底色下文字都清晰可读）
            auto& st = b->get_style();
            st.border_width = 1;
            if (en) {
                st.normal_bg = color::from_hex(0x2B3540);
                st.hover_bg  = color::from_hex(0x37444F);
                st.press_bg  = color::from_hex(0x41525F);
                st.text_color = color::from_hex(0xE9F0F6);
                st.border_color = color::from_hex(0x4A5763);
            } else {
                st.normal_bg = color::from_hex(0x222930);
                st.hover_bg  = color::from_hex(0x222930);
                st.press_bg  = color::from_hex(0x222930);
                st.text_color = color::from_hex(0x8593A0);
                st.border_color = color::from_hex(0x333C45);
            }
        }
    }
}

// ==============================================================================
// render（绘制契约 §6.4）
// ==============================================================================

void property_grid::render(ui_renderer* r) {
    if (!visible_ || !r) return;
    auto& pal = theme_manager::get().palette();

    // 1. 背景 + 边框
    // 注：此处曾有一处 `r->flush()` 补丁（T4 修复轮 2 / 审查轮 R9b）。当时后端把顶点
    // 攒批、flush 时才套用当时的 scissor，于是本行底色 quad 会拖到第 3 步行区
    // push_scissor(content) 之后才随 draw_text 冲刷，被裁到 content 底边
    // （实测 grid bounds 底=770、content 底=736，底色只画到 736），底部工具栏
    // 条(736..770)落在未绘制的清屏色上，出现深色带。
    // 根因已在 src/UI/rhi/rhi_ui_renderer.cpp 的 push_scissor/pop_scissor 修复
    // （裁剪改为**记录期**生效：切换裁剪前先冲刷在途顶点），因此这层补丁可以移除，
    // 控件不再需要为渲染器的批处理时机做任何规避。
    r->draw_rect(bounds_, pal.surface, pal.outline_variant, 1);

    rect c = content_rect();

    // 2. 摆放编辑器
    layout_editors();

    // 3. 行区（裁剪）
    r->push_scissor(c);
    for (size_t i = 0; i < visible_rows_.size(); ++i) {
        const int id = visible_rows_[i];
        const int top = c.y + static_cast<int>(i) * row_height_ - scroll_offset_;
        if (top + row_height_ < c.y || top > c.get_bottom()) continue;
        const rect row_rect(c.x, top, c.width, row_height_);
        draw_row(r, id, row_rect, id == selected_id_, id == hovered_id_);
    }
    // 4. 弹出裁剪
    r->pop_scissor();

    // 5. 纵向滚动条（横向本轮不做）
    const int content_h = static_cast<int>(visible_rows_.size()) * row_height_;
    draw_scrollbars(r, content_h);

    // 6. 弹层：必须在 pop_scissor 之后画
    if (color_editor_row_id_ >= 0 && color_picker_) {
        color_picker_->render(r);
    }
    for (auto& kv : row_editors_) {
        if (kv.second.combo && kv.second.combo->is_open()) kv.second.combo->render(r);
    }

    // 7. 底部工具栏
    if (toolbar_visible_) draw_toolbar(r);
}

// ==============================================================================
// 单行绘制
// ==============================================================================

void property_grid::draw_row(ui_renderer* r, int row_id, const rect& row_rect,
                             bool selected, bool hovered) {
    property_row* row = find_row(row_id);
    if (!row) return;
    auto& pal = theme_manager::get().palette();

    // 行底色
    if (selected) {
        r->draw_rect(row_rect, pal.primary_container, color::transparent(), 0);
    } else if (hovered) {
        r->draw_rect(row_rect, pal.surface_variant.with_alpha(80), color::transparent(), 0);
    }

    rect c = content_rect();
    ui_font* font = font_manager::instance().get_default_font();
    const int text_top = center_text_top(row_rect, font);

    // ① 树枝分隔：行间横向分隔线 + 缩进层级导引线（层级行之间一眼可辨）。
    // 用 draw_rect 画 1px 实线 —— draw_line 的 1px 线落在半像素上被 50% 混合，
    // 浅色树底上几乎看不见；颜色取调色板 outline/outline_variant，浅色树底上
    // 是浅灰、暗色主题下自动转深，「清晰但不喧宾夺主」，不写死颜色。
    {
        const int bottom = row_rect.get_bottom();
        r->draw_rect(rect(c.x, bottom - 1, c.width, 1), pal.outline,
                     color::transparent(), 0);
        for (int lvl = 0; lvl < row->depth; ++lvl) {
            const int gx = c.x + lvl * indent_size_ + arrow_width_ - 2;
            r->draw_rect(rect(gx, row_rect.y, 1, row_rect.height),
                         pal.outline_variant, color::transparent(), 0);
        }
    }

    color label_clr = row->enabled
        ? (selected ? pal.on_primary_container : pal.on_surface)
        : pal.on_surface_variant;                     // 禁用行整行灰显

    if (renaming_row_id_ == row_id) {
        auto it = row_editors_.find(row_id);
        if (it != row_editors_.end() && it->second.rename) {
            it->second.rename->render(r);             // 左列变内联输入框
        }
    } else {
        // 分隔线（label 右界）先算：标签截断宽度 = sep_x - text_x - 间距，
        // 保证长标签（Fixed Frame / Planner / Color Scheme …）不越过值列重叠
        const int sep_x = c.x + effective_label_width();
        const int indent = row->depth * indent_size_;
        const int arrow_x = c.x + indent;
        if (has_children(row_id)) {
            // ASCII 折叠标记（SDL2 字体无 ▼/▸ 字形，渲染成方框）
            const std::string arrow = row->expanded ? "v" : ">";
            r->draw_text(arrow, point(arrow_x + 3, text_top), font, pal.on_surface_variant);
        }
        int text_x = arrow_x + arrow_width_;
        if (!row->icon.empty()) {
            color ic = row->icon_color.a > 0 ? row->icon_color : pal.on_surface_variant;
            r->draw_text(row->icon, point(text_x, text_top), font, ic);
            text_x += icon_width_;
        }
        const std::string label = truncate_label(row->label, font,
                                                 sep_x - text_x - 6, get_text_policy());
        r->draw_text(label, point(text_x, text_top), font, label_clr);
    }

    // 分隔线（label 右界）
    const int sep_x = c.x + effective_label_width();
    r->draw_line(point(sep_x, row_rect.y), point(sep_x, row_rect.get_bottom()),
                 pal.outline_variant, 1);

    // 值列
    draw_row_value(r, *row, value_cell_rect(row_rect), selected);
}

void property_grid::draw_row_value(ui_renderer* r, const property_row& row,
                                   const rect& cell, bool /*selected*/) {
    auto& pal = theme_manager::get().palette();
    ui_font* font = font_manager::instance().get_default_font();
    const int text_top = center_text_top(cell, font);
    const color txt = row.enabled ? pal.on_surface : pal.on_surface_variant;

    // readonly 行不创建编辑器（设计 §2.4）：值列一律文本渲染
    const bool has_editor = !row.readonly &&
        (row.kind == property_row_kind::checkbox ||
         row.kind == property_row_kind::dropdown ||
         row.kind == property_row_kind::text ||
         row.kind == property_row_kind::spinbox);

    auto find_ed = [this](int id) -> row_editors* {
        auto it = row_editors_.find(id);
        return it == row_editors_.end() ? nullptr : &it->second;
    };

    switch (row.kind) {
        case property_row_kind::none:
            return;                                     // 纯分组头：值列留空

        case property_row_kind::label:
            r->draw_text(truncate_label(render_value_text(row), font, cell.width,
                                        get_text_policy()),
                         point(cell.x, text_top), font, txt);
            return;

        case property_row_kind::checkbox: {
            if (!has_editor) {
                r->draw_text(truncate_label(render_value_text(row), font, cell.width,
                                            get_text_policy()),
                             point(cell.x, text_top), font, txt);
                return;
            }
            row_editors* ed = find_ed(row.id);
            if (ed && ed->box) ed->box->render(r);
            return;
        }

        case property_row_kind::dropdown: {
            if (!has_editor) {
                r->draw_text(row.value.as_string(), point(cell.x, text_top), font, txt);
                return;
            }
            row_editors* ed = find_ed(row.id);
            if (ed && ed->combo) {
                // ⑥ 暗底浅字由 dropdown 自己的圆角填充 + 边框绘制（bounds 与配色
                //    均在 layout_editors 设置，见手册 §5.2 配色表）。此处曾有一处
                //    draw_rect 暗底底衬（T4 时期「圆角矩形路径不保证出填充」的绕过），
                //    该根因已在渲染器侧修复（SDF 覆盖率方向写反 + 圆角填充几何，
                //    见 rhi_ui_renderer.md §5.2 与 shaders/ui_sdf_shader.md §5.1），
                //    底衬于 2026-11-29 修复轮移除 —— 与手册 property_grid.md §5.2
                //    第 3 步「直接用该行 dropdown 自身的圆角填充与边框绘制」一致。
                ed->combo->render(r);
            }
            return;
        }

        case property_row_kind::text:
        case property_row_kind::spinbox: {
            if (!has_editor) {
                r->draw_text(render_field_text(row), point(cell.x, text_top), font, txt);
                return;
            }
            row_editors* ed = find_ed(row.id);
            if (ed && ed->field) ed->field->render(r);
            if (row.kind == property_row_kind::spinbox) {
                // 右侧上下步进三角（12px 级，热区 14px，见 handle_event）
                const rect arrows(cell.get_right() - 14, cell.y, 14, cell.height);
                const int cx = arrows.x + arrows.width / 2;
                const int half = arrows.height / 2;
                const int uy = arrows.y + half / 2;
                const int dy = arrows.y + half + half / 2;
                const color ac = (row.enabled && !row.readonly)
                    ? pal.on_surface_variant : pal.outline_variant;
                // 上 △
                r->draw_line(point(cx - 4, uy + 4), point(cx, uy), ac, 1);
                r->draw_line(point(cx, uy), point(cx + 4, uy + 4), ac, 1);
                r->draw_line(point(cx + 4, uy + 4), point(cx - 4, uy + 4), ac, 1);
                // 下 ▽
                r->draw_line(point(cx - 4, dy), point(cx, dy + 4), ac, 1);
                r->draw_line(point(cx, dy + 4), point(cx + 4, dy), ac, 1);
                r->draw_line(point(cx + 4, dy), point(cx - 4, dy), ac, 1);
            }
            return;
        }

        case property_row_kind::color: {
            const color sw = row.value.as_color(color::from_rgb(255, 255, 255));
            const rect swatch(cell.x, cell.y + (cell.height - 16) / 2, 16, 16);
            r->draw_rect(swatch, sw, pal.outline, 1);
            r->draw_text(render_value_text(row), point(cell.x + 22, text_top), font, txt);
            return;
        }
        default:
            return;
    }
}

// ==============================================================================
// 底部工具栏（禁用态配色由网格自己改，R4）
// ==============================================================================

void property_grid::draw_toolbar(ui_renderer* r) {
    auto& pal = theme_manager::get().palette();

    // 顶部分隔线
    const int line_y = bounds_.get_bottom() - toolbar_h_;
    r->draw_line(point(bounds_.x + 4, line_y),
                 point(bounds_.get_right() - 4, line_y),
                 pal.outline_variant, 1);

    // 按钮：bounds / 使能 / 配色已由 layout_editors()（本帧 render 第 2 步）统一设置，
    // 这里只负责绘制可见按钮（暗底浅字，见 layout_editors 配色块）。
    // 注：此处曾用 draw_rect 画一处「暗底底衬」（T4 人工验收 ⑥）。当时后端
    // draw_rounded_rect 的填充路径大面积缺墨（SDF 片元的覆盖率方向写反，
    // 填充区 alpha=0，只有贴边约 1px 的一圈上屏），按钮底色压不住网格白底。
    // 根因已在 src/UI/rhi/rhi_ui_renderer.cpp 的圆角填充重写 +
    // include/UI/Window/backend/rhi/shaders/ui_sdf_shader.h 的覆盖率修正，
    // 圆角填充现在由 button::render 自己画全，底衬补丁因此移除。
    for (int i = 0; i < 4; ++i) {
        if (!button_visible_[i]) continue;
        button* b = button_ptr(i);
        if (!b) continue;
        b->render(r);
    }
}

// ==============================================================================
// 纵向滚动条（照 scroll_list.h:292-307）
// ==============================================================================

void property_grid::draw_scrollbars(ui_renderer* r, int content_h) {
    auto& pal = theme_manager::get().palette();
    rect c = content_rect();
    if (content_h <= c.height) return;

    const int track_h = c.height;
    const int thumb_h = (std::max)(20, track_h * c.height / content_h);
    const int max_scroll = content_h - c.height;
    const int thumb_y = c.y + (max_scroll > 0
        ? (track_h - thumb_h) * scroll_offset_ / max_scroll
        : 0);

    rect track(bounds_.x + bounds_.width - scrollbar_w_ + 2, c.y, 4, track_h);
    r->draw_rect(track, pal.outline_variant, color::transparent(), 0);

    rect thumb(track.x, thumb_y, 4, thumb_h);
    r->draw_rect(thumb, pal.outline, color::transparent(), 0);
}

} // namespace control
} // namespace ui
