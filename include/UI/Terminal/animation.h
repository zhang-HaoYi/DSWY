#pragma once

/**
 * @file animation.h
 * @brief 终端 UI 动画系统（帧驱动，对齐 Window UI 的 animation.h）
 *
 * 提供缓动函数（easing）与补间（tween）工具，供终端控件实现
 * 平滑过渡 / 呼吸 / 闪烁等帧动画效果：
 *   - 控件在 update(delta_ms) 中调用 tween::update 推进动画；
 *   - 渲染时用 tween::value() 读取插值结果。
 */

#include <algorithm>
#include <cmath>

namespace ui {
namespace terminal {

/// @brief 缓动类型
enum class easing {
    linear,       ///< 匀速
    ease_in,      ///< 加速
    ease_out,     ///< 减速
    ease_in_out,  ///< 先加速后减速
    ease_out_back,///< 减速并回弹
    bounce        ///< 弹跳
};

/// @brief 应用缓动曲线
/// @param t 归一化进度（0.0 ~ 1.0）
inline float apply_easing(easing e, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (e) {
        case easing::linear:      return t;
        case easing::ease_in:     return t * t;
        case easing::ease_out:    return 1.0f - (1.0f - t) * (1.0f - t);
        case easing::ease_in_out:
            return t < 0.5f ? 2.0f * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) / 2.0f;
        case easing::ease_out_back: {
            const float c1 = 1.70158f;
            const float c3 = c1 + 1.0f;
            return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
        }
        case easing::bounce: {
            const float n1 = 7.5625f;
            const float d1 = 2.75f;
            if (t < 1.0f / d1)       return n1 * t * t;
            if (t < 2.0f / d1) {
                t -= 1.5f / d1; return n1 * t * t + 0.75f;
            }
            if (t < 2.5f / d1) {
                t -= 2.25f / d1; return n1 * t * t + 0.9375f;
            }
            t -= 2.625f / d1; return n1 * t * t + 0.984375f;
        }
    }
    return t;
}

/// @brief 数值补间（帧驱动）
struct tween {
    float from = 0.0f;              ///< 起始值
    float to = 0.0f;                ///< 目标值
    float duration_ms = 200.0f;     ///< 时长（毫秒）
    float elapsed_ms = 0.0f;        ///< 已耗时（毫秒）
    easing ease = easing::ease_out; ///< 缓动类型
    bool running = false;           ///< 是否在运行

    /// @brief 启动补间
    void start(float from_value, float to_value, float duration, easing e = easing::ease_out) {
        from = from_value;
        to = to_value;
        duration_ms = std::max(1.0f, duration);
        elapsed_ms = 0.0f;
        ease = e;
        running = true;
    }

    /// @brief 停止并定格在当前进度
    void stop() { running = false; }

    /// @brief 推进动画
    /// @return true 表示仍在运行，false 表示已结束
    bool update(int delta_ms) {
        if (!running) return false;
        elapsed_ms += static_cast<float>(delta_ms);
        if (elapsed_ms >= duration_ms) {
            elapsed_ms = duration_ms;
            running = false;
        }
        return running;
    }

    /// @brief 归一化进度（0.0 ~ 1.0，未缓动）
    [[nodiscard]] float progress() const {
        return duration_ms > 0.0f ? std::clamp(elapsed_ms / duration_ms, 0.0f, 1.0f) : 1.0f;
    }

    /// @brief 缓动后的归一化进度（0.0 ~ 1.0）
    [[nodiscard]] float eased() const {
        return apply_easing(ease, progress());
    }

    /// @brief 当前插值结果
    [[nodiscard]] float value() const {
        return from + (to - from) * eased();
    }
};

/// @brief 便捷：单次线性插值
inline float lerp(float a, float b, float t) {
    return a + (b - a) * std::clamp(t, 0.0f, 1.0f);
}

/// @brief 便捷：往返摆动值（用于呼吸/闪烁，周期毫秒）
/// @param period_ms 完整周期时长
inline float ping_pong(int elapsed_ms, float period_ms) {
    if (period_ms <= 0.0f) return 0.0f;
    float phase = std::fmod(static_cast<float>(elapsed_ms), period_ms) / period_ms;
    return 1.0f - std::abs(2.0f * phase - 1.0f);   // 0 -> 1 -> 0
}

} // namespace terminal
} // namespace ui
