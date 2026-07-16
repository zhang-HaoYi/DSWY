#pragma once

/// @file js_animation_bridge.h
/// @brief JS 动画桥接器：将 JS 动画指令转换为 Window UI 补间动画

#include <parser/html/js_bridge.h>
#include <UI/Window/scene.h>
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
    // 选择器解析
    control::model* resolve_selector(const std::string& selector);

    scene& scene_;
    parser::html::js_context& js_ctx_;
};

} // namespace ui::html