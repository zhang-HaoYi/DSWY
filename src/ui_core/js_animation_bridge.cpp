/// @file js_animation_bridge.cpp
/// @brief JS 动画桥接器实现

#include <UI/Window/html/js_animation_bridge.h>
#include <iostream>

namespace ui::html {

js_animation_bridge::js_animation_bridge(scene& scn, parser::html::js_context& js_ctx)
    : scene_(scn), js_ctx_(js_ctx) {}

js_animation_bridge::~js_animation_bridge() = default;

void js_animation_bridge::register_animation_api() {
    js_ctx_.bind_function("animate", [this]() {
        std::cout << "[js_animation] animate() called" << std::endl;
    });

    js_ctx_.bind_function("set_style", [this]() {
        std::cout << "[js_animation] set_style() called" << std::endl;
    });
}

control::model* js_animation_bridge::resolve_selector(const std::string& selector) {
    if (selector.empty()) return nullptr;

    if (selector[0] == '#') {
        std::string id = selector.substr(1);
        return scene_.get_control(id);
    }
    return nullptr;
}

} // namespace ui::html