#pragma once

// 动画引擎 - 阶段 C
// 补间动画系统：easing 函数、tween 补间、animation_manager 管理器
// 由 scene/控件的 update(delta_time) 驱动

#include "ui_types.h"
#include <functional>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ui {
namespace animation {

// ===== 缓动函数 =====
enum class easing {
    linear,
    ease_in,
    ease_out,
    ease_in_out,
    bounce,
    back
};

// 缓动函数实现：输入 t∈[0,1]，输出插值因子
inline float apply_easing(easing type, float t) {
    t = (std::max)(0.0f, (std::min)(1.0f, t));
    switch (type) {
        case easing::linear:
            return t;
        case easing::ease_in:
            return t * t;
        case easing::ease_out:
            return t * (2.0f - t);
        case easing::ease_in_out:
            return t < 0.5f ? 2.0f * t * t : -1.0f + (4.0f - 2.0f * t) * t;
        case easing::bounce: {
            if (t < 1.0f / 2.75f) {
                return 7.5625f * t * t;
            } else if (t < 2.0f / 2.75f) {
                t -= 1.5f / 2.75f;
                return 7.5625f * t * t + 0.75f;
            } else if (t < 2.5f / 2.75f) {
                t -= 2.25f / 2.75f;
                return 7.5625f * t * t + 0.9375f;
            } else {
                t -= 2.625f / 2.75f;
                return 7.5625f * t * t + 0.984375f;
            }
        }
        case easing::back: {
            const float c1 = 1.70158f;
            const float c3 = c1 + 1.0f;
            return c3 * t * t * t - c1 * t * t;
        }
        default:
            return t;
    }
}

// ===== 补间类型 =====
enum class tween_type {
    float_value,
    color_value,
    point_value,
    rect_value
};

// ===== 补间完成回调 =====
using tween_callback = std::function<void()>;
using tween_update_callback = std::function<void(float)>;

// ===== 补间对象 =====
// 支持 float、color、point、rect 四种类型的插值
class tween {
public:
    tween() = default;
    ~tween() = default;

    // ===== 工厂方法 =====

    // float 补间
    static tween create_float(float from, float to, float duration,
                              easing ease = easing::linear,
                              tween_callback on_complete = nullptr) {
        tween t;
        t.type_ = tween_type::float_value;
        t.from_f_ = from;
        t.to_f_ = to;
        t.duration_ = duration;
        t.easing_ = ease;
        t.on_complete_ = std::move(on_complete);
        return t;
    }

    // color 补间
    static tween create_color(color from, color to, float duration,
                              easing ease = easing::linear,
                              tween_callback on_complete = nullptr) {
        tween t;
        t.type_ = tween_type::color_value;
        t.from_c_ = from;
        t.to_c_ = to;
        t.duration_ = duration;
        t.easing_ = ease;
        t.on_complete_ = std::move(on_complete);
        return t;
    }

    // point 补间
    static tween create_point(point from, point to, float duration,
                              easing ease = easing::linear,
                              tween_callback on_complete = nullptr) {
        tween t;
        t.type_ = tween_type::point_value;
        t.from_p_ = from;
        t.to_p_ = to;
        t.duration_ = duration;
        t.easing_ = ease;
        t.on_complete_ = std::move(on_complete);
        return t;
    }

    // rect 补间
    static tween create_rect(rect from, rect to, float duration,
                             easing ease = easing::linear,
                             tween_callback on_complete = nullptr) {
        tween t;
        t.type_ = tween_type::rect_value;
        t.from_r_ = from;
        t.to_r_ = to;
        t.duration_ = duration;
        t.easing_ = ease;
        t.on_complete_ = std::move(on_complete);
        return t;
    }

    // ===== 链式配置 =====

    tween& set_delay(float delay) { delay_ = delay; return *this; }
    tween& set_loop(int count) { loop_count_ = count; return *this; }  // 0=无限循环
    tween& set_ping_pong(bool pp) { ping_pong_ = pp; return *this; }
    tween& set_update_callback(tween_update_callback cb) { on_update_ = std::move(cb); return *this; }

    // ===== 更新 =====
    // 返回 true 表示补间已完成（可移除）
    bool update(float delta_time) {
        if (finished_ || paused_) return finished_;

        // 延迟阶段
        if (delay_ > 0.0f) {
            delay_ -= delta_time;
            return false;
        }

        elapsed_ += delta_time;
        float t = (duration_ > 0.0f) ? (elapsed_ / duration_) : 1.0f;

        // 循环处理
        if (t >= 1.0f) {
            if (loop_count_ < 0) {
                // 无限循环
                elapsed_ -= duration_;
                t = elapsed_ / duration_;
                if (ping_pong_) {
                    std::swap(from_f_, to_f_);
                    std::swap(from_c_, to_c_);
                    std::swap(from_p_, to_p_);
                    std::swap(from_r_, to_r_);
                }
            } else if (loop_count_ > 0) {
                // 有限循环
                elapsed_ -= duration_;
                t = elapsed_ / duration_;
                loop_count_--;
                if (ping_pong_) {
                    std::swap(from_f_, to_f_);
                    std::swap(from_c_, to_c_);
                    std::swap(from_p_, to_p_);
                    std::swap(from_r_, to_r_);
                }
            }
        }

        // 完成检测
        if (t >= 1.0f) {
            t = 1.0f;
            finished_ = true;
        }

        float eased_t = apply_easing(easing_, t);

        // 更新当前值
        update_current_value(eased_t);

        // 触发更新回调
        if (on_update_) {
            on_update_(eased_t);
        }

        // 完成回调
        if (finished_ && on_complete_) {
            on_complete_();
        }

        return finished_;
    }

    // ===== 暂停/恢复 =====
    void pause() { paused_ = true; }
    void resume() { paused_ = false; }
    bool is_paused() const { return paused_; }

    // ===== 状态查询 =====
    bool is_finished() const { return finished_; }
    float get_progress() const {
        if (duration_ <= 0.0f) return 1.0f;
        return (std::max)(0.0f, (std::min)(1.0f, elapsed_ / duration_));
    }

    // ===== 值获取 =====
    float get_float() const { return current_f_; }
    color get_color() const { return current_c_; }
    point get_point() const { return current_p_; }
    rect get_rect() const { return current_r_; }
    tween_type get_type() const { return type_; }

    // ===== 重置 =====
    void reset() {
        elapsed_ = 0.0f;
        finished_ = false;
        paused_ = false;
        switch (type_) {
            case tween_type::float_value: current_f_ = from_f_; break;
            case tween_type::color_value: current_c_ = from_c_; break;
            case tween_type::point_value: current_p_ = from_p_; break;
            case tween_type::rect_value: current_r_ = from_r_; break;
        }
    }

    // ===== 标记完成 =====
    void finish() {
        finished_ = true;
        update_current_value(1.0f);
        if (on_complete_) on_complete_();
    }

private:
    void update_current_value(float t) {
        switch (type_) {
            case tween_type::float_value:
                current_f_ = from_f_ + (to_f_ - from_f_) * t;
                break;
            case tween_type::color_value:
                current_c_ = color(
                    static_cast<uint8_t>(from_c_.r + (to_c_.r - from_c_.r) * t),
                    static_cast<uint8_t>(from_c_.g + (to_c_.g - from_c_.g) * t),
                    static_cast<uint8_t>(from_c_.b + (to_c_.b - from_c_.b) * t),
                    static_cast<uint8_t>(from_c_.a + (to_c_.a - from_c_.a) * t)
                );
                break;
            case tween_type::point_value:
                current_p_ = point(
                    static_cast<int>(from_p_.x + (to_p_.x - from_p_.x) * t),
                    static_cast<int>(from_p_.y + (to_p_.y - from_p_.y) * t)
                );
                break;
            case tween_type::rect_value:
                current_r_ = rect(
                    static_cast<int>(from_r_.x + (to_r_.x - from_r_.x) * t),
                    static_cast<int>(from_r_.y + (to_r_.y - from_r_.y) * t),
                    static_cast<int>(from_r_.width + (to_r_.width - from_r_.width) * t),
                    static_cast<int>(from_r_.height + (to_r_.height - from_r_.height) * t)
                );
                break;
        }
    }

    // 联合存储 from/to/current 值
    tween_type type_ = tween_type::float_value;
    float from_f_ = 0.0f, to_f_ = 0.0f, current_f_ = 0.0f;
    color from_c_, to_c_, current_c_;
    point from_p_, to_p_, current_p_;
    rect from_r_, to_r_, current_r_;

    // 动画参数
    float duration_ = 0.0f;
    float elapsed_ = 0.0f;
    float delay_ = 0.0f;
    easing easing_ = easing::linear;
    int loop_count_ = 0;   // 0=无限循环, >0=循环次数, <0=不循环
    bool ping_pong_ = false;

    // 状态
    bool finished_ = false;
    bool paused_ = false;

    // 回调
    tween_callback on_complete_;
    tween_update_callback on_update_;
};

// ===== 动画管理器 =====
// 管理多个活跃的 tween，由 scene/控件的 update() 驱动
class animation_manager {
public:
    animation_manager() = default;
    ~animation_manager() = default;

    // ===== 添加补间 =====
    // 返回 tween 指针，可用于后续控制（暂停/恢复/取消）
    tween* add_tween(tween tw) {
        tweens_.push_back(std::move(tw));
        return &tweens_.back();
    }

    // 便捷方法：添加 float 补间
    // 在动画过程中自动更新 target 引用
    tween* animate(float& target, float to, float duration,
                   easing ease = easing::linear,
                   tween_callback on_complete = nullptr) {
        float from = target;
        auto tw = tween::create_float(from, to, duration, ease,
            [on = std::move(on_complete), &target, to]() {
                target = to;
                if (on) on();
            });
        // 在动画过程中更新目标值
        tw.set_update_callback([&target, from, to](float t) {
            target = from + (to - from) * t;
        });
        return add_tween(std::move(tw));
    }

    // 便捷方法：添加 color 补间
    // 在动画过程中自动更新 target 引用
    tween* animate(color& target, color to, float duration,
                   easing ease = easing::linear,
                   tween_callback on_complete = nullptr) {
        color from = target;
        auto tw = tween::create_color(from, to, duration, ease,
            [on = std::move(on_complete), &target, to]() {
                target = to;
                if (on) on();
            });
        // 在动画过程中更新目标值
        tw.set_update_callback([&target, from, to](float t) {
            target = color(
                static_cast<uint8_t>(from.r + (to.r - from.r) * t),
                static_cast<uint8_t>(from.g + (to.g - from.g) * t),
                static_cast<uint8_t>(from.b + (to.b - from.b) * t),
                static_cast<uint8_t>(from.a + (to.a - from.a) * t)
            );
        });
        return add_tween(std::move(tw));
    }

    // ===== 更新所有补间 =====
    void update(float delta_time) {
        for (auto it = tweens_.begin(); it != tweens_.end(); ) {
            if (it->update(delta_time)) {
                it = tweens_.erase(it);
            } else {
                ++it;
            }
        }
    }

    // ===== 移除操作 =====
    void remove_tween(tween* tw) {
        for (auto it = tweens_.begin(); it != tweens_.end(); ++it) {
            if (&(*it) == tw) {
                tweens_.erase(it);
                return;
            }
        }
    }

    void clear() { tweens_.clear(); }

    // ===== 状态查询 =====
    bool has_active_tweens() const { return !tweens_.empty(); }
    size_t get_tween_count() const { return tweens_.size(); }

    // ===== 暂停/恢复所有 =====
    void pause_all() {
        for (auto& tw : tweens_) tw.pause();
    }

    void resume_all() {
        for (auto& tw : tweens_) tw.resume();
    }

    // ===== 获取所有补间 =====
    const std::vector<tween>& get_tweens() const { return tweens_; }
    std::vector<tween>& get_tweens() { return tweens_; }

private:
    std::vector<tween> tweens_;
};

} // namespace animation
} // namespace ui
