#pragma once

// 控件模型 - 重构版本 v2.1
// S9: 简化为纯代理，移除冗余状态字段，直接委托给 control_base

#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <algorithm>

#include "base.h"
#include "../core/ui_event.h"
#include "../../../message/print.hpp"
#include "../utils/geometry.h"

namespace ui {
namespace control {

// 前向声明
class factory_registry;

// 控件工厂接口
class factory {
public:
    virtual ~factory() = default;
    virtual control_base* create() = 0;
    virtual control_type get_type() const = 0;
};

// 模板工厂
template<typename T>
class factory_impl : public factory {
public:
    control_base* create() override {
        return new T();
    }

    control_type get_type() const override {
        return T::get_static_type();
    }
};

// 控件工厂注册表
class factory_registry {
public:
    static factory_registry& instance() {
        static factory_registry inst;
        return inst;
    }

    void register_factory(control_type type, factory* f) {
        if (!f) return;
        factories_[type] = std::unique_ptr<factory>(f);
    }

    control_base* create_control(control_type type) {
        auto it = factories_.find(type);
        if (it != factories_.end() && it->second) {
            return it->second->create();
        }
        return nullptr;
    }

    std::vector<control_type> get_registered_types() const {
        std::vector<control_type> types;
        for (const auto& [type, _] : factories_) {
            types.push_back(type);
        }
        return types;
    }

private:
    factory_registry() = default;
    std::unordered_map<control_type, std::unique_ptr<factory>> factories_;
};

// 控件模型（S9: 纯代理，所有状态委托给 control_base）
class model {
public:
    model() = default;
    virtual ~model() = default;

    // ===== 加载与卸载 =====
    void load(control_type type) {
        type_ = type;
        control_.reset(factory_registry::instance().create_control(type));
        if (!control_) {
            print(MES::_err, "<UI_Control_Model> 加载控件失败: 类型 " + std::to_string(static_cast<int>(type)));
        }
    }

    void unload() {
        control_.reset();
        type_ = control_type::none;
    }

    // ===== 更新与渲染 =====
    virtual void update(float delta_time) {
        if (!control_) return;
        auto state = control_->get_state();
        if (state == control_state::disabled || state == control_state::hidden) return;
        control_->update(delta_time);
    }

    // 核心改动：接受渲染器参数
    virtual void render(ui_renderer* renderer) {
        if (!control_ || !renderer) return;
        auto state = control_->get_state();
        // 只有 hidden 才跳过渲染；disabled 是“变灰不可交互”而非“隐形”，
        // 否则模态期间 set_enabled(false) 会让整个主界面消失（弹层看起来像单独一页）
        if (state == control_state::hidden) return;
        // 可选裁剪：滚动区域内的控件渲染时压入 scissor，避免越界绘制
        if (has_clip_) renderer->push_scissor(clip_rect_);
        control_->render(renderer);
        if (has_clip_) renderer->pop_scissor();
    }

    // ===== 裁剪（滚动区域用）=====
    // 设置后，本控件渲染时以该矩形为 scissor（如聊天气泡限制在消息区内）
    void set_clip_rect(const ui::rect& r) {
        clip_rect_ = r;
        has_clip_ = true;
    }
    void clear_clip_rect() { has_clip_ = false; }

    // ===== 类型转换 =====
    template<typename T>
    T* get() {
        if (!control_) return nullptr;
        if (control_->get_type() == T::get_static_type()) {
            return static_cast<T*>(control_.get());
        }
        return dynamic_cast<T*>(control_.get());
    }

    template<typename T>
    const T* get() const {
        if (!control_) return nullptr;
        if (control_->get_type() == T::get_static_type()) {
            return static_cast<const T*>(control_.get());
        }
        return dynamic_cast<const T*>(control_.get());
    }

    // ===== 类型信息 =====
    control_type get_type() const { return type_; }
    bool is_type(control_type type) const { return type_ == type; }

    // ===== 状态管理（S9: 纯代理到 control_）=====
    control_state get_state() const {
        return control_ ? control_->get_state() : control_state::normal;
    }

    void set_state(control_state s) {
        if (control_) {
            control_->set_visible(s != control_state::hidden);
            control_->set_enabled(s != control_state::disabled);
            control_->set_state(s);
        }
    }

    bool has_state(control_state s) const {
        return get_state() == s;
    }

    // ===== 事件处理（使用 UI 事件系统） =====
    virtual bool handle_event(ui_event& e) {
        if (!control_) return false;
        auto state = control_->get_state();
        if (state == control_state::disabled || state == control_state::hidden) return false;

        // 先进行碰撞检测
        if (e.type == ui_event_type::mouse_button_down ||
            e.type == ui_event_type::mouse_button_up ||
            e.type == ui_event_type::mouse_motion) {
            
            auto* m = e.mouse();
            if (!m) return false;
            bool inside = control_->hit_test(m->x, m->y);
            
            // 处理鼠标进入/离开
            if (e.type == ui_event_type::mouse_motion) {
                auto current_state = control_->get_state();
                bool was_hovered = (current_state == control_state::hovered || current_state == control_state::pressed);
                
                if (inside && !was_hovered) {
                    control_->set_state(control_state::hovered);
                    return control_->on_mouse_enter();
                } else if (!inside && was_hovered) {
                    control_->set_state(control_state::normal);
                    return control_->on_mouse_leave();
                }
            }
            
            // 处理鼠标按下/释放
            if (e.type == ui_event_type::mouse_button_down && inside) {
                control_->set_state(control_state::pressed);
            } else if (e.type == ui_event_type::mouse_button_up && control_->get_state() == control_state::pressed) {
                control_->set_state(control_state::hovered);
            }
        }

        return control_->handle_event(e);
    }

    // ===== 位置和尺寸（S9: 纯代理到 control_）=====
    void set_position(int x, int y) {
        if (control_) control_->set_position(x, y);
    }

    point get_position() const {
        return control_ ? point(control_->get_x(), control_->get_y()) : point{0, 0};
    }

    void set_size(int w, int h) {
        if (control_) control_->set_size(w, h);
    }

    size get_size() const {
        return control_ ? size(control_->get_width(), control_->get_height()) : size{100, 30};
    }

    rect get_bounds() const {
        return control_ ? control_->get_bounds() : rect{0, 0, 100, 30};
    }

    // ===== 样式代理 =====
    void set_background_color(const color& c) {
        if (control_) control_->set_background_color(c);
    }
    color get_background_color() const {
        return control_ ? control_->get_background_color() : color::white();
    }
    void set_text_color(const color& c) {
        if (control_) control_->set_text_color(c);
    }

    // ===== 名称 =====
    void set_name(const std::string& name) { 
        name_ = name;
        if (control_) control_->set_name(name);
    }
    const std::string& get_name() const { return name_; }

    // ===== 父子关系 =====
    void set_parent(model* parent) { parent_ = parent; }
    model* get_parent() const { return parent_; }

    void set_scene(class scene* s) { scene_ = s; }
    class scene* get_scene() const { return scene_; }

    // ===== 直接访问底层控件 =====
    control_base* get_control() { return control_.get(); }
    const control_base* get_control() const { return control_.get(); }

protected:
    control_type type_ = control_type::none;
    std::unique_ptr<control_base> control_;
    std::string name_;
    model* parent_ = nullptr;
    class scene* scene_ = nullptr;
    ui::rect clip_rect_{};   // 可选裁剪矩形（滚动区域）
    bool has_clip_ = false;
};

} // namespace control
} // namespace ui
