#pragma once

// 控件基类 - 重构版本
// 移除对 SDL2 和 RHI 事件的直接依赖，使用抽象接口

#include "../core/ui_types.h"
#include "../core/ui_event.h"
#include "../core/ui_renderer.h"
#include "../../../message/print.hpp"
#include <functional>
#include <string>
#include <vector>

namespace ui {
namespace control {

// 控件基类
class control_base {
public:
    control_base() = default;
    virtual ~control_base() = default;

    // ===== 类型信息 =====
    virtual control_type get_type() const = 0;

    // ===== 文本属性 =====
    virtual void set_text(const std::string& text) { text_ = text; }
    virtual const std::string& get_text() const { return text_; }

    // ===== 位置和尺寸 =====
    virtual void set_position(int x, int y) { bounds_.x = x; bounds_.y = y; }
    virtual int get_x() const { return bounds_.x; }
    virtual int get_y() const { return bounds_.y; }

    virtual void set_size(int w, int h) { bounds_.width = w; bounds_.height = h; }
    virtual int get_width() const { return bounds_.width; }
    virtual int get_height() const { return bounds_.height; }

    virtual void set_bounds(const rect& r) { bounds_ = r; }
    virtual rect get_bounds() const { return bounds_; }

    // ===== 渲染（核心改动：接受渲染器参数） =====
    virtual void render(ui_renderer* renderer) = 0;

    // ===== 更新（用于动画、闪烁等时间相关逻辑） =====
    virtual void update(float delta_time) {}

    // ===== 事件处理（使用 UI 事件系统） =====
    virtual bool handle_event(ui_event& e) { 
        if (!enabled_ || !visible_) return false;

        switch (e.type) {
            case ui_event_type::mouse_button_down:
                return on_mouse_down(e);
            case ui_event_type::mouse_button_up:
                return on_mouse_up(e);
            case ui_event_type::mouse_motion:
                return on_mouse_move(e);
            case ui_event_type::key_down:
                return on_key_down(e);
            case ui_event_type::key_up:
                return on_key_up(e);
            case ui_event_type::text_input:
                return on_text_input(e);
            default:
                return false;
        }
    }

    // 具体事件处理方法（可被子类重写）
    virtual bool on_mouse_down(ui_event& e) { 
        auto* m = e.mouse();
        if (m && hit_test(m->x, m->y)) {
            return true;
        }
        return false; 
    }
    
    virtual bool on_mouse_up(ui_event& /*e*/) { return false; }
    virtual bool on_mouse_move(ui_event& /*e*/) { return false; }
    virtual bool on_mouse_enter() { return false; }
    virtual bool on_mouse_leave() { return false; }
    virtual bool on_key_down(ui_event& /*e*/) { return false; }
    virtual bool on_key_up(ui_event& /*e*/) { return false; }
    virtual bool on_text_input(ui_event& /*e*/) { return false; }

    // ===== 碰撞检测 =====
    virtual bool hit_test(int px, int py) const {
        return bounds_.contains(px, py);
    }

    // ===== 可见性和启用状态 =====
    virtual void set_visible(bool visible) { visible_ = visible; }
    virtual bool is_visible() const { return visible_; }

    virtual void set_enabled(bool enabled) { enabled_ = enabled; }
    virtual bool is_enabled() const { return enabled_; }

    // ===== 控件状态 =====
    virtual control_state get_state() const { return state_; }
    virtual void set_state(control_state s) { state_ = s; }

    // ===== 名称 =====
    virtual void set_name(const std::string& name) { name_ = name; }
    virtual const std::string& get_name() const { return name_; }

    // ===== 样式应用（预留接口） =====
    virtual void apply_style(const color& bg, const color& text, const color& border) {
        background_color_ = bg;
        text_color_ = text;
        border_color_ = border;
    }

    // ===== 布局拉伸（窗口 resize 时由父容器调用）=====
    virtual void set_stretch_mode(stretch_mode mode) { stretch_mode_ = mode; }
    virtual stretch_mode get_stretch_mode() const { return stretch_mode_; }

    /// 父容器通知子控件可用空间已变化
    /// 默认实现：根据 stretch_mode 自动调整 bounds
    virtual void on_parent_resize(const rect& available) {
        switch (stretch_mode_) {
            case stretch_mode::fill:
                bounds_.x = available.x;
                bounds_.y = available.y;
                bounds_.width = available.width;
                bounds_.height = available.height;
                break;
            case stretch_mode::fill_h:
                bounds_.x = available.x;
                bounds_.width = available.width;
                break;
            case stretch_mode::fill_v:
                bounds_.y = available.y;
                bounds_.height = available.height;
                break;
            case stretch_mode::anchor: {
                // 锚点模式：保持左上角相对偏移
                int rel_x = anchor_x_ - available.x;
                int rel_y = anchor_y_ - available.y;
                bounds_.x = available.x + rel_x;
                bounds_.y = available.y + rel_y;
                break;
            }
            case stretch_mode::manual:
            default:
                break;
        }
    }

    /// 锚点定位：记录参考原点（在 stretch_mode=anchor 时使用）
    void set_anchor(int x, int y) { anchor_x_ = x; anchor_y_ = y; }

    // ===== 字体管理（基类空实现，子类可重写）=====
    virtual void set_font(ui_font* /*font*/) {}
    virtual ui_font* get_font() const { return nullptr; }

    // ===== P3-4: 焦点管理 =====
    /// 控件是否可获得键盘焦点（button/text_input/text_editor/dropdown 等应重写返回 true）
    virtual bool is_focusable() const { return false; }

    /// 设置/取消键盘焦点
    virtual void set_focused(bool /*focused*/) {}

    /// 是否当前拥有键盘焦点
    virtual bool is_focused() const { return false; }
    // 默认返回空（叶节点控件），容器控件重写返回子控件列表
    virtual const std::vector<control_base*>& children() const {
        static const std::vector<control_base*> empty;
        return empty;
    }

    /// 深度优先遍历所有子控件（递归）
    /// callback 返回 true 继续遍历，false 中断遍历
    virtual void for_each_child(std::function<void(control_base*, int depth)> callback, int depth = 0) {
        for (auto* child : children()) {
            if (!child) continue;
            callback(child, depth);
            child->for_each_child(callback, depth + 1);
        }
    }

    /// 深度优先查找：返回第一个满足谓词的子控件（含自身）
    virtual control_base* find_child(std::function<bool(control_base*)> predicate) {
        if (predicate(this)) return this;
        for (auto* child : children()) {
            if (!child) continue;
            if (auto* found = child->find_child(predicate)) return found;
        }
        return nullptr;
    }

    /// 按名称查找子控件
    virtual control_base* find_child_by_name(const std::string& name) {
        return find_child([&name](control_base* c) {
            return c->get_name() == name;
        });
    }

protected:
    std::string text_;
    std::string name_;
    rect bounds_;
    bool visible_ = true;
    bool enabled_ = true;
    control_state state_ = control_state::normal;

    // 基础样式属性
    color background_color_ = color::from_hex(0x404040);
    color text_color_ = color::white();
    color border_color_ = color::transparent();
    int border_width_ = 0;

    // 布局拉伸
    stretch_mode stretch_mode_ = stretch_mode::manual;
    int anchor_x_ = 0;  // 锚点参考原点 X（anchor 模式时使用）
    int anchor_y_ = 0;  // 锚点参考原点 Y（anchor 模式时使用）
};

} // namespace control
} // namespace ui
