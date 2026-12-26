// property_grid —— 通用属性表格控件（rviz Displays 属性树风格）
// 本文件：行数据管理 / 可见列表 DFS / 选中 / 展开 / 值写读与回声抑制 / 回调 /
//         底部按钮组 / 内联改名 / update / handle_event
// 绘制与编辑器布局见 property_grid_render.cpp
//
// 依据：docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md §6 T2
//       + API 设计定稿 T2-property-grid-api-design.md §4/§5/§6

#include <UI/Window/control/model/property_grid.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>

namespace ui {
namespace control {

namespace {

// 底部按钮序号（与 property_grid_button 对齐）
constexpr int kBtnAdd = 0;
constexpr int kBtnDup = 1;
constexpr int kBtnDel = 2;
constexpr int kBtnRen = 3;

// RGB → HSV（h/s/v ∈ [0,1]），供打开取色器时同步当前颜色
void rgb_to_hsv(uint8_t R, uint8_t G, uint8_t B, float& h, float& s, float& v) {
    float r = static_cast<float>(R) / 255.0f;
    float g = static_cast<float>(G) / 255.0f;
    float b = static_cast<float>(B) / 255.0f;
    float mx = (std::max)({r, g, b});
    float mn = (std::min)({r, g, b});
    float delta = mx - mn;
    v = mx;
    s = (mx <= 0.0f) ? 0.0f : delta / mx;
    if (delta <= 0.0f) { h = 0.0f; return; }
    if (mx == r)      h = (g - b) / delta;
    else if (mx == g) h = 2.0f + (b - r) / delta;
    else              h = 4.0f + (r - g) / delta;
    h /= 6.0f;
    if (h < 0.0f) h += 1.0f;
}

// spinbox / 文本行的显示文本
std::string format_field_text(const property_row& row) {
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

} // namespace

// ==============================================================================
// 构造 / 析构
// ==============================================================================

property_grid::property_grid() {
    bounds_ = rect(0, 0, 320, 240);

    auto make_button = [](const char* text) {
        auto b = std::make_unique<button>();
        b->set_text(text);
        b->set_font_size(13);
        // outlined 变体：禁用态由本类逐帧改配色（R4：button 自身 disabled 不换色）
        b->get_style().variant = style_variant::outlined;
        b->set_border_width(1);
        return b;
    };

    btn_add_ = make_button("Add");
    btn_dup_ = make_button("Duplicate");
    btn_del_ = make_button("Remove");
    btn_ren_ = make_button("Rename");

    btn_add_->on_click([this] { invoke_action(property_grid_button::add); });
    btn_dup_->on_click([this] { invoke_action(property_grid_button::duplicate); });
    btn_del_->on_click([this] { invoke_action(property_grid_button::remove); });
    btn_ren_->on_click([this] { invoke_action(property_grid_button::rename); });

    rebuild_visible();
}

property_grid::~property_grid() = default;

// ==============================================================================
// 行数据管理
// ==============================================================================

int property_grid::add_row(property_row row) {
    if (row.parent_id != -1) {
        const property_row* p = find_row(row.parent_id);
        if (!p) return -1;                       // parent_id 不存在 → 失败
        row.depth = p->depth + 1;
    } else {
        row.depth = 0;
    }

    if (row.id < 0) {
        row.id = next_id_++;
    } else if (find_row(row.id)) {
        row.id = next_id_++;                     // id 冲突 → 改用自动分配
    } else if (row.id >= next_id_) {
        next_id_ = row.id + 1;
    }

    rows_.push_back(std::move(row));
    int id = rows_.back().id;
    rebuild_visible();
    return id;
}

void property_grid::add_rows(const std::vector<property_row>& rows) {
    for (const auto& src : rows) {
        property_row row = src;
        if (row.parent_id != -1) {
            const property_row* p = find_row(row.parent_id);
            if (!p) continue;                    // 跳过父行不存在的行
            row.depth = p->depth + 1;
        } else {
            row.depth = 0;
        }
        if (row.id < 0) {
            row.id = next_id_++;
        } else if (find_row(row.id)) {
            row.id = next_id_++;
        } else if (row.id >= next_id_) {
            next_id_ = row.id + 1;
        }
        rows_.push_back(std::move(row));
    }
    rebuild_visible();
}

bool property_grid::remove_row(int row_id) {
    if (!find_row(row_id)) return false;

    // 递归收集子孙行（扁平存储，逐层向下）
    std::vector<int> doomed;
    std::function<void(int)> collect = [&](int id) {
        doomed.push_back(id);
        for (const auto& r : rows_) {
            if (r.parent_id == id) collect(r.id);
        }
    };
    collect(row_id);

    rows_.erase(std::remove_if(rows_.begin(), rows_.end(),
                               [&doomed](const property_row& r) {
                                   return std::find(doomed.begin(), doomed.end(), r.id) != doomed.end();
                               }),
                rows_.end());

    for (int id : doomed) {
        row_editors_.erase(id);                  // 销毁该行编辑器
        if (selected_id_ == id)   selected_id_ = -1;
        if (hovered_id_ == id)    hovered_id_ = -1;
        if (renaming_row_id_ == id)     renaming_row_id_ = -1;
        if (color_editor_row_id_ == id) color_editor_row_id_ = -1;
        if (editing_row_id_ == id)      editing_row_id_ = -1;
    }

    rebuild_editors();
    rebuild_visible();
    refresh_button_states();
    return true;
}

void property_grid::clear_rows() {
    rows_.clear();
    visible_rows_.clear();
    row_editors_.clear();
    editors_.clear();
    selected_id_ = -1;
    hovered_id_ = -1;
    scroll_offset_ = 0;
    renaming_row_id_ = -1;
    color_editor_row_id_ = -1;
    editing_row_id_ = -1;
    color_dirty_ = false;
    refresh_button_states();
}

property_row* property_grid::find_row(int row_id) {
    for (auto& r : rows_) if (r.id == row_id) return &r;
    return nullptr;
}

const property_row* property_grid::find_row(int row_id) const {
    for (const auto& r : rows_) if (r.id == row_id) return &r;
    return nullptr;
}

size_t property_grid::row_count() const { return rows_.size(); }

const std::vector<property_row>& property_grid::rows() const { return rows_; }

std::vector<int> property_grid::child_ids(int row_id) const {
    std::vector<int> out;
    for (const auto& r : rows_) if (r.parent_id == row_id) out.push_back(r.id);
    std::stable_sort(out.begin(), out.end(), [this](int a, int b) {
        const property_row* ra = find_row(a);
        const property_row* rb = find_row(b);
        if (!ra || !rb) return false;
        return ra->sort_order < rb->sort_order;
    });
    return out;
}

int property_grid::parent_of(int row_id) const {
    const property_row* r = find_row(row_id);
    return r ? r->parent_id : -1;
}

int property_grid::depth_of(int row_id) const {
    const property_row* r = find_row(row_id);
    return r ? r->depth : -1;
}

std::vector<int> property_grid::visible_row_ids() const { return visible_rows_; }

// ==============================================================================
// 值 / 属性写读（程序化：一律不触发 on_value_*，回声安全）
// ==============================================================================

bool property_grid::set_row_value(int row_id, const property_value& v) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    if (r->value == v) return false;             // 值相同 → no-op
    r->value = v;
    sync_editor(row_id);                         // 内部置 suppress_callbacks_
    return true;
}

property_value property_grid::get_row_value(int row_id) const {
    const property_row* r = find_row(row_id);
    return r ? r->value : property_value::make_none();
}

bool property_grid::set_row_label(int row_id, const std::string& label) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    if (r->label == label) return false;
    r->label = label;
    if (renaming_row_id_ == row_id) {
        auto it = row_editors_.find(row_id);
        if (it != row_editors_.end() && it->second.rename) {
            suppress_callbacks_ = true;
            it->second.rename->set_text(label);
            suppress_callbacks_ = false;
        }
    }
    return true;
}

bool property_grid::set_row_kind(int row_id, property_row_kind kind) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    if (r->kind == kind) return false;
    r->kind = kind;
    if (renaming_row_id_ == row_id) cancel_rename();
    destroy_editors(row_id);                     // 该行编辑器作废，按新 kind 懒重建
    return true;
}

bool property_grid::set_row_options(int row_id, std::vector<std::string> options) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    r->options = std::move(options);
    auto it = row_editors_.find(row_id);
    if (it != row_editors_.end() && it->second.combo) {
        suppress_callbacks_ = true;
        dropdown& cb = *it->second.combo;
        cb.clear_items();
        for (const auto& o : r->options) cb.add_item(o);
        const std::string& cur = r->value.as_string();
        int idx = -1;
        for (size_t i = 0; i < r->options.size(); ++i) {
            if (r->options[i] == cur) { idx = static_cast<int>(i); break; }
        }
        if (idx >= 0) cb.set_selected_index(idx);
        else { cb.set_selected_index(-1); cb.set_text(cur); }
        suppress_callbacks_ = false;
    }
    return true;
}

bool property_grid::set_row_enabled(int row_id, bool enabled) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    if (r->enabled == enabled) return false;
    r->enabled = enabled;
    sync_editor(row_id);
    return true;
}

bool property_grid::set_row_readonly(int row_id, bool readonly) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    if (r->readonly == readonly) return false;
    r->readonly = readonly;
    sync_editor(row_id);
    return true;
}

bool property_grid::set_row_icon(int row_id, const std::string& icon, color icon_color) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    r->icon = icon;
    r->icon_color = icon_color;
    return true;
}

bool property_grid::set_row_description(int row_id, const std::string& desc) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    r->description = desc;                       // 本轮只存不画（P2 帮助区）
    return true;
}

bool property_grid::set_row_spin_range(int row_id, double min_v, double max_v,
                                       double step, int decimals) {
    property_row* r = find_row(row_id);
    if (!r) return false;
    r->spin_min = min_v;
    r->spin_max = max_v;
    r->spin_step = step;
    r->spin_decimals = decimals;
    return true;
}

// ==============================================================================
// 选中（程序化：不触发 on_select）
// ==============================================================================

void property_grid::select_row(int row_id) {
    if (!find_row(row_id)) return;               // 行不存在 = 忽略
    selected_id_ = row_id;
    refresh_button_states();
}

void property_grid::clear_selection() {
    selected_id_ = -1;
    refresh_button_states();
}

int property_grid::selected_row_id() const { return selected_id_; }

// ==============================================================================
// 层级展开（程序化：不触发 on_expand_changed）
// ==============================================================================

void property_grid::expand_row(int row_id) {
    property_row* r = find_row(row_id);
    if (!r || !has_children(row_id) || r->expanded) return;
    r->expanded = true;
    rebuild_visible();
}

void property_grid::collapse_row(int row_id) {
    property_row* r = find_row(row_id);
    if (!r || !r->expanded) return;
    r->expanded = false;
    rebuild_visible();
}

void property_grid::toggle_row(int row_id) {
    property_row* r = find_row(row_id);
    if (!r || !has_children(row_id)) return;
    r->expanded = !r->expanded;
    rebuild_visible();
}

void property_grid::expand_all() {
    for (auto& r : rows_) {
        if (has_children(r.id)) r.expanded = true;
    }
    rebuild_visible();                           // 无条件重建（设计 §2.5）
}

void property_grid::collapse_all() {
    for (auto& r : rows_) r.expanded = false;
    rebuild_visible();                           // 无条件重建（设计 §2.5）
}

bool property_grid::is_expanded(int row_id) const {
    const property_row* r = find_row(row_id);
    if (!r || !r->is_group) return false;        // 不存在或非分组 = false
    return r->expanded;
}

bool property_grid::has_children(int row_id) const {
    for (const auto& r : rows_) if (r.parent_id == row_id) return true;
    return false;
}

// ==============================================================================
// 布局 / 滚动 / 外观
// ==============================================================================

void property_grid::set_row_height(int px) {
    if (px <= 0) return;
    row_height_ = px;
    rebuild_visible();                           // 设计 §2.5：set_row_height 触发重建
}
int property_grid::row_height() const { return row_height_; }

void property_grid::set_label_width(int px) { label_width_ = px; }
int  property_grid::label_width() const { return label_width_; }

void property_grid::set_indent_size(int px) { indent_size_ = (std::max)(0, px); }
int  property_grid::indent_size() const { return indent_size_; }

void property_grid::set_toolbar_visible(bool visible) { toolbar_visible_ = visible; }
bool property_grid::toolbar_visible() const { return toolbar_visible_; }

void property_grid::set_auto_disable_buttons(bool on) {
    auto_disable_buttons_ = on;
    if (on) refresh_button_states();
}

void property_grid::set_scroll_offset(int px) {
    scroll_offset_ = px;
    clamp_scroll();
}
int property_grid::scroll_offset() const { return scroll_offset_; }

void property_grid::scroll_to_row(int row_id) {
    int idx = visible_index_of(row_id);
    if (idx < 0) return;
    rect c = content_rect();
    int top = idx * row_height_;
    if (top < scroll_offset_) {
        scroll_offset_ = top;
    } else if (top + row_height_ > scroll_offset_ + c.height) {
        scroll_offset_ = top + row_height_ - c.height;
    }
    clamp_scroll();
}

rect property_grid::content_rect() const {
    return rect(bounds_.x, bounds_.y,
                (std::max)(1, bounds_.width - scrollbar_w_),
                (std::max)(0, bounds_.height - (toolbar_visible_ ? toolbar_h_ : 0)));
}

int property_grid::visible_row_count() const {
    return static_cast<int>(visible_rows_.size());
}

int property_grid::row_at(int x, int y) const {
    rect c = content_rect();
    if (!c.contains(x, y)) return -1;
    int idx = (y - c.y + scroll_offset_) / row_height_;
    if (idx < 0 || idx >= static_cast<int>(visible_rows_.size())) return -1;
    return visible_rows_[idx];
}

// ==============================================================================
// 底部按钮组
// ==============================================================================

void property_grid::set_button_enabled(property_grid_button b, bool enabled) {
    int i = static_cast<int>(b);
    if (i < 0 || i > 3) return;
    button_enabled_[i] = enabled;
}

bool property_grid::button_enabled(property_grid_button b) const {
    int i = static_cast<int>(b);
    if (i < 0 || i > 3) return false;
    return button_enabled_[i];
}

void property_grid::set_button_visible(property_grid_button b, bool visible) {
    int i = static_cast<int>(b);
    if (i < 0 || i > 3) return;
    button_visible_[i] = visible;
}

bool property_grid::button_visible(property_grid_button b) const {
    int i = static_cast<int>(b);
    if (i < 0 || i > 3) return false;
    return button_visible_[i];
}

void property_grid::invoke_action(property_grid_button b) {
    if (!button_enabled(b)) return;              // 禁用时直接返回（不回调）
    switch (b) {
        case property_grid_button::add:
            if (on_add_) on_add_(selected_id_);  // 无选中 = -1（加到根级）
            break;
        case property_grid_button::duplicate:
            if (selected_id_ >= 0 && on_duplicate_) on_duplicate_(selected_id_);
            break;
        case property_grid_button::remove:
            if (selected_id_ >= 0 && on_remove_) on_remove_(selected_id_);
            break;
        case property_grid_button::rename:
            if (selected_id_ < 0) break;
            if (on_rename_request_) on_rename_request_(selected_id_);   // 逃生口
            else begin_rename();                                      // 默认内联改名
            break;
    }
}

// ==============================================================================
// 内联改名
// ==============================================================================

void property_grid::begin_rename() {
    property_row* r = find_row(selected_id_);
    if (!r) return;
    if (renaming_row_id_ == selected_id_) return;
    if (renaming_row_id_ >= 0) cancel_rename();

    int id = selected_id_;
    row_editors& ed = ensure_editors(id);
    ed.rename = std::make_unique<text_input>();
    ed.rename->set_font_size(13);
    ed.rename->set_text(r->label);               // 改名框不挂 on_change，无回调
    ed.rename->set_focused(true);
    renaming_row_id_ = id;
    rebuild_editors();
    scroll_to_row(id);
}

void property_grid::cancel_rename() {
    if (renaming_row_id_ < 0) return;
    int id = renaming_row_id_;
    auto it = row_editors_.find(id);
    if (it != row_editors_.end()) it->second.rename.reset();
    renaming_row_id_ = -1;
    rebuild_editors();
}

bool property_grid::is_renaming() const { return renaming_row_id_ >= 0; }

void property_grid::commit_rename() {
    if (renaming_row_id_ < 0) return;
    int id = renaming_row_id_;
    std::string new_name;
    auto it = row_editors_.find(id);
    if (it != row_editors_.end() && it->second.rename) {
        new_name = it->second.rename->get_text();
        it->second.rename.reset();               // 先收起改名框
    }
    renaming_row_id_ = -1;
    rebuild_editors();

    property_row* r = find_row(id);
    if (r) {
        r->label = new_name;                     // 网格先改 label，再回调
        if (on_rename_) on_rename_(id, new_name); // 应用可在回调内 set_row_label 改回以拒绝
    }
}

// ==============================================================================
// 回调注册
// ==============================================================================

void property_grid::set_on_value_changed(value_handler h) { on_value_changed_ = std::move(h); }
void property_grid::set_on_value_commit(value_handler h)  { on_value_commit_ = std::move(h); }
void property_grid::set_on_select(select_handler h)       { on_select_ = std::move(h); }
void property_grid::set_on_expand_changed(expand_handler h){ on_expand_changed_ = std::move(h); }
void property_grid::set_on_add(add_handler h)             { on_add_ = std::move(h); }
void property_grid::set_on_duplicate(row_handler h)       { on_duplicate_ = std::move(h); }
void property_grid::set_on_remove(row_handler h)          { on_remove_ = std::move(h); }
void property_grid::set_on_rename(rename_handler h)       { on_rename_ = std::move(h); }
void property_grid::set_on_rename_request(rename_request_handler h) { on_rename_request_ = std::move(h); }

// ==============================================================================
// update（每帧：转发编辑器动画 + 失焦提交 + 滚动联动）
// ==============================================================================

void property_grid::update(float delta_time) {
    track_focus();

    for (auto& kv : row_editors_) {
        if (kv.second.field)  kv.second.field->update(delta_time);   // 光标闪烁
        if (kv.second.box)    kv.second.box->update(delta_time);     // 勾选动画
        if (kv.second.rename) kv.second.rename->update(delta_time);
    }
    if (color_picker_) color_picker_->update(delta_time);
    if (btn_add_) btn_add_->update(delta_time);
    if (btn_dup_) btn_dup_->update(delta_time);
    if (btn_del_) btn_del_->update(delta_time);
    if (btn_ren_) btn_ren_->update(delta_time);

    // 滚动联动：获焦的行内输入框不可见时滚到可见
    if (editing_row_id_ >= 0) scroll_to_row(editing_row_id_);
}

// ==============================================================================
// 焦点
// ==============================================================================

void property_grid::set_focused(bool focused) {
    focused_ = focused;
    if (focused) return;

    // 失焦提交（text_input::set_focused(false) 不触发 on_submit，故由网格主动提交）
    if (renaming_row_id_ >= 0) commit_rename();
    if (editing_row_id_ >= 0) {
        apply_field_value(editing_row_id_, true);
        editing_row_id_ = -1;
    }
    for (auto& kv : row_editors_) {
        if (kv.second.field && kv.second.field->is_focused()) kv.second.field->set_focused(false);
        if (kv.second.rename && kv.second.rename->is_focused()) kv.second.rename->set_focused(false);
    }
}

const std::vector<control_base*>& property_grid::children() const { return editors_; }
std::vector<control_base*>& property_grid::children() { return editors_; }

// ==============================================================================
// 事件契约（设计定稿 §6.3：整体覆盖 control_base::handle_event）
// ==============================================================================

bool property_grid::handle_event(ui_event& e) {
    if (!enabled_ || !visible_) return false;

    // 焦点跟踪：行内输入框/改名框失焦 → 提交
    track_focus();

    const bool is_mouse = e.type == ui_event_type::mouse_button_down ||
                          e.type == ui_event_type::mouse_button_up ||
                          e.type == ui_event_type::mouse_motion;

    // 鼠标事件前先摆放编辑器（懒创建 + bounds），保证「从未 render 过也能响应点击」
    if (is_mouse) layout_editors();

    // ===== 1. 滚轮（control_base 的 switch 无 mouse_wheel 分支，必须在此处理）=====
    if (e.type == ui_event_type::mouse_wheel) {
        auto* m = e.mouse();
        if (!m || !bounds_.contains(m->x, m->y)) return false;

        bool in_value = false;
        int rid = hit_cell(m->x, m->y, &in_value);
        if (rid >= 0 && in_value) {
            const property_row* r = find_row(rid);
            if (r && r->kind == property_row_kind::spinbox && r->enabled && !r->readonly) {
                step_spin(rid, m->wheel_y > 0 ? 1 : -1);      // 指针在 spinbox 值格上 → 步进
                return true;
            }
        }
        scroll_offset_ -= m->wheel_y * row_height_;           // 否则滚动行区
        clamp_scroll();
        return true;
    }

    // ===== 2. 优先转发给已打开的弹层（即使坐标在 bounds_ 外）=====
    if (is_mouse) {
        if (color_editor_row_id_ >= 0 && color_picker_) {
            if (color_picker_->handle_event(e)) {
                if (e.type == ui_event_type::mouse_button_up) finish_color_edit();
                return true;
            }
        }
        if (dropdown* dd = open_dropdown()) {
            if (dd->handle_event(e)) return true;
        }
    }
    if (e.type == ui_event_type::key_down || e.type == ui_event_type::text_input) {
        if (dropdown* dd = open_dropdown()) {
            if (dd->handle_event(e)) return true;
        }
    }

    // ===== 3. 键盘 / 文本 =====
    if (e.type == ui_event_type::key_down || e.type == ui_event_type::text_input) {
        // 3.1 内联改名框优先
        if (renaming_row_id_ >= 0) {
            auto it = row_editors_.find(renaming_row_id_);
            if (it != row_editors_.end() && it->second.rename) {
                auto* k = e.key();
                if (e.type == ui_event_type::key_down && k) {
                    if (k->key_code == static_cast<int>(ui_key_code::enter))    { commit_rename(); return true; }
                    if (k->key_code == static_cast<int>(ui_key_code::escape))  { cancel_rename(); return true; }
                }
                return it->second.rename->handle_event(e);
            }
        }
        // 3.2 获焦的行内输入框
        if (text_input* f = focused_field()) {
            if (f->handle_event(e)) return true;
            if (e.type == ui_event_type::text_input) return false;
        }
        // 3.3 网格级导航（↑↓ 选中移动、←→ 折叠/展开、Enter 提交、Esc 释放焦点）
        if (e.type == ui_event_type::key_down && focused_) return handle_grid_key(e);
        return false;
    }

    auto* m = e.mouse();
    if (!m) return false;

    // ===== 4. 鼠标 =====
    if (e.type == ui_event_type::mouse_motion) {
        if (scrollbar_dragging_) {
            rect c = content_rect();
            int content_h = static_cast<int>(visible_rows_.size()) * row_height_;
            if (content_h > c.height) {
                int thumb_h = (std::max)(20, c.height * c.height / content_h);
                int track = c.height - thumb_h;
                float frac = track > 0
                    ? static_cast<float>(m->y - c.y - thumb_h / 2) / static_cast<float>(track)
                    : 0.0f;
                frac = (std::max)(0.0f, (std::min)(1.0f, frac));
                scroll_offset_ = static_cast<int>(frac * (content_h - c.height));
                clamp_scroll();
            }
            return true;
        }

        rect c = content_rect();
        hovered_id_ = c.contains(m->x, m->y) ? row_at(m->x, m->y) : -1;

        // 工具栏 hover 状态（button 自身不接收 enter/leave，由网格维护）
        toolbar_hovered_ = -1;
        if (toolbar_visible_ && toolbar_rect().contains(m->x, m->y)) {
            toolbar_hovered_ = button_index_at(m->x, m->y);
        }
        for (int i = 0; i < 4; ++i) {
            button* b = button_ptr(i);
            if (!b) continue;
            bool hot = (toolbar_visible_ && i == toolbar_hovered_ && b->is_enabled());
            if (hot && b->get_state() != control_state::pressed) b->set_state(control_state::hovered);
            else if (!hot && b->get_state() == control_state::hovered) b->set_state(control_state::normal);
        }

        // 行内编辑器 hover
        if (hovered_id_ >= 0) {
            auto it = row_editors_.find(hovered_id_);
            if (it != row_editors_.end()) {
                bool in_value = m->x >= c.x + effective_label_width();
                auto hover_one = [&](control_base* ctrl) {
                    if (!ctrl) return;
                    if (in_value && ctrl->hit_test(m->x, m->y)) {
                        if (ctrl->get_state() != control_state::pressed) ctrl->set_state(control_state::hovered);
                    } else if (ctrl->get_state() == control_state::hovered) {
                        ctrl->set_state(control_state::normal);
                    }
                };
                hover_one(it->second.box.get());
                hover_one(it->second.combo.get());
                hover_one(it->second.field.get());
            }
        }
        return bounds_.contains(m->x, m->y);
    }

    if (e.type == ui_event_type::mouse_button_down) {
        if (!bounds_.contains(m->x, m->y)) {
            if (color_editor_row_id_ >= 0) close_color_editor();   // 网格外点击 → 收起弹层
            return false;
        }

        // 4.1 底部按钮区
        if (toolbar_visible_ && toolbar_rect().contains(m->x, m->y)) {
            toolbar_pressed_ = button_index_at(m->x, m->y);
            if (toolbar_pressed_ >= 0) {
                if (button* b = button_ptr(toolbar_pressed_)) b->handle_event(e);
            }
            return true;
        }

        // 4.2 滚动条
        {
            rect c = content_rect();
            int content_h = static_cast<int>(visible_rows_.size()) * row_height_;
            bool in_sb = m->x >= bounds_.x + bounds_.width - scrollbar_w_ &&
                         m->x < bounds_.x + bounds_.width &&
                         m->y >= c.y && m->y < c.get_bottom() &&
                         content_h > c.height;
            if (in_sb) { scrollbar_dragging_ = true; return true; }
        }

        // 4.3 行命中
        bool in_value = false;
        int rid = hit_cell(m->x, m->y, &in_value);
        if (rid >= 0) {
            property_row* r = find_row(rid);
            if (!r) return false;

            // 取色器在别的行上展开时，点本行先收起
            if (color_editor_row_id_ >= 0 &&
                !(in_value && r->kind == property_row_kind::color)) {
                close_color_editor();
            }

            // 先选中（含点行内控件），仅当选中变化时触发 on_select_
            if (selected_id_ != rid) {
                selected_id_ = rid;
                refresh_button_states();
                if (on_select_) on_select_(rid);
            }
            focused_ = true;                       // 网格获焦，↑↓/←→ 导航可用

            rect c = content_rect();

            // 内联改名框在左列：点击交给它
            if (renaming_row_id_ == rid) {
                auto it = row_editors_.find(rid);
                if (it != row_editors_.end() && it->second.rename &&
                    it->second.rename->handle_event(e)) {
                    return true;
                }
            }

            // 展开箭头热区
            int arrow_right = c.x + r->depth * indent_size_ + arrow_width_;
            if (has_children(rid) && m->x < arrow_right) {
                toggle_row(rid);
                if (on_expand_changed_) on_expand_changed_(rid, r->expanded);
                return true;
            }
            // 分组行标签区：点击即折叠/展开
            if (r->is_group && m->x < c.x + effective_label_width()) {
                toggle_row(rid);
                if (on_expand_changed_) on_expand_changed_(rid, r->expanded);
                return true;
            }

            if (in_value) {
                // color 行：展开内联取色器
                if (r->kind == property_row_kind::color && r->enabled && !r->readonly) {
                    open_color_editor(rid);
                    return true;
                }
                // spinbox 右侧上下步进三角
                if (r->kind == property_row_kind::spinbox && r->enabled && !r->readonly) {
                    rect cell = value_cell_rect(row_rect_of(rid));
                    rect arrows(cell.get_right() - 14, cell.y, 14, cell.height);
                    if (arrows.contains(m->x, m->y)) {
                        step_spin(rid, m->y < cell.y + cell.height / 2 ? 1 : -1);
                        return true;
                    }
                }
                // 其余：转发给该行编辑器（checkbox / dropdown / text / spinbox 输入框）
                auto it = row_editors_.find(rid);
                if (it != row_editors_.end()) {
                    if (it->second.box && it->second.box->handle_event(e))   return true;
                    if (it->second.combo && it->second.combo->handle_event(e)) return true;
                    if (it->second.field && it->second.field->handle_event(e))  return true;
                }
            }
            return true;
        }

        if (color_editor_row_id_ >= 0) close_color_editor();
        return false;                              // 未命中任何行 → 交给 scene::on_wheel 兜底
    }

    if (e.type == ui_event_type::mouse_button_up) {
        if (scrollbar_dragging_) { scrollbar_dragging_ = false; return true; }

        if (toolbar_pressed_ >= 0) {
            int idx = toolbar_pressed_;
            toolbar_pressed_ = -1;
            if (button* b = button_ptr(idx)) b->handle_event(e);
            return true;
        }

        bool in_value = false;
        int rid = hit_cell(m->x, m->y, &in_value);
        if (rid >= 0 && in_value) {
            auto it = row_editors_.find(rid);
            if (it != row_editors_.end()) {
                if (it->second.box && it->second.box->handle_event(e))     return true;
                if (it->second.combo && it->second.combo->handle_event(e)) return true;
                if (it->second.field && it->second.field->handle_event(e)) return true;
            }
        }
        return bounds_.contains(m->x, m->y);
    }

    return false;
}

// ==============================================================================
// 内部：可见列表 / 编辑器
// ==============================================================================

void property_grid::rebuild_visible() {
    visible_rows_.clear();

    std::function<void(int)> visit = [&](int id) {
        visible_rows_.push_back(id);
        const property_row* r = find_row(id);
        if (!r || !r->expanded) return;           // 未展开 → 跳过子树（状态保留）
        for (int cid : child_ids(id)) visit(cid);
    };

    std::vector<int> roots;
    roots.reserve(rows_.size());
    for (const auto& r : rows_) if (r.parent_id == -1) roots.push_back(r.id);
    std::stable_sort(roots.begin(), roots.end(), [this](int a, int b) {
        const property_row* ra = find_row(a);
        const property_row* rb = find_row(b);
        if (!ra || !rb) return false;
        return ra->sort_order < rb->sort_order;
    });
    for (int id : roots) visit(id);

    clamp_scroll();
}

void property_grid::rebuild_editors() {
    editors_.clear();
    for (const auto& r : rows_) {
        auto it = row_editors_.find(r.id);
        if (it == row_editors_.end()) continue;
        auto& ed = it->second;
        if (ed.box)    editors_.push_back(ed.box.get());
        if (ed.combo)  editors_.push_back(ed.combo.get());
        if (ed.field)  editors_.push_back(ed.field.get());
        if (ed.rename) editors_.push_back(ed.rename.get());
    }
}

void property_grid::destroy_editors(int row_id) {
    row_editors_.erase(row_id);
    rebuild_editors();
}

property_grid::row_editors& property_grid::ensure_editors(int row_id) {
    auto it = row_editors_.find(row_id);
    if (it != row_editors_.end()) return it->second;

    row_editors ed;
    const property_row* row = find_row(row_id);
    if (row) {
        switch (row->kind) {
        case property_row_kind::checkbox: {
            auto box = std::make_unique<checkbox>();
            box->set_text("");
            box->set_checked(row->value.as_boolean());            // 无监听，不产生回调
            box->set_enabled(row->enabled && !row->readonly);
            box->on_change([this, row_id](bool checked, bool) {
                if (suppress_callbacks_) return;
                apply_value(row_id, property_value::make_boolean(checked), true);
            });
            ed.box = std::move(box);
            break;
        }
        case property_row_kind::dropdown: {
            auto combo = std::make_unique<dropdown>();
            for (const auto& o : row->options) combo->add_item(o);
            const std::string& cur = row->value.as_string();
            int idx = -1;
            for (size_t i = 0; i < row->options.size(); ++i) {
                if (row->options[i] == cur) { idx = static_cast<int>(i); break; }
            }
            if (idx >= 0) combo->set_selected_index(idx);         // 挂监听前设值
            else combo->set_text(cur);
            combo->set_enabled(row->enabled && !row->readonly);
            combo->on_select([this, row_id](int) {
                if (suppress_callbacks_) return;
                auto i2 = row_editors_.find(row_id);
                if (i2 == row_editors_.end() || !i2->second.combo) return;
                apply_value(row_id,
                            property_value::make_string(i2->second.combo->selected_text()),
                            true);
            });
            ed.combo = std::move(combo);
            break;
        }
        case property_row_kind::text:
        case property_row_kind::spinbox: {
            auto field = std::make_unique<text_input>();
            field->set_font_size(13);
            field->set_text(format_field_text(*row));             // 挂监听前设值
            field->set_read_only(row->readonly);
            field->set_enabled(row->enabled);
            field->set_on_change([this, row_id](const std::string&) {
                if (suppress_callbacks_) return;
                apply_field_value(row_id, false);                 // 键入过程：只发 changed
            });
            field->set_on_submit([this, row_id](const std::string&) {
                if (suppress_callbacks_) return;
                apply_field_value(row_id, true);                  // Enter：changed + commit
            });
            ed.field = std::move(field);
            break;
        }
        default:
            break;                            // none / label / color：值列自绘，无编辑器
        }
    }

    auto res = row_editors_.emplace(row_id, std::move(ed));
    rebuild_editors();
    return res.first->second;
}

void property_grid::sync_editor(int row_id) {
    const property_row* row = find_row(row_id);
    if (!row) return;
    auto it = row_editors_.find(row_id);
    if (it == row_editors_.end()) return;

    const bool prev = suppress_callbacks_;
    suppress_callbacks_ = true;               // 行内控件 set_* 都会触发自身回调 → 抑制
    auto& ed = it->second;
    const bool editor_on = row->enabled && !row->readonly;

    if (ed.box) {
        ed.box->set_checked(row->value.as_boolean());
        ed.box->set_enabled(editor_on);
    }
    if (ed.combo) {
        const std::string& cur = row->value.as_string();
        int idx = -1;
        for (size_t i = 0; i < row->options.size(); ++i) {
            if (row->options[i] == cur) { idx = static_cast<int>(i); break; }
        }
        if (idx >= 0) ed.combo->set_selected_index(idx);
        else { ed.combo->set_selected_index(-1); ed.combo->set_text(cur); }
        ed.combo->set_enabled(editor_on);
    }
    if (ed.field) {
        ed.field->set_text(format_field_text(*row));
        ed.field->set_read_only(row->readonly);
        ed.field->set_enabled(row->enabled);
    }
    suppress_callbacks_ = prev;
}

void property_grid::apply_value(int row_id, const property_value& v, bool commit) {
    if (suppress_callbacks_) return;
    property_row* r = find_row(row_id);
    if (!r || r->readonly) return;             // readonly 行：不改值、不回调

    const bool changed = (r->value != v);
    if (changed) r->value = v;
    if (changed && on_value_changed_) on_value_changed_(row_id, v);
    if (commit && on_value_commit_)   on_value_commit_(row_id, v);
}

int property_grid::hit_cell(int x, int y, bool* in_value_cell) const {
    if (in_value_cell) *in_value_cell = false;
    rect c = content_rect();
    if (!c.contains(x, y)) return -1;
    int rid = row_at(x, y);
    if (rid < 0) return -1;
    if (in_value_cell) *in_value_cell = (x >= c.x + effective_label_width());
    return rid;
}

// ==============================================================================
// 内部：几何 / 按钮 / 焦点 / 步进 / 取色器
// ==============================================================================

int property_grid::effective_label_width() const {
    if (label_width_ > 0) return label_width_;
    return (std::max)(96, bounds_.width / 2);
}

rect property_grid::toolbar_rect() const {
    return rect(bounds_.x + 4,
                bounds_.y + bounds_.height - toolbar_h_ + 4,
                (std::max)(0, bounds_.width - 8),
                (std::max)(0, toolbar_h_ - 8));
}

rect property_grid::value_cell_rect(const rect& row_rect) const {
    rect c = content_rect();
    int lw = effective_label_width();
    int x = c.x + lw + 4;
    int w = (std::max)(0, c.width - lw - 8);
    return rect(x, row_rect.y + 2, w, (std::max)(0, row_rect.height - 4));
}

rect property_grid::row_rect_of(int row_id) const {
    int idx = visible_index_of(row_id);
    if (idx < 0) return rect(0, 0, 0, 0);
    rect c = content_rect();
    return rect(c.x, c.y + idx * row_height_ - scroll_offset_, c.width, row_height_);
}

int property_grid::visible_index_of(int row_id) const {
    for (size_t i = 0; i < visible_rows_.size(); ++i) {
        if (visible_rows_[i] == row_id) return static_cast<int>(i);
    }
    return -1;
}

int property_grid::button_index_at(int x, int y) const {
    rect tr = toolbar_rect();
    if (!tr.contains(x, y)) return -1;
    for (int i = 0; i < 4; ++i) {
        if (!button_visible_[i]) continue;          // 隐藏按钮不参与命中
        const rect br = button_rect(i);
        if (br.width > 0 && br.contains(x, y)) return i;
    }
    return -1;
}

// 按钮矩形：在**可见按钮**之间均分工具栏宽度（隐藏按钮不占位）
rect property_grid::button_rect(int idx) const {
    if (idx < 0 || idx > 3 || !button_visible_[idx]) return rect();
    rect tr = toolbar_rect();
    const int gap = 4;
    int n = 0;
    for (int i = 0; i < 4; ++i) if (button_visible_[i]) ++n;
    if (n <= 0 || tr.width <= 0) return rect();
    const int bw = (tr.width - gap * (n - 1)) / n;
    if (bw <= 0) return rect();
    int k = 0;
    for (int i = 0; i < idx; ++i) if (button_visible_[i]) ++k;
    return rect(tr.x + k * (bw + gap), tr.y, bw, tr.height);
}

button* property_grid::button_ptr(int idx) {
    switch (idx) {
        case kBtnAdd: return btn_add_.get();
        case kBtnDup: return btn_dup_.get();
        case kBtnDel: return btn_del_.get();
        case kBtnRen: return btn_ren_.get();
        default:      return nullptr;
    }
}

void property_grid::clamp_scroll() {
    rect c = content_rect();
    int max_scroll = (std::max)(0, static_cast<int>(visible_rows_.size()) * row_height_ - c.height);
    scroll_offset_ = std::clamp(scroll_offset_, 0, max_scroll);
}

void property_grid::refresh_button_states() {
    if (!auto_disable_buttons_) return;
    const bool has = selected_id_ >= 0 && find_row(selected_id_) != nullptr;
    button_enabled_[kBtnAdd] = true;            // 无选中 = 加到根级
    button_enabled_[kBtnDup] = has;
    button_enabled_[kBtnDel] = has;
    button_enabled_[kBtnRen] = has;
}

text_input* property_grid::focused_field() const {
    for (const auto& kv : row_editors_) {
        if (kv.second.field && kv.second.field->is_focused()) return kv.second.field.get();
    }
    return nullptr;
}

void property_grid::track_focus() {
    // 行内输入框：失焦 → 提交（text_input::set_focused(false) 不触发 on_submit）
    int focused_row = -1;
    for (const auto& kv : row_editors_) {
        if (kv.second.field && kv.second.field->is_focused()) { focused_row = kv.first; break; }
    }
    if (focused_row != editing_row_id_) {
        if (editing_row_id_ >= 0) apply_field_value(editing_row_id_, true);
        editing_row_id_ = focused_row;
    }

    // 内联改名框：失焦 → 提交
    if (renaming_row_id_ >= 0) {
        auto it = row_editors_.find(renaming_row_id_);
        const bool rf = (it != row_editors_.end() && it->second.rename &&
                         it->second.rename->is_focused());
        if (!rf) commit_rename();
    }
}

void property_grid::apply_field_value(int row_id, bool commit) {
    property_row* r = find_row(row_id);
    auto it = row_editors_.find(row_id);
    if (!r || it == row_editors_.end() || !it->second.field) return;

    const std::string& txt = it->second.field->get_text();
    property_value nv;
    if (r->kind == property_row_kind::spinbox) {
        const char* begin = txt.c_str();
        char* endp = nullptr;
        double dv = std::strtod(begin, &endp);
        if (endp == begin || (endp && *endp != '\0')) {
            // 解析失败：还原显示，不改值、不回调（设计 §4「解析失败的键入」）
            if (commit) sync_editor(row_id);
            return;
        }
        if (dv < r->spin_min) dv = r->spin_min;
        if (dv > r->spin_max) dv = r->spin_max;
        nv = (r->value.kind == property_value_kind::integer)
                 ? property_value::make_integer(static_cast<long long>(std::llround(dv)))
                 : property_value::make_real(dv);
    } else {
        nv = property_value::make_string(txt);
    }
    apply_value(row_id, nv, commit);
    if (commit && r->kind == property_row_kind::spinbox) sync_editor(row_id);  // 落回格式化文本
}

void property_grid::step_spin(int row_id, int dir) {
    property_row* r = find_row(row_id);
    if (!r || r->readonly || !r->enabled) return;
    if (r->spin_step <= 0.0) return;

    double cur = r->value.as_real();
    double next = cur + (dir >= 0 ? 1 : -1) * r->spin_step;
    if (next < r->spin_min) next = r->spin_min;
    if (next > r->spin_max) next = r->spin_max;

    property_value nv = (r->value.kind == property_value_kind::integer)
        ? property_value::make_integer(static_cast<long long>(std::llround(next)))
        : property_value::make_real(next);

    apply_value(row_id, nv, true);               // 与 changed 同一次，各触发一次（设计 §4）
    sync_editor(row_id);
}

dropdown* property_grid::open_dropdown() const {
    for (const auto& kv : row_editors_) {
        if (kv.second.combo && kv.second.combo->is_open()) return kv.second.combo.get();
    }
    return nullptr;
}

void property_grid::open_color_editor(int row_id) {
    if (color_editor_row_id_ == row_id) return;
    property_row* r = find_row(row_id);
    if (!r || r->kind != property_row_kind::color) return;

    if (!color_picker_) {
        color_picker_ = std::make_unique<color_picker>();
        color_picker_->on_change([this](float h, float s, float v) {
            if (suppress_callbacks_ || color_editor_row_id_ < 0) return;
            property_row* row = find_row(color_editor_row_id_);
            if (!row) return;
            uint8_t rr, gg, bb;
            color_picker::hsv_to_rgb(h, s, v, rr, gg, bb);
            uint8_t aa = row->color_allow_alpha
                ? (row->value.kind == property_value_kind::color ? row->value.c.a : 255)
                : 255;
            apply_value(color_editor_row_id_,
                        property_value::make_color(color::from_rgba(rr, gg, bb, aa)),
                        false);                  // 拖动每一步只发 changed
            color_dirty_ = true;
        });
    }

    color_editor_row_id_ = row_id;

    // 面板几何：行下方；下方空间不足则翻到行上方
    rect c = content_rect();
    rect rr = row_rect_of(row_id);
    if (rr.height <= 0) { scroll_to_row(row_id); rr = row_rect_of(row_id); }

    int pw = static_cast<int>(color_picker_->preferred_width());
    int ph = static_cast<int>(color_picker_->preferred_height());
    pw = (std::min)(pw, (std::max)(60, c.width - 8));

    const int bottom_limit = bounds_.get_bottom() - (toolbar_visible_ ? toolbar_h_ : 0);
    int y;
    if (rr.get_bottom() + 4 + ph <= bottom_limit) {
        y = rr.get_bottom() + 2;
    } else {
        ph = (std::min)(ph, (std::max)(60, rr.y - c.y - 4));
        y = rr.y - 2 - ph;
        if (y < c.y) y = c.y;
    }
    int x = c.x + effective_label_width();
    if (x + pw > c.get_right()) x = (std::max)(c.x, c.get_right() - pw);
    color_picker_->set_bounds(rect(x, y, pw, ph));

    // 同步当前颜色到取色器（suppress：打开取色器不算改值）
    color cur = r->value.as_color(color::from_rgb(255, 255, 255));
    float h = 0.0f, s = 0.0f, v = 1.0f;
    rgb_to_hsv(cur.r, cur.g, cur.b, h, s, v);
    suppress_callbacks_ = true;
    color_picker_->set_hsv(h, s, v);
    suppress_callbacks_ = false;
    color_dirty_ = false;
}

void property_grid::close_color_editor() {
    if (color_editor_row_id_ < 0) return;
    finish_color_edit();
    color_editor_row_id_ = -1;
    color_dirty_ = false;
}

void property_grid::finish_color_edit() {
    if (!color_dirty_ || color_editor_row_id_ < 0) { color_dirty_ = false; return; }
    color_dirty_ = false;
    const property_row* r = find_row(color_editor_row_id_);
    if (r && on_value_commit_) on_value_commit_(color_editor_row_id_, r->value);
}

bool property_grid::handle_grid_key(ui_event& e) {
    auto* k = e.key();
    if (!k) return false;
    const auto code = static_cast<ui_key_code>(k->key_code);

    if (code == ui_key_code::escape) {
        if (color_editor_row_id_ >= 0) { close_color_editor(); return true; }
        set_focused(false);
        return true;
    }

    if (visible_rows_.empty()) return false;
    const int cur = visible_index_of(selected_id_);
    const int last = static_cast<int>(visible_rows_.size()) - 1;

    auto select_at = [&](int idx) {
        if (idx < 0 || idx > last) return;
        if (idx == cur) return;
        selected_id_ = visible_rows_[idx];
        refresh_button_states();
        scroll_to_row(selected_id_);
        if (on_select_) on_select_(selected_id_);
    };

    switch (code) {
        case ui_key_code::up:
            select_at(cur < 0 ? last : (std::max)(0, cur - 1));
            return true;
        case ui_key_code::down:
            select_at(cur < 0 ? 0 : (std::min)(last, cur + 1));
            return true;
        case ui_key_code::left: {
            if (selected_id_ < 0) return false;
            property_row* r = find_row(selected_id_);
            if (r && r->expanded && has_children(selected_id_)) {
                collapse_row(selected_id_);
                if (on_expand_changed_) on_expand_changed_(selected_id_, false);
            }
            return true;
        }
        case ui_key_code::right: {
            if (selected_id_ < 0) return false;
            property_row* r = find_row(selected_id_);
            if (r && !r->expanded && has_children(selected_id_)) {
                expand_row(selected_id_);
                if (on_expand_changed_) on_expand_changed_(selected_id_, true);
            }
            return true;
        }
        case ui_key_code::space: {
            if (selected_id_ < 0) return false;
            if (has_children(selected_id_)) {
                toggle_row(selected_id_);
                property_row* r = find_row(selected_id_);
                if (r && on_expand_changed_) on_expand_changed_(selected_id_, r->expanded);
            }
            return true;
        }
        case ui_key_code::enter:
            return true;                          // 无待提交编辑时消费即可
        default:
            return false;
    }
}

} // namespace control
} // namespace ui
