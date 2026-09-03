/**
 * @file test_theme_tokens.cpp
 * @brief 声明式主题令牌（theme tokens）解析与失效订阅测试（S0 阶段）
 *
 * 测试场景：
 * 1. 令牌名 → 正确颜色值（对照 4 个内置主题激活后的 palette）
 * 2. 未知令牌 → 未命中标志 + 透明色
 * 3. 主题切换（set_fluent_dark 等）后订阅回调被触发、解析结果随之更新
 * 4. 令牌名 ↔ 枚举互转、token_names 常量一致
 *
 * 使用 debug::test 框架，纯逻辑验证，无需图形窗口。
 */

#include <debug/test.hpp>

#include "UI/declarative/theme_tokens.h"
#include "UI/Window/theme.h"

using namespace ui;
using namespace ui::declarative;

// ============================================================
// 辅助：由枚举读取 palette 中对应字段（用于断言对照）
// ============================================================
static color palette_field_of(const theme_palette& p, theme_token t) {
    switch (t) {
        case theme_token::primary:                return p.primary;
        case theme_token::on_primary:             return p.on_primary;
        case theme_token::primary_container:      return p.primary_container;
        case theme_token::on_primary_container:   return p.on_primary_container;
        case theme_token::secondary:              return p.secondary;
        case theme_token::on_secondary:           return p.on_secondary;
        case theme_token::secondary_container:    return p.secondary_container;
        case theme_token::on_secondary_container: return p.on_secondary_container;
        case theme_token::background:             return p.background;
        case theme_token::on_background:          return p.on_background;
        case theme_token::surface:                return p.surface;
        case theme_token::on_surface:             return p.on_surface;
        case theme_token::surface_variant:        return p.surface_variant;
        case theme_token::on_surface_variant:     return p.on_surface_variant;
        case theme_token::outline:                return p.outline;
        case theme_token::outline_variant:        return p.outline_variant;
        case theme_token::error:                  return p.error;
        case theme_token::on_error:               return p.on_error;
        case theme_token::shadow:                 return p.shadow;
        case theme_token::scrim:                  return p.scrim;
        default:                                  return color::transparent();
    }
}

// 验证当前激活主题下，全部令牌解析结果与 palette 一一对应
static void verify_all_tokens(const std::string& theme_name) {
    auto& tm = theme_manager::get();
    tm.init();
    bool activated = tm.set_active(theme_name);
    DEBUG_EXPECT_TRUE(activated);

    const auto& pal = tm.palette();
    // 覆盖全部 theme_token 枚举，逐一核对字符串/枚举两条解析路径
    for (int i = 0; i <= static_cast<int>(theme_token::scrim); ++i) {
        const auto tk = static_cast<theme_token>(i);
        const color expect = palette_field_of(pal, tk);

        // 通过枚举解析
        const auto res_enum = resolve(tk);
        DEBUG_EXPECT_TRUE(res_enum.hit);
        DEBUG_EXPECT_TRUE(res_enum.value == expect);

        // 通过字符串名解析（应先能转为枚举）
        const auto res_str = resolve(token_name(tk));
        DEBUG_EXPECT_TRUE(res_str.hit);
        DEBUG_EXPECT_TRUE(res_str.value == expect);

        // 便捷接口应返回同样的颜色
        DEBUG_EXPECT_TRUE(resolve_or_transparent(token_name(tk)) == expect);
    }
}

// ============================================================
// 测试 1: 各内置主题下令牌解析与 palette 对齐
// ============================================================
DEBUG_TEST(theme_tokens, match_palette_fluent_light) {
    verify_all_tokens("Fluent Light");
}
DEBUG_TEST(theme_tokens, match_palette_fluent_dark) {
    verify_all_tokens("Fluent Dark");
}
DEBUG_TEST(theme_tokens, match_palette_material_light) {
    verify_all_tokens("Material Light");
}
DEBUG_TEST(theme_tokens, match_palette_material_dark) {
    verify_all_tokens("Material Dark");
}

// ============================================================
// 测试 2: 未知令牌 → 未命中标志 + 透明色
// ============================================================
DEBUG_TEST(theme_tokens, unknown_token_returns_miss) {
    const auto res = resolve("no_such_token");
    DEBUG_EXPECT_FALSE(res.hit);
    DEBUG_EXPECT_TRUE(res.value == color::transparent());

    // 便捷接口同样回退为透明色
    DEBUG_EXPECT_TRUE(resolve_or_transparent("no_such_token") == color::transparent());

    // 字符串无法转为枚举
    DEBUG_EXPECT_FALSE(token_from_name("no_such_token").has_value());
}

// ============================================================
// 测试 3: 主题切换触发订阅回调，解析结果随之更新
// ============================================================
DEBUG_TEST(theme_tokens, theme_switch_updates_resolution) {
    auto& tm = theme_manager::get();
    tm.init();
    tm.set_fluent_light();

    // 浅色主题下主色解析应为 Fluent Light 主色
    auto light_primary = resolve("primary");
    DEBUG_EXPECT_TRUE(light_primary.hit);
    DEBUG_EXPECT_TRUE(light_primary.value == tm.palette().primary);

    // 订阅主题切换监听器
    int callback_count = 0;
    uint64_t id = add_theme_listener([&](const theme&) {
        callback_count++;
    });
    DEBUG_EXPECT_NE(id, 0u);

    // 切换为暗色主题，回调应触发一次
    tm.set_fluent_dark();
    DEBUG_EXPECT_EQ(callback_count, 1);

    // 解析结果应更新为暗色主题主色
    auto dark_primary = resolve("primary");
    DEBUG_EXPECT_TRUE(dark_primary.hit);
    DEBUG_EXPECT_TRUE(dark_primary.value == tm.palette().primary);
    DEBUG_EXPECT_TRUE(dark_primary.value != light_primary.value);

    // 再次切换，回调再次触发，结果继续变化
    tm.set_material_light();
    DEBUG_EXPECT_EQ(callback_count, 2);
    auto mat_light_primary = resolve("primary");
    DEBUG_EXPECT_TRUE(mat_light_primary.value == tm.palette().primary);

    // 退订后切换不应再触发回调
    bool removed = remove_theme_listener(id);
    DEBUG_EXPECT_TRUE(removed);
    tm.set_material_dark();
    DEBUG_EXPECT_EQ(callback_count, 2);

    // 重复退订应返回 false
    DEBUG_EXPECT_FALSE(remove_theme_listener(id));
}

// ============================================================
// 测试 4: 令牌名 ↔ 枚举互转与 token_names 常量一致
// ============================================================
DEBUG_TEST(theme_tokens, name_enum_roundtrip) {
    // token_from_name 能识别所有 token_names 常量
    DEBUG_EXPECT_TRUE(token_from_name(token_names::primary) == theme_token::primary);
    DEBUG_EXPECT_TRUE(token_from_name(token_names::surface) == theme_token::surface);
    DEBUG_EXPECT_TRUE(token_from_name(token_names::scrim) == theme_token::scrim);

    // 枚举 → 字符串 → 枚举 应回到原枚举
    for (int i = 0; i <= static_cast<int>(theme_token::scrim); ++i) {
        const auto tk = static_cast<theme_token>(i);
        const auto back = token_from_name(token_name(tk));
        DEBUG_EXPECT_TRUE(back.has_value());
        DEBUG_EXPECT_TRUE(back.value() == tk);
    }
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}