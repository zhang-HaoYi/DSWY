/// @file js_animation_bridge.cpp
/// @brief JS 动画桥接器实现

#include <UI/Window/html/js_animation_bridge.h>
#include <iostream>
#include <cstdlib>

namespace ui::html {

static color parse_hex_color(const std::string& hex) {
    if (hex.empty() || hex[0] != '#') return color::white();
    unsigned int r = 0, g = 0, b = 0;
    std::sscanf(hex.c_str(), "#%02x%02x%02x", &r, &g, &b);
    return color(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}

js_animation_bridge::js_animation_bridge(scene& scn, parser::html::js_context& js_ctx)
    : scene_(scn), js_ctx_(js_ctx) {}

js_animation_bridge::~js_animation_bridge() = default;

void js_animation_bridge::register_animation_api() {
    js_ctx_.bind_function("set_style", [this]() {
        auto sel = js_ctx_.get_global_string("__set_style_selector");
        auto prop = js_ctx_.get_global_string("__set_style_property");
        auto val = js_ctx_.get_global_string("__set_style_value");
        if (!sel || !prop || !val) return;
        auto* m = resolve_selector(*sel);
        if (!m) return;
        if (*prop == "background_color") m->set_background_color(parse_hex_color(*val));
        else if (*prop == "text_color") m->set_text_color(parse_hex_color(*val));
        else if (*prop == "x") m->set_position(std::stoi(*val), m->get_position().y);
        else if (*prop == "y") m->set_position(m->get_position().x, std::stoi(*val));
    });

    js_ctx_.bind_function("animate", [this]() {
        auto sel = js_ctx_.get_global_string("__animate_selector");
        auto x_str = js_ctx_.get_global_string("__animate_x");
        auto y_str = js_ctx_.get_global_string("__animate_y");
        if (!sel || !x_str || !y_str) return;
        auto* m = resolve_selector(*sel);
        if (!m) return;
        m->set_position(std::stoi(*x_str), std::stoi(*y_str));
    });
}

control::model* js_animation_bridge::resolve_selector(const std::string& selector) {
    if (selector.empty() || selector[0] != '#') return nullptr;
    return scene_.get_control(selector.substr(1));
}

} // namespace ui::html