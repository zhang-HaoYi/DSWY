#include "ui/window/window_theme.h"

namespace ui {

window_theme window_theme_manager::s_active;

window_theme& window_theme_manager::active() {
    return s_active;
}

void window_theme_manager::set_active(const window_theme& theme) {
    s_active = theme;
}

window_theme window_theme_manager::fluent_dark() {
    window_theme t;
    t.borderless = true;
    t.border_color = color::from_hex(0x444444);
    t.shadow_enabled = true;
    t.shadow_radius = 8;
    t.shadow_color = color(0, 0, 0, 60);
    t.opacity = 1.0f;

    t.titlebar.enabled = true;
    t.titlebar.height = 32;
    t.titlebar.background = color::from_hex(0x2D1B4E);
    t.titlebar.text_color = color::from_hex(0xE8E0F0);
    t.titlebar.hover_color = color::from_hex(0x3D2860);
    t.titlebar.pressed_color = color::from_hex(0x4A3270);
    t.titlebar.close_hover = color::from_hex(0xE81123);
    t.titlebar.close_pressed = color::from_hex(0xC42B1C);
    t.titlebar.close_text = color::from_hex(0xE8E0F0);
    t.titlebar.button_width = 46;
    t.titlebar.draggable = true;
    t.titlebar.double_click_maximize = true;
    t.titlebar.show_icon = true;

    return t;
}

window_theme window_theme_manager::fluent_light() {
    auto t = fluent_dark();
    t.border_color = color::from_hex(0xB0C4DE);
    t.shadow_color = color(0, 0, 0, 30);
    t.titlebar.background = color::from_hex(0x2B88D8);
    t.titlebar.text_color = color::from_hex(0xFFFFFF);
    t.titlebar.hover_color = color::from_hex(0x3A96E8);
    t.titlebar.pressed_color = color::from_hex(0x1E78C0);
    t.titlebar.close_hover = color::from_hex(0xE81123);
    t.titlebar.close_pressed = color::from_hex(0xC42B1C);
    t.titlebar.close_text = color::from_hex(0xFFFFFF);
    return t;
}

window_theme window_theme_manager::material_dark() {
    auto t = fluent_dark();
    t.titlebar.background = color::from_hex(0x1F1F1F);
    t.titlebar.height = 40;
    t.shadow_radius = 12;
    return t;
}

window_theme window_theme_manager::material_light() {
    auto t = fluent_light();
    t.titlebar.height = 40;
    t.shadow_radius = 12;
    return t;
}

} // namespace ui