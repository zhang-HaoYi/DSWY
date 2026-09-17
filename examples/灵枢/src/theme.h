#pragma once
// ============================================================================
// @file theme.h
// @brief 灵枢 · 主题定义
// ----------------------------------------------------------------------------
// 米色暖调主题（源自设计稿 code.html 的 CSS 变量），注册为 WindowUI 自定义
// 主题「灵枢 Light」，sidebar/tree_view 等原生控件自动应用同一套调色板，
// 实现全局视觉统一。
// ============================================================================

#include "UI/Window/theme.h"

namespace ling_shu::theme {

// ---- 设计稿色板（hex，不含 alpha）----
constexpr std::uint32_t bg           = 0xF6F1E8; // 页面背景
constexpr std::uint32_t bg_alt       = 0xEDE8DE; // 次级背景
constexpr std::uint32_t surface      = 0xFAF8F4; // 面板表面
constexpr std::uint32_t surface_2    = 0xFFFFFF; // 卡片/气泡表面
constexpr std::uint32_t accent       = 0xBF8B5E; // 强调主色
constexpr std::uint32_t accent_light = 0xD4A577; // 强调浅色
constexpr std::uint32_t accent_hover = 0xA87845; // 强调悬停
constexpr std::uint32_t accent_bg    = 0xF3E7DA; // 强调底色（≈rgba(191,139,94,.1)）
constexpr std::uint32_t text         = 0x3A3027; // 主文字
constexpr std::uint32_t text_2       = 0x6B5E4F; // 次文字
constexpr std::uint32_t text_3       = 0x9B8E7E; // 三级文字
constexpr std::uint32_t text_4       = 0xBFB4A3; // 四级文字/占位
constexpr std::uint32_t border_c     = 0xE2DBD0; // 边框
constexpr std::uint32_t border_light = 0xECE6DB; // 浅边框
constexpr std::uint32_t ok_green     = 0x7AB56C; // 在线状态点

// ---- 注册自定义主题（调用一次即可）----
inline void register_ling_shu_theme() {
    ui::theme t;
    t.name  = "灵枢 Light";
    t.brand = ui::theme_brand::fluent;
    t.type  = ui::theme_type::light;

    // 主色 → 强调棕
    t.palette.primary              = ui::color::from_hex(accent);
    t.palette.on_primary           = ui::color::from_hex(0xFFFFFF);
    t.palette.primary_container    = ui::color::from_hex(accent_bg);
    t.palette.on_primary_container = ui::color::from_hex(accent_hover);

    // 次要色
    t.palette.secondary              = ui::color::from_hex(text_2);
    t.palette.on_secondary           = ui::color::from_hex(0xFFFFFF);
    t.palette.secondary_container    = ui::color::from_hex(bg_alt);
    t.palette.on_secondary_container = ui::color::from_hex(text_2);

    // 背景 / 表面
    t.palette.background          = ui::color::from_hex(bg);
    t.palette.on_background       = ui::color::from_hex(text);
    t.palette.surface             = ui::color::from_hex(surface);
    t.palette.on_surface          = ui::color::from_hex(text);
    t.palette.surface_variant     = ui::color::from_hex(bg_alt);
    t.palette.on_surface_variant  = ui::color::from_hex(text_2);

    // 边框
    t.palette.outline         = ui::color::from_hex(border_c);
    t.palette.outline_variant = ui::color::from_hex(border_light);

    // 错误 / 阴影 / 遮罩
    t.palette.error  = ui::color::from_hex(0xB3261E);
    t.palette.on_error = ui::color::from_hex(0xFFFFFF);
    t.palette.shadow = ui::color::from_hex(0x3A302710);
    t.palette.scrim  = ui::color::from_hex(0x3A302780);

    // 圆角对齐设计稿：--radius-sm 6 / --radius 10 / --radius-lg 14
    t.metrics.border_radius_sm = 6;
    t.metrics.border_radius_md = 10;
    t.metrics.border_radius_lg = 14;

    auto& tm = ui::theme_manager::get();
    tm.register_theme("灵枢 Light", t);
    tm.set_active("灵枢 Light");
}

} // namespace ling_shu::theme
