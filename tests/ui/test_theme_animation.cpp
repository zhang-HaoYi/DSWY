/**
 * @file test_theme_animation.cpp
 * @brief 主题切换与动画引擎兼容性测试
 *
 * 测试场景：
 * 1. 主题切换时，正在播放的动画不中断
 * 2. 主题切换后，新启动的动画使用新主题颜色
 * 3. 快速连续切换主题，动画行为正常
 * 4. 淡入/淡出过渡动画效果
 *
 * 使用 debug::test 框架，无需图形窗口，纯逻辑验证。
 */

#include <debug/test.hpp>

#include "UI/Window/core/animation.h"
#include "UI/Window/theme.h"

#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

using namespace ui;
using namespace ui::animation;

// ============================================================
// 辅助：模拟时间推进
// ============================================================

/// 以固定步长推进动画管理器，模拟帧更新
static void advance_frames(animation_manager& mgr, int frames, float dt = 0.016f) {
    for (int i = 0; i < frames; ++i) {
        mgr.update(dt);
    }
}

// ============================================================
// 测试 1: 主题切换不中断正在播放的动画
// ============================================================
DEBUG_TEST(theme_animation, theme_switch_does_not_interrupt) {
    // 初始化主题管理器
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    // 创建动画管理器，添加一个持续动画
    animation_manager mgr;
    float value = 0.0f;
    mgr.animate(value, 100.0f, 1.0f, easing::linear);

    // 推进一半进度
    advance_frames(mgr, 30, 0.016f);  // ~0.48s
    float mid_value = value;
    DEBUG_EXPECT_TRUE(mid_value > 0.0f);
    DEBUG_EXPECT_TRUE(mid_value < 100.0f);

    // 在动画播放中途切换主题
    tm.set_fluent_dark();
    DEBUG_EXPECT_TRUE(mgr.has_active_tweens());

    // 继续推进动画，验证动画仍然在播放
    advance_frames(mgr, 40, 0.016f);  // ~0.64s 剩余
    DEBUG_EXPECT_FLOAT_EQ(value, 100.0f, 1.0f);

    // 验证动画已完成
    DEBUG_EXPECT_FALSE(mgr.has_active_tweens());
}

// ============================================================
// 测试 2: 主题切换后，新动画使用新主题颜色
// ============================================================
DEBUG_TEST(theme_animation, new_animation_uses_new_theme) {
    auto& tm = theme_manager::get();
    tm.init();

    // 切换到暗色主题
    tm.set_fluent_dark();
    const auto& dark_palette = tm.palette();

    // 创建颜色动画，目标值使用当前主题的主色
    color target_color = dark_palette.primary;
    animation_manager mgr;
    color anim_color = color::black();
    auto* tw = mgr.animate(anim_color, target_color, 0.5f, easing::linear);
    DEBUG_EXPECT_NE(tw, nullptr);

    // 推进动画完成
    advance_frames(mgr, 60, 0.016f);  // ~0.96s > 0.5s
    DEBUG_EXPECT_TRUE(anim_color.r == target_color.r &&
                      anim_color.g == target_color.g &&
                      anim_color.b == target_color.b &&
                      anim_color.a == target_color.a);

    // 切换到浅色主题，验证新主题颜色不同
    tm.set_fluent_light();
    const auto& light_palette = tm.palette();
    color light_primary = light_palette.primary;

    // 新动画使用新主题颜色
    color new_anim_color = color::black();
    mgr.animate(new_anim_color, light_primary, 0.5f, easing::linear);
    advance_frames(mgr, 60, 0.016f);
    DEBUG_EXPECT_TRUE(new_anim_color.r == light_primary.r &&
                      new_anim_color.g == light_primary.g &&
                      new_anim_color.b == light_primary.b &&
                      new_anim_color.a == light_primary.a);
}

// ============================================================
// 测试 3: 快速连续切换主题
// ============================================================
DEBUG_TEST(theme_animation, rapid_theme_switch) {
    auto& tm = theme_manager::get();
    tm.init();

    // 在动画运行时快速切换主题多次
    animation_manager mgr;
    float value = 0.0f;
    mgr.animate(value, 50.0f, 2.0f, easing::linear);

    // 快速切换主题 10 次
    for (int i = 0; i < 10; ++i) {
        tm.set_fluent_light();
        tm.set_fluent_dark();
        advance_frames(mgr, 2, 0.016f);  // 每帧之间切换
    }

    // 验证动画管理器没有崩溃，动画仍在运行
    DEBUG_EXPECT_TRUE(mgr.has_active_tweens());
    DEBUG_EXPECT_TRUE(value > 0.0f);

    // 完成剩余动画
    advance_frames(mgr, 120, 0.016f);
    DEBUG_EXPECT_FLOAT_EQ(value, 50.0f, 1.0f);
    DEBUG_EXPECT_FALSE(mgr.has_active_tweens());
}

// ============================================================
// 测试 4: 主题切换回调不影响动画
// ============================================================
DEBUG_TEST(theme_animation, theme_callback_does_not_affect_animation) {
    auto& tm = theme_manager::get();
    tm.init();

    // 注册主题切换回调
    int callback_count = 0;
    tm.on_changed([&](const theme&) {
        callback_count++;
    });

    // 启动动画
    animation_manager mgr;
    float value = 0.0f;
    mgr.animate(value, 100.0f, 0.5f, easing::linear);

    // 切换主题，回调应被触发
    tm.set_fluent_dark();
    DEBUG_EXPECT_EQ(callback_count, 1);

    // 验证动画仍在运行
    DEBUG_EXPECT_TRUE(mgr.has_active_tweens());
    advance_frames(mgr, 30, 0.016f);
    DEBUG_EXPECT_TRUE(value > 0.0f);

    // 再次切换主题
    tm.set_fluent_light();
    DEBUG_EXPECT_EQ(callback_count, 2);

    // 完成动画
    advance_frames(mgr, 30, 0.016f);
    DEBUG_EXPECT_FLOAT_EQ(value, 100.0f, 1.0f);
}

// ============================================================
// 测试 5: 淡入/淡出颜色过渡动画
// ============================================================
DEBUG_TEST(theme_animation, fade_transition_animation) {
    // 模拟从旧主题色到新主题色的淡入淡出过渡
    color from_color = color::from_hex(0x0078D4);  // Fluent Light 主色
    color to_color = color::from_hex(0x60CDFF);     // Fluent Dark 主色

    // 创建补间动画模拟淡入淡出
    auto tw = tween::create_color(from_color, to_color, 1.0f, easing::ease_in_out);
    tw.set_update_callback([](float t) {
        // 验证进度在有效范围内
        DEBUG_EXPECT_TRUE(t >= 0.0f);
        DEBUG_EXPECT_TRUE(t <= 1.0f);
    });

    // 推进到 50%
    tw.update(0.5f);
    color mid = tw.get_color();
    // 中间色应介于 from 和 to 之间
    bool mid_diff_from = (mid.r != from_color.r || mid.g != from_color.g ||
                          mid.b != from_color.b || mid.a != from_color.a);
    bool mid_diff_to   = (mid.r != to_color.r || mid.g != to_color.g ||
                          mid.b != to_color.b || mid.a != to_color.a);
    DEBUG_EXPECT_TRUE(mid_diff_from);
    DEBUG_EXPECT_TRUE(mid_diff_to);

    // 完成动画
    tw.update(0.5f);
    DEBUG_EXPECT_TRUE(tw.is_finished());
    color final = tw.get_color();
    DEBUG_EXPECT_EQ(final.r, to_color.r);
    DEBUG_EXPECT_EQ(final.g, to_color.g);
    DEBUG_EXPECT_EQ(final.b, to_color.b);
    DEBUG_EXPECT_EQ(final.a, to_color.a);
}

// ============================================================
// 测试 6: 动画暂停/恢复与主题切换不冲突
// ============================================================
DEBUG_TEST(theme_animation, pause_resume_with_theme_switch) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    animation_manager mgr;
    float value = 0.0f;
    mgr.animate(value, 100.0f, 1.0f, easing::linear);

    // 推进部分
    advance_frames(mgr, 15, 0.016f);
    float before_pause = value;

    // 暂停所有动画
    mgr.pause_all();
    DEBUG_EXPECT_TRUE(mgr.has_active_tweens());

    // 暂停时切换主题
    tm.set_fluent_dark();

    // 推进帧，值不应变化
    advance_frames(mgr, 10, 0.016f);
    DEBUG_EXPECT_FLOAT_EQ(value, before_pause, 0.01f);

    // 恢复动画
    mgr.resume_all();
    advance_frames(mgr, 50, 0.016f);
    DEBUG_EXPECT_FLOAT_EQ(value, 100.0f, 1.0f);
}

// ============================================================
// 测试 7: 多动画与主题切换
// ============================================================
DEBUG_TEST(theme_animation, multiple_tweens_with_theme_switch) {
    auto& tm = theme_manager::get();
    tm.init();

    animation_manager mgr;
    float val1 = 0.0f, val2 = 0.0f, val3 = 0.0f;

    // 添加三个不同持续时间的动画
    mgr.animate(val1, 10.0f, 0.3f, easing::linear);
    mgr.animate(val2, 20.0f, 0.6f, easing::ease_out);
    mgr.animate(val3, 30.0f, 0.9f, easing::ease_in);

    // 切换主题
    tm.set_fluent_dark();
    advance_frames(mgr, 20, 0.016f);  // ~0.32s

    // val1 应该已完成，val2 和 val3 应还在进行中
    DEBUG_EXPECT_FLOAT_EQ(val1, 10.0f, 0.5f);
    DEBUG_EXPECT_TRUE(val2 > 0.0f);
    DEBUG_EXPECT_TRUE(val2 < 20.0f);
    DEBUG_EXPECT_TRUE(val3 > 0.0f);
    DEBUG_EXPECT_TRUE(val3 < 30.0f);

    // 再次切换主题
    tm.set_fluent_light();
    advance_frames(mgr, 40, 0.016f);  // ~0.64s，总共 ~0.96s

    // 所有动画应已完成
    DEBUG_EXPECT_FLOAT_EQ(val2, 20.0f, 0.5f);
    DEBUG_EXPECT_FLOAT_EQ(val3, 30.0f, 0.5f);
    DEBUG_EXPECT_FALSE(mgr.has_active_tweens());
}

// ============================================================
// 测试 8: easing 函数在主题切换后行为正确
// ============================================================
DEBUG_TEST(theme_animation, easing_after_theme_switch) {
    auto& tm = theme_manager::get();
    tm.init();

    // 测试各种 easing 函数在主题切换后的行为
    // 注意：back easing 会在中间时刻产生负值（overshoot 特性），属于正常行为
    auto test_easing = [&](easing ease_type, const char* name) {
        tm.set_fluent_light();

        animation_manager mgr;
        float value = 0.0f;
        mgr.animate(value, 100.0f, 0.5f, ease_type);

        // 切换主题
        tm.set_fluent_dark();

        // 推进到一半
        advance_frames(mgr, 15, 0.016f);
        float mid = value;
        // back easing 会 overshoot 低于起始值，不检查下限
        if (ease_type != easing::back) {
            DEBUG_EXPECT_TRUE(mid >= 0.0f);
        }
        DEBUG_EXPECT_TRUE(mid <= 100.0f);

        // 完成动画
        advance_frames(mgr, 20, 0.016f);
        DEBUG_EXPECT_FLOAT_EQ(value, 100.0f, 0.5f);
    };

    test_easing(easing::linear, "linear");
    test_easing(easing::ease_in, "ease_in");
    test_easing(easing::ease_out, "ease_out");
    test_easing(easing::ease_in_out, "ease_in_out");
    test_easing(easing::bounce, "bounce");
    test_easing(easing::back, "back");
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}