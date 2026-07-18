#pragma once

// 动画 Mixin
// 职责：管理控件的动画系统（动画管理器、动画更新）
// 设计理念：按需创建，无动画控件不继承此 Mixin，零内存开销

#include "../../core/animation.h"
#include <memory>

namespace ui {
namespace control {
namespace mixin {

// 动画 Mixin 类
template<typename Derived>
class animation_mixin {
public:
    animation_mixin() = default;
    virtual ~animation_mixin() = default;

    // ===== 更新（驱动动画管理器）=====
    virtual void update_animation(float delta_time) {
        if (anim_manager_) {
            anim_manager_->update(delta_time);
        }
    }

    // ===== 动画管理器访问 =====
    /// 获取动画管理器（首次调用时自动创建）
    animation::animation_manager& animations() {
        if (!anim_manager_) {
            anim_manager_ = std::make_unique<animation::animation_manager>();
        }
        return *anim_manager_;
    }

    /// 检查是否有动画管理器（不创建）
    bool has_animations() const {
        return anim_manager_ != nullptr && anim_manager_->has_active_tweens();
    }

    /// 获取动画管理器（仅查询，不创建）
    const animation::animation_manager* get_animations() const {
        return anim_manager_.get();
    }

protected:
    // 动画管理器（按需创建，无动画控件不占内存）
    std::unique_ptr<animation::animation_manager> anim_manager_;

    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace control
} // namespace ui