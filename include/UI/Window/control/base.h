#pragma once

// 控件基类 - 重构版本 v3.0
// 使用 Mixin 组合模式，职责拆分：
// - property_mixin：基础属性（文本、名称、位置、尺寸、状态）
// - style_mixin：样式管理（颜色、边框）
// - layout_mixin：布局响应（拉伸、锚点）
// - event_handler：事件处理（鼠标、键盘、碰撞）
// - hierarchy_mixin：层级结构（子控件管理）
// - animation_mixin：动画系统（按需创建）

#include "../core/ui_types.h"
#include "../core/ui_event.h"
#include "../core/ui_renderer.h"
#include "../core/animation.h"
#include "../../Widget/text_policy.h"
#include "mixin/mixin_entry.h"
#include "../../../message/print.hpp"
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ui {
namespace control {

// 控件基类：组合多个 Mixin
class control_base
    : public mixin::property_mixin<control_base>,      // 基础属性
      public mixin::style_mixin<control_base>,         // 样式管理
      public mixin::layout_mixin<control_base>,        // 布局响应
      public mixin::event_handler<control_base>,       // 事件处理
      public mixin::hierarchy_mixin<control_base>,     // 层级结构
      public mixin::animation_mixin<control_base> {    // 动画系统

protected:
    ui::widget::TextPolicy text_policy_;
    std::string tooltip_text_;

public:
    control_base() = default;
    virtual ~control_base() = default;

    // ===== 类型信息 =====
    virtual control_type get_type() const = 0;

    // ===== 渲染（核心接口） =====
    virtual void render(ui_renderer* renderer) = 0;

    // ===== 更新（驱动动画） =====
    virtual void update(float delta_time) {
        update_animation(delta_time);
    }

    // ===== 事件处理入口 =====
    // 连接 property_mixin 和 event_handler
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

    // ===== 父容器调整适配器 =====
    // 连接 property_mixin 和 layout_mixin
    virtual void on_parent_resize(const rect& available) {
        mixin::layout_mixin<control_base>::on_parent_resize(bounds_, available);
    }

    // ===== 焦点管理 =====
    virtual bool is_focusable() const { return false; }
    virtual void set_focused(bool /*focused*/) {}
    virtual bool is_focused() const { return false; }

    // ===== 字体管理 =====
    virtual void set_font(ui_font* /*font*/) {}
    virtual ui_font* get_font() const { return nullptr; }

    // ===== 通用省略号与悬浮气泡属性（与 Terminal 侧对称）=====
    void set_text_policy(const ui::widget::TextPolicy& policy) { text_policy_ = policy; }
    const ui::widget::TextPolicy& get_text_policy() const { return text_policy_; }
    void set_tooltip_text(const std::string& text) { tooltip_text_ = text; }
    const std::string& get_tooltip_text() const { return tooltip_text_; }
    void set_tooltip_enabled(bool enabled) { text_policy_.tooltip_enabled = enabled; }
    bool get_tooltip_enabled() const { return text_policy_.tooltip_enabled; }
    void set_tooltip_delay_ms(int delay_ms) {
        text_policy_.tooltip_delay_ms = (std::max)(0, delay_ms);
    }
    int get_tooltip_delay_ms() const { return text_policy_.tooltip_delay_ms; }
    void set_ellipsis_enabled(bool enabled) { text_policy_.ellipsis_enabled = enabled; }
    bool get_ellipsis_enabled() const { return text_policy_.ellipsis_enabled; }
    void set_ellipsis_text(const std::string& text) { text_policy_.ellipsis_text = text; }
    const std::string& get_ellipsis_text() const { return text_policy_.ellipsis_text; }

    // 控件当前文本是否因超出自身显示区而被省略；由具体控件覆写
    virtual bool is_text_truncated() const { return false; }

    // 显式 tooltip 优先；否则仅对已截断文本返回全文
    std::string effective_tooltip_text() const {
        if (!get_tooltip_enabled()) return std::string();
        if (!tooltip_text_.empty()) return tooltip_text_;
        if (is_text_truncated()) return get_text();
        return std::string();
    }

    // ===== 层级管理（在 control_base 中实现，不依赖 hierarchy_mixin）=====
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
};

} // namespace control
} // namespace ui