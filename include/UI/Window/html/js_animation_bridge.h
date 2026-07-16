#pragma once

#include <parser/html/js_bridge.h>
#include <UI/Window/scene.h>
#include <string>
#include <memory>

namespace ui::control { class control_base; }

namespace ui::html {

class js_animation_bridge {
public:
    js_animation_bridge(scene& scn, parser::html::js_context& js_ctx);
    ~js_animation_bridge();

    void register_animation_api();

private:
    control::control_base* resolve_control(const std::string& selector);

    scene& scene_;
    parser::html::js_context& js_ctx_;
};

} // namespace ui::html