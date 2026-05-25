#pragma once

// 控件基类 - 重构版本
// 移除对 SDL2 和 RHI 事件的直接依赖，使用抽象接口

#include "../core/ui_types.h"
#include "../core/ui_event.h"
#include "../core/ui_renderer.h"
#include "../../../message/print.hpp"
#include <functional>
#include <string>
#include <unordered_map>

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
        if (hit_test(e.mouse.x, e.mouse.y)) {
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

    // ===== 数据存储 =====
    virtual void set_data(const std::string& key, const std::string& value) {
        custom_data_[key] = value;
    }

    virtual std::string get_data(const std::string& key) const {
        auto it = custom_data_.find(key);
        return (it != custom_data_.end()) ? it->second : "";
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

    // 自定义数据
    std::unordered_map<std::string, std::string> custom_data_;
};

} // namespace control
} // namespace ui
