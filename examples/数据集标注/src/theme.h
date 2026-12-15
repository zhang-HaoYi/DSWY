#pragma once
// ============================================================================
// @file theme.h
// @brief 数据集标注 · 暗色主题
// ----------------------------------------------------------------------------
// 注册 WindowUI 自定义主题「标注工作台 Dark」，原生控件统一暗色视觉。
// 配色为通用暗色 + 青色强调，不含任何参考产品的标识元素。
// ============================================================================

#include "UI/Window/theme.h"

namespace ui_anno::theme {

// ---- 色板（hex，不含 alpha）----
constexpr std::uint32_t bg          = 0x1E1F22; // 页面背景
constexpr std::uint32_t bg_alt      = 0x232528; // 画布 / 次级背景
constexpr std::uint32_t surface     = 0x2A2C30; // 面板表面
constexpr std::uint32_t surface_2   = 0x33363B; // 卡片 / 输入框表面
constexpr std::uint32_t accent      = 0x0FC5B4; // 强调主色（青）
constexpr std::uint32_t accent_light= 0x2ADBC9; // 强调浅色
constexpr std::uint32_t accent_dark = 0x0A9E91; // 强调深色
constexpr std::uint32_t accent_bg   = 0x123B39; // 强调底色
constexpr std::uint32_t text        = 0xE8EAED; // 主文字
constexpr std::uint32_t text_2      = 0xB4B9C0; // 次文字
constexpr std::uint32_t text_3      = 0x8A8F98; // 三级文字 / 占位
constexpr std::uint32_t border_c    = 0x3C4046; // 边框
constexpr std::uint32_t border_light= 0x474C53; // 浅边框
constexpr std::uint32_t danger      = 0xE5534B; // 危险 / 删除
constexpr std::uint32_t ok_green    = 0x57AB5A; // 已标注

inline void register_theme() {
    ui::theme t;
    t.name  = "标注工作台 Dark";
    t.brand = ui::theme_brand::fluent;
    t.type  = ui::theme_type::dark;

    t.palette.primary              = ui::color::from_hex(accent);
    t.palette.on_primary           = ui::color::from_hex(0x062B28);
    t.palette.primary_container    = ui::color::from_hex(accent_bg);
    t.palette.on_primary_container = ui::color::from_hex(accent_light);

    t.palette.secondary              = ui::color::from_hex(surface_2);
    t.palette.on_secondary           = ui::color::from_hex(text);
    t.palette.secondary_container    = ui::color::from_hex(surface_2);
    t.palette.on_secondary_container = ui::color::from_hex(text);

    t.palette.background          = ui::color::from_hex(bg);
    t.palette.on_background       = ui::color::from_hex(text);
    t.palette.surface             = ui::color::from_hex(surface);
    t.palette.on_surface          = ui::color::from_hex(text);
    t.palette.surface_variant     = ui::color::from_hex(surface_2);
    t.palette.on_surface_variant  = ui::color::from_hex(text_2);

    t.palette.outline         = ui::color::from_hex(border_c);
    t.palette.outline_variant = ui::color::from_hex(border_light);

    t.palette.error   = ui::color::from_hex(danger);
    t.palette.on_error = ui::color::from_hex(0xFFFFFF);
    t.palette.shadow = ui::color::from_hex(0x00000040);
    t.palette.scrim  = ui::color::from_hex(0x000000A0);

    t.metrics.border_radius_sm = 4;
    t.metrics.border_radius_md = 6;
    t.metrics.border_radius_lg = 10;

    auto& tm = ui::theme_manager::get();
    tm.register_theme("标注工作台 Dark", t);
    tm.set_active("标注工作台 Dark");
}

} // namespace ui_anno::theme
