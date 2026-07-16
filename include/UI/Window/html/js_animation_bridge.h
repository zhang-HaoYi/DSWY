#pragma once

/// @file js_animation_bridge.h
/// @brief JS 动画桥接器：将 JS 动画指令转换为 Window UI 补间动画

#include <parser/html/js_bridge.h>
#include <UI/Window/core/scene.h>
#include <UI/Window/core/animation.h>
#include <string>
#include <memory>

namespace ui::html {

/// JS 动画桥接器
class js_animation_bridge {
public:
    js_animation_bridge(scene& scn, parser::html::js_context& js_ctx);
    ~js_animation_bridge();

    /// 注册所有动画相关的 JS 原生函数
    void register_animation_api();

private:
    // JS 原生函数实现
    static void js_animate_impl(void* user_data, const std::string& selector,
                               double x, double y, double opacity, double scale,
                               double duration, const std::string& easing);

    static void js_set_style_impl(void* user_data, const std::string& selector,
                                 const std::string& property, const std::string& value);

    // 选择器解析
    control_base* resolve_selector(const std::string& selector);

    scene& scene_;
    parser::html::js_context& js_ctx_;
};

} // namespace ui::html