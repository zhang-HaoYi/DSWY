#pragma once

// 动画 Mixin（终端版，对齐 Window control/mixin/animation_mixin.h）
// 职责：帧驱动动画。持有补间容器，update(delta_ms) 统一推进；
//       具体控件可把 tween 注册到此容器，或在自身 update 中维护自有补间。

#include "../../animation.h"
#include <vector>

namespace ui {
namespace terminal {
namespace mixin {

// 动画 Mixin 类
template<typename Derived>
class animation_mixin {
public:
    animation_mixin() = default;
    virtual ~animation_mixin() = default;

    // ===== 帧更新：推进所有补间 =====
    virtual void update(int delta_ms) {
        for (auto it = tweens_.begin(); it != tweens_.end(); ) {
            if (!it->update(delta_ms)) {
                it = tweens_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // ===== 注册补间 =====
    void add_tween(tween tw) { tweens_.push_back(std::move(tw)); }
    bool has_active_tweens() const { return !tweens_.empty(); }
    size_t tween_count() const { return tweens_.size(); }

protected:
    std::vector<tween> tweens_;

    Derived* derived() { return static_cast<Derived*>(this); }
    const Derived* derived() const { return static_cast<const Derived*>(this); }
};

} // namespace mixin
} // namespace terminal
} // namespace ui
