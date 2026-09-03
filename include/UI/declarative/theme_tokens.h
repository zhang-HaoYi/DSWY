#pragma once

// ============================================================================
// 主题令牌（theme tokens）—— WindowUI 声明式重构 S0 阶段
// ----------------------------------------------------------------------------
// 本文件提供设计令牌的「字符串 ↔ 枚举 ↔ 颜色」解析支撑，供声明式层使用。
// 令牌名与 ui::theme_palette 的字段一一对应，解析结果读取当前
// ui::theme_manager::palette() 中的实际颜色值。
//
// 设计约定：
//   * 命名空间 ui::declarative，仅面向声明式层，不与现有 ui::ui_control 控件库冲突。
//   * 解析为纯 const 函数（不修改任何全局可变状态，仅在「无并发主题切换」时
//     才可安全地在后台线程调用，为后续 S3 异步无阻塞链路预埋接口；若在后台线程
//     并发调用（如 S3 后台解析）+ 主线程同时 set_active 切换主题，会产生数据竞争）。
//   * 未命中的令牌返回 hit=false 且 value=color::transparent()，
//     与现有控件「bg.a > 0 表示已填充」的惯例保持一致。
// ============================================================================

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "../Window/theme.h"   // ui::theme_manager / ui::theme_palette / ui::color

namespace ui {
namespace declarative {

    // ========================================================================
    // 设计令牌枚举 —— 与 theme_palette 全部字段对齐
    // ========================================================================
    enum class theme_token {
        primary,
        on_primary,
        primary_container,
        on_primary_container,

        secondary,
        on_secondary,
        secondary_container,
        on_secondary_container,

        background,
        on_background,
        surface,
        on_surface,
        surface_variant,
        on_surface_variant,

        outline,
        outline_variant,

        error,
        on_error,

        shadow,
        scrim
    };

    // 便捷令牌字符串常量（可作为声明式 <Property> 的属性键名）
    namespace token_names {
        inline constexpr char primary[]                = "primary";
        inline constexpr char on_primary[]             = "on_primary";
        inline constexpr char primary_container[]      = "primary_container";
        inline constexpr char on_primary_container[]   = "on_primary_container";

        inline constexpr char secondary[]              = "secondary";
        inline constexpr char on_secondary[]           = "on_secondary";
        inline constexpr char secondary_container[]    = "secondary_container";
        inline constexpr char on_secondary_container[] = "on_secondary_container";

        inline constexpr char background[]             = "background";
        inline constexpr char on_background[]          = "on_background";
        inline constexpr char surface[]                = "surface";
        inline constexpr char on_surface[]             = "on_surface";
        inline constexpr char surface_variant[]        = "surface_variant";
        inline constexpr char on_surface_variant[]     = "on_surface_variant";

        inline constexpr char outline[]                = "outline";
        inline constexpr char outline_variant[]        = "outline_variant";

        inline constexpr char error[]                  = "error";
        inline constexpr char on_error[]               = "on_error";

        inline constexpr char shadow[]                 = "shadow";
        inline constexpr char scrim[]                  = "scrim";
    }

    // 将令牌枚举转为字符串名（snake_case）；越界返回 "unknown"
    const char* token_name(theme_token t);

    // 将字符串令牌名解析为令牌枚举；无法识别时返回 std::nullopt
    std::optional<theme_token> token_from_name(const std::string& name);

    // ========================================================================
    // 解析结果
    // ========================================================================
    struct token_resolve {
        ui::color value{};   // 解析得到的颜色；未命中时为 transparent
        bool hit = false;    // 是否命中（令牌存在且可由当前 palette 解析）

        explicit operator bool() const { return hit; }
    };

    // 把令牌名（字符串）解析为当前主题 palette 对应的颜色。
    // 未知令牌 → value=transparent, hit=false，并记录日志（MES::_war）。
    token_resolve resolve(const std::string& token);

    // 按枚举令牌解析；越界/未命名令牌返回 hit=false 且 value=transparent
    token_resolve resolve(theme_token t);

    // 便捷接口：始终返回可用颜色；未命中时返回透明色
    ui::color resolve_or_transparent(const std::string& token);

    // ========================================================================
    // 主题切换失效订阅
    // ------------------------------------------------------------------------
    // 封装 ui::theme_manager 的 on_changed 回调：维护一组监听器，
    // 主题切换（palette 已为最新）时逐一通知，供后续 S1+ 声明式树
    // 及最终无阻塞链路在回调中「重新解析」或「标记 need refresh」使用。
    // ========================================================================
    using theme_change_listener = std::function<void(const ui::theme&)>;

    // 注册监听器，返回订阅 id（用于 remove_theme_listener 退订）
    uint64_t add_theme_listener(theme_change_listener cb);

    // 按订阅 id 退订；成功返回 true，id 不存在返回 false
    bool remove_theme_listener(uint64_t id);

} // namespace declarative
} // namespace ui