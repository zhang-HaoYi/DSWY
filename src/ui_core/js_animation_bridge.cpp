/// @file js_animation_bridge.cpp
/// @brief JS 动画桥接器实现

#include <UI/Window/html/js_animation_bridge.h>
#include <iostream>
#include <functional>

namespace ui::html {

/// 回调数据结构
struct AnimationCallbackData {
    js_animation_bridge* bridge;
};

js_animation_bridge::js_animation_bridge(scene& scn, parser::html::js_context& js_ctx)
    : scene_(scn), js_ctx_(js_ctx) {}

js_animation_bridge::~js_animation_bridge() = default;

void js_animation_bridge::register_animation_api() {
    // 注册 animate 函数
    js_ctx_.bind_function("animate", [this]() {
        // 简化实现：实际需要解析 JS 参数
        std::cout << "animate() called" << std::endl;
    });
    
    // 注册 set_style 函数
    js_ctx_.bind_function("set_style", [this]() {
        std::cout << "set_style() called" << std::endl;
    });
}

void js_animation_bridge::js_animate_impl(void* user_data, const std::string& selector,
                                         double x, double y, double opacity, double scale,
                                         double duration, const std::string& easing) {
    auto* bridge = static_cast<js_animation_bridge*>(user_data);
    if (!bridge) return;
    
    auto* control = bridge->resolve_selector(selector);
    if (!control) return;
    
    // 创建补间动画
    animation::easing ease = animation::easing::linear;
    if (easing == "ease_in") ease = animation::easing::ease_in;
    else if (easing == "ease_out") ease = animation::easing::ease_out;
    else if (easing == "ease_in_out") ease = animation::easing::ease_in_out;
    
    // 添加位置动画
    float current_x = control->get_bounds().x;
    float current_y = control->get_bounds().y;
    bridge->scene_.get_animation_manager().animate(current_x, static_cast<float>(x),
                                                   static_cast<float>(duration) / 1000.0f, ease);
    bridge->scene_.get_animation_manager().animate(current_y, static_cast<float>(y),
                                                   static_cast<float>(duration) / 1000.0f, ease);
}

void js_animation_bridge::js_set_style_impl(void* user_data, const std::string& selector,
                                           const std::string& property, const std::string& value) {
    auto* bridge = static_cast<js_animation_bridge*>(user_data);
    if (!bridge) return;
    
    auto* control = bridge->resolve_selector(selector);
    if (!control) return;
    
    // 解析样式属性
    if (property == "background_color") {
        color c = color::from_hex(value);
        control->set_background_color(c);
    } else if (property == "text_color") {
        color c = color::from_hex(value);
        control->set_text_color(c);
    }
}

control_base* js_animation_bridge::resolve_selector(const std::string& selector) {
    if (selector.empty()) return nullptr;
    
    if (selector[0] == '#') {
        // ID 选择器
        std::string id = selector.substr(1);
        return scene_.find_control_by_name(id);
    } else if (selector[0] == '.') {
        // 类选择器（简化实现）
        return nullptr;
    } else {
        // 标签选择器
        return nullptr;
    }
}

} // namespace ui::html