/// @file js_animation_bridge.cpp
/// @brief JS 动画桥接器实现

#include <UI/Window/html/js_animation_bridge.h>
#include <UI/Window/control/base.h>
#include <UI/Window/control/model/container.h>
#include <UI/Window/control/model/button.h>
#include <iostream>
#include <cstdlib>
#include <vector>
#include <cmath>

namespace ui::html {

static color parse_hex_color(const std::string& hex) {
    if (hex.empty() || hex[0] != '#') return color::white();
    unsigned int r = 0, g = 0, b = 0;
    std::sscanf(hex.c_str(), "#%02x%02x%02x", &r, &g, &b);
    return color(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
}

/// 递归搜索子控件
static control::control_base* find_child(control::container* c, const std::string& name) {
    if (!c) return nullptr;
    for (auto* child : c->children()) {
        if (child->get_name() == name) return child;
        if (auto* nested = dynamic_cast<control::container*>(child)) {
            if (auto* found = find_child(nested, name)) return found;
        }
    }
    return nullptr;
}

/// 从scene递归搜索控件
static control::control_base* find_control(scene& sc, const std::string& name) {
    std::cerr << "[bridge] find_control: searching for '" << name << "'\n";
    for (auto& model : sc.get_controls()) {
        auto* ctrl = model->get_control();
        if (!ctrl) continue;
        std::cerr << "[bridge]   top-level: '" << ctrl->get_name() << "'\n";
        if (ctrl->get_name() == name) return ctrl;
        if (auto* container = dynamic_cast<control::container*>(ctrl)) {
            for (auto* child : container->children()) {
                std::cerr << "[bridge]     child: '" << child->get_name() << "'\n";
                if (child->get_name() == name) return child;
            }
        }
    }
    std::cerr << "[bridge] find_control: '" << name << "' NOT FOUND\n";
    return nullptr;
}

/// 简单补间动画
struct tween动画 {
    control::control_base* target = nullptr;
    float start_x = 0, start_y = 0;
    float end_x = 0, end_y = 0;
    float duration = 0;
    float elapsed = 0;
    bool finished = false;
};

static std::vector<tween动画> g_tweens;

static void update_tweens(float dt) {
    for (auto& tw : g_tweens) {
        if (tw.finished || !tw.target) continue;
        tw.elapsed += dt;
        float t = (tw.duration > 0) ? (tw.elapsed / tw.duration) : 1.0f;
        if (t >= 1.0f) { t = 1.0f; tw.finished = true; }
        float eased = 1.0f - (1.0f - t) * (1.0f - t); // ease_out
        int x = static_cast<int>(tw.start_x + (tw.end_x - tw.start_x) * eased);
        int y = static_cast<int>(tw.start_y + (tw.end_y - tw.start_y) * eased);
        tw.target->set_position(x, y);
    }
    g_tweens.erase(
        std::remove_if(g_tweens.begin(), g_tweens.end(),
            [](const tween动画& tw) { return tw.finished; }),
        g_tweens.end());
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
        auto* ctrl = resolve_control(*sel);
        if (!ctrl) return;
        if (*prop == "background_color") ctrl->set_background_color(parse_hex_color(*val));
        else if (*prop == "text_color") ctrl->set_text_color(parse_hex_color(*val));
        else if (*prop == "x") ctrl->set_position(std::stoi(*val), ctrl->get_y());
        else if (*prop == "y") ctrl->set_position(ctrl->get_x(), std::stoi(*val));
    });

    js_ctx_.bind_function("animate", [this]() {
        auto sel = js_ctx_.get_global_string("__animate_selector");
        auto x_str = js_ctx_.get_global_string("__animate_x");
        auto y_str = js_ctx_.get_global_string("__animate_y");
        auto dur_str = js_ctx_.get_global_string("__animate_duration");
        if (!sel || !x_str || !y_str) return;
        auto* ctrl = resolve_control(*sel);
        if (!ctrl) return;
        float dur = dur_str ? std::stof(*dur_str) / 1000.0f : 0.5f;
        tween动画 tw;
        tw.target = ctrl;
        tw.start_x = static_cast<float>(ctrl->get_x());
        tw.start_y = static_cast<float>(ctrl->get_y());
        tw.end_x = static_cast<float>(std::stoi(*x_str));
        tw.end_y = static_cast<float>(std::stoi(*y_str));
        tw.duration = dur;
        g_tweens.push_back(tw);
    });

    js_ctx_.bind_function("on_click", [this]() {
        auto sel = js_ctx_.get_global_string("__on_click_selector");
        auto fn = js_ctx_.get_global_string("__on_click_func");
        if (!sel || !fn) return;
        auto* ctrl = resolve_control(*sel);
        if (!ctrl) return;
        auto* btn = dynamic_cast<control::button*>(ctrl);
        if (!btn) return;
        std::string func_name = *fn;
        btn->on_click([this, func_name]() {
            js_ctx_.evaluate_script(func_name + "()");
        });
    });

    js_ctx_.bind_function("update_animations", [this]() {
        auto dt_str = js_ctx_.get_global_string("__anim_dt");
        float dt = dt_str ? std::stof(*dt_str) : (1.0f / 60.0f);
        update_tweens(dt);
    });
}

control::control_base* js_animation_bridge::resolve_control(const std::string& selector) {
    if (selector.empty() || selector[0] != '#') return nullptr;
    return find_control(scene_, selector.substr(1));
}

} // namespace ui::html