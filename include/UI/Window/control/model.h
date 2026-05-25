#pragma once

// 控件模型 - 重构版本
// 适配新的抽象接口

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
#include "../control.h"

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

// 控件模型
class model {
public:
    model() = default;
    virtual ~model() = default;

    // ===== 加载与卸载 =====
    void load(control_type type) {
        type_ = type;
        control_.reset(factory_registry::instance().create_control(type));
        if (control_.get()) {
            state_ = control_state::normal;
        } else {
            print(MES::_err, "<UI_Control_Model> 加载控件失败: 类型 " + std::to_string(static_cast<int>(type)));
        }
    }

    void unload() {
        control_.reset();
        type_ = control_type::none;
        state_ = control_state::normal;
    }

    // ===== 更新与渲染 =====
    virtual void update([[maybe_unused]] float delta_time) {
        if (!control_) return;
        if (state_ == control_state::disabled || state_ == control_state::hidden) return;
    }

    // 核心改动：接受渲染器参数
    virtual void render(ui_renderer* renderer) {
        if (!control_ || state_ == control_state::hidden || !renderer) return;
        if (state_ == control_state::disabled) return;
        control_->render(renderer);
    }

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

    // ===== 状态管理 =====
    control_state get_state() const { return state_; }
    void set_state(control_state s) {
        state_ = s;
        if (control_.get()) {
            control_->set_visible(s != control_state::hidden);
            control_->set_enabled(s != control_state::disabled);
            control_->set_state(s);
        }
    }
    bool has_state(control_state s) const { return state_ == s; }

    // ===== 事件处理（使用 UI 事件系统） =====
    virtual bool handle_event(ui_event& e) {
        if (!control_ || state_ == control_state::disabled || state_ == control_state::hidden) return false;

        // 先进行碰撞检测
        if (e.type == ui_event_type::mouse_button_down ||
            e.type == ui_event_type::mouse_button_up ||
            e.type == ui_event_type::mouse_motion) {
            
            bool inside = control_->hit_test(e.mouse.x, e.mouse.y);
            
            // 处理鼠标进入/离开
            if (e.type == ui_event_type::mouse_motion) {
                bool was_hovered = (state_ == control_state::hovered || state_ == control_state::pressed);
                
                if (inside && !was_hovered) {
                    state_ = control_state::hovered;
                    control_->set_state(control_state::hovered);
                    return control_->on_mouse_enter();
                } else if (!inside && was_hovered) {
                    state_ = control_state::normal;
                    control_->set_state(control_state::normal);
                    return control_->on_mouse_leave();
                }
            }
            
            // 处理鼠标按下/释放
            if (e.type == ui_event_type::mouse_button_down && inside) {
                state_ = control_state::pressed;
                control_->set_state(control_state::pressed);
            } else if (e.type == ui_event_type::mouse_button_up && state_ == control_state::pressed) {
                state_ = control_state::hovered;
                control_->set_state(control_state::hovered);
            }
        }

        return control_->handle_event(e);
    }

    // ===== 位置和尺寸 =====
    void set_position(int x, int y) {
        position_ = {x, y};
        if (control_.get()) control_->set_position(x, y);
    }
    point get_position() const { return position_; }

    void set_size(int w, int h) {
        dimensions_ = {w, h};
        if (control_.get()) control_->set_size(w, h);
    }
    size get_size() const { return dimensions_; }

    rect get_bounds() const {
        return {position_.x, position_.y, dimensions_.width, dimensions_.height};
    }

    // ===== 名称 =====
    void set_name(const std::string& name) { 
        name_ = name;
        if (control_.get()) control_->set_name(name);
    }
    const std::string& get_name() const { return name_; }

    // ===== 父子关系 =====
    void set_parent(model* parent) { parent_ = parent; }
    model* get_parent() const { return parent_; }

    void set_scene(class scene* s) { scene_ = s; }
    class scene* get_scene() const { return scene_; }

protected:
    control_type type_ = control_type::none;
    std::unique_ptr<control_base> control_;
    control_state state_ = control_state::normal;
    point position_{0, 0};
    size dimensions_{100, 30};
    std::string name_;
    model* parent_ = nullptr;
    class scene* scene_ = nullptr;
};

} // namespace control
} // namespace ui
