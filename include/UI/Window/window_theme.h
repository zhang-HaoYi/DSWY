#pragma once

#include "core/ui_types.h"
#include <string>

namespace ui {

/**
 * @brief 自绘标题栏主题数据
 *
 * 与 window_theme 分离定义，避免 MSVC 中嵌套类型与同名成员变量的歧义。
 */
struct window_titlebar_theme {
    bool enabled = false;
    int height = 32;

    // 背景
    color background = color::from_hex(0x3366CC);
    color text_color = color::from_hex(0xFFFFFF);

    // 按钮状态色
    color hover_color = color::from_hex(0x3D3D3D);
    color pressed_color = color::from_hex(0x4D4D4D);

    // 关闭按钮（Win 风格红）
    color close_hover = color::from_hex(0xE81123);
    color close_pressed = color::from_hex(0xC42B1C);
    color close_text = color::from_hex(0xFFFFFF);

    // 尺寸
    int button_width = 46;
    int icon_size = 16;

    // 交互
    bool show_icon = true;
    bool draggable = true;
    bool double_click_maximize = true;
};

/**
 * @brief 窗口壳主题结构体
 *
 * 控制窗口边框、阴影、透明度和自绘标题栏的外观。
 * 与 theme_manager 互补：theme_manager 管控件，window_theme 管窗口壳。
 */
struct window_theme {
    // === 边框 ===
    bool borderless = false;
    color border_color = color::from_hex(0x444444);
    int border_width = 1;

    // === 阴影 ===
    bool shadow_enabled = true;
    int shadow_radius = 8;
    color shadow_color = color(0, 0, 0, 60);

    // === 透明度 ===
    float opacity = 1.0f;

    // === 自绘标题栏 ===
    window_titlebar_theme titlebar;

    // === 动画 ===
    float fade_in_duration = 0.15f;
    float fade_out_duration = 0.1f;
};

/**
 * @brief 窗口主题管理器
 *
 * 管理当前活动的窗口壳主题，提供内置主题工厂方法。
 */
struct window_theme_manager {
    static window_theme& active();
    static void set_active(const window_theme& theme);

    // 内置窗口主题工厂
    static window_theme fluent_dark();
    static window_theme fluent_light();
    static window_theme material_dark();
    static window_theme material_light();

private:
    static window_theme s_active;
};

} // namespace ui