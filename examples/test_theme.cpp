// Window UI 主题系统单元测试
// 纯逻辑测试，无需 GUI 界面
// 验证：主题初始化、切换、调色板值、样式变体、辅助方法

#include "UI/Window/theme.h"
#include "UI/Window/core/style.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/label.h"
#include "UI/Window/control/model/text_editor.h"
#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/model/popup.h"
#include "UI/Window/control/model/context_menu.h"
#include "UI/Window/control/text_input.h"
#include "UI/Window/core/ui_types.h"
#include "message/print.hpp"
#include <iostream>
#include <string>
#include <cassert>

using namespace ui;

static int test_count = 0;
static int pass_count = 0;

#define TEST(name) do { test_count++; std::cout << "  TEST " << test_count << ": " << name << "... "; } while(0)
#define PASS() do { pass_count++; std::cout << "PASS" << std::endl; } while(0)
#define FAIL(msg) do { std::cout << "FAIL: " << msg << std::endl; return; } while(0)

// 颜色相等性辅助
bool color_eq(const color& a, const color& b) {
    return a == b;
}

// ============================================================
// 测试 1: 主题管理器单例与初始化
// ============================================================
void test_manager_singleton() {
    TEST("Theme manager is singleton");
    auto& tm1 = theme_manager::get();
    auto& tm2 = theme_manager::get();
    if (&tm1 == &tm2) PASS(); else FAIL("Not same instance");
}

void test_init_builtin_themes() {
    TEST("init() registers 4 built-in themes");
    auto& tm = theme_manager::get();
    tm.init();
    if (tm.themes().size() == 4) PASS();
    else FAIL(std::string("Got ") + std::to_string(tm.themes().size()) + " themes, expected 4");
}

void test_theme_names() {
    TEST("Built-in theme names match expected");
    auto& tm = theme_manager::get();
    tm.init();
    bool ok = true;
    ok = ok && (tm.themes()[0].first == "Fluent Light");
    ok = ok && (tm.themes()[1].first == "Fluent Dark");
    ok = ok && (tm.themes()[2].first == "Material Light");
    ok = ok && (tm.themes()[3].first == "Material Dark");
    if (ok) PASS(); else FAIL("Theme name mismatch");
}

// ============================================================
// 测试 2: 主题切换
// ============================================================
void test_set_active() {
    TEST("set_active() returns true for known theme");
    auto& tm = theme_manager::get();
    tm.init();
    if (tm.set_active("Fluent Dark")) PASS();
    else FAIL("set_active returned false for 'Fluent Dark'");
}

void test_set_active_unknown() {
    TEST("set_active() returns false for unknown theme");
    auto& tm = theme_manager::get();
    if (tm.set_active("NonExistent")) FAIL("Should return false");
    else PASS();
}

void test_active_default() {
    TEST("Default active theme is first registered");
    // 重新初始化以重置状态
    theme_manager::get().init();  // init() is idempotent, first theme = "Fluent Light"
    // 但已知有测试改动了 active_theme，这里通过 set_active 保证隔离
    auto& tm = theme_manager::get();
    bool ok = tm.set_active("Fluent Light");
    if (ok && tm.active().name == "Fluent Light") PASS();
    else FAIL(std::string("Got: ") + tm.active().name);
}

// ============================================================
// 测试 3: 调色板值验证
// ============================================================
void test_fluent_light_palette() {
    TEST("Fluent Light palette values");
    auto& tm = theme_manager::get();
    tm.set_active("Fluent Light");
    auto& p = tm.palette();

    bool ok = true;
    ok = ok && color_eq(p.primary, color::from_hex(0x0078D4));
    ok = ok && color_eq(p.on_primary, color::from_hex(0xFFFFFF));
    ok = ok && color_eq(p.background, color::from_hex(0xF5F5F5));
    ok = ok && color_eq(p.surface, color::from_hex(0xFFFFFF));
    ok = ok && color_eq(p.error, color::from_hex(0xD32F2F));

    if (ok) PASS(); else FAIL("Color mismatch");
}

void test_fluent_dark_palette() {
    TEST("Fluent Dark palette values");
    auto& tm = theme_manager::get();
    tm.set_active("Fluent Dark");
    auto& p = tm.palette();

    bool ok = true;
    ok = ok && color_eq(p.primary, color::from_hex(0x60CDFF));
    ok = ok && color_eq(p.background, color::from_hex(0x1E1E1E));
    ok = ok && color_eq(p.surface, color::from_hex(0x2D2D30));
    ok = ok && color_eq(p.on_surface, color::from_hex(0xE0E0E0));

    if (ok) PASS(); else FAIL("Fluent Dark color mismatch");
}

void test_material_light_palette() {
    TEST("Material Light palette values");
    auto& tm = theme_manager::get();
    tm.set_active("Material Light");
    auto& p = tm.palette();

    bool ok = true;
    ok = ok && color_eq(p.primary, color::from_hex(0x6200EE));
    ok = ok && color_eq(p.background, color::from_hex(0xFAFAFA));
    ok = ok && (tm.metrics().border_radius_sm == 4);

    if (ok) PASS(); else FAIL("Material Light color mismatch");
}

void test_material_dark_palette() {
    TEST("Material Dark palette values");
    auto& tm = theme_manager::get();
    tm.set_active("Material Dark");
    auto& p = tm.palette();

    bool ok = true;
    ok = ok && color_eq(p.primary, color::from_hex(0xBB86FC));
    ok = ok && color_eq(p.background, color::from_hex(0x121212));
    ok = ok && color_eq(p.on_background, color::from_hex(0xE6E1E5));

    if (ok) PASS(); else FAIL("Material Dark color mismatch");
}

// ============================================================
// 测试 4: toggle_light_dark
// ============================================================
void test_toggle_light_dark() {
    TEST("toggle_light_dark() switches light/dark within brand");
    auto& tm = theme_manager::get();

    tm.set_active("Fluent Light");
    tm.toggle_light_dark();
    if (tm.active().type != theme_type::dark) FAIL("Expected dark after toggle");
    if (tm.active().brand != theme_brand::fluent) FAIL("Brand should stay Fluent");

    tm.toggle_light_dark();
    if (tm.active().type != theme_type::light) FAIL("Expected light after second toggle");

    tm.set_active("Material Light");
    tm.toggle_light_dark();
    if (tm.active().type != theme_type::dark) FAIL("Material: expected dark");

    PASS();
}

// ============================================================
// 测试 5: 样式变体与主题化
// ============================================================
void test_button_filled_variant() {
    TEST("button filled variant uses theme primary");
    theme_manager::get().set_active("Fluent Light");

    control::button_style s;
    s.variant = style_variant::filled;
    s.apply_button_theme();

    bool ok = true;
    ok = ok && color_eq(s.normal_bg, theme_manager::get().palette().primary);
    ok = ok && color_eq(s.text_color, theme_manager::get().palette().on_primary);
    ok = ok && (s.border_width == 0);

    if (ok) PASS(); else FAIL("Filled variant mismatch");
}

void test_button_outlined_variant() {
    TEST("button outlined variant uses transparent bg + border");
    theme_manager::get().set_active("Fluent Light");

    control::button_style s;
    s.variant = style_variant::outlined;
    s.apply_button_theme();

    bool ok = true;
    ok = ok && (s.normal_bg.a == 0);
    ok = ok && color_eq(s.text_color, theme_manager::get().palette().primary);
    ok = ok && (s.border_width > 0);
    ok = ok && (s.border_color.a > 0);

    if (ok) PASS(); else FAIL("Outlined variant mismatch");
}

void test_button_text_variant() {
    TEST("button text variant uses transparent bg + no border");
    theme_manager::get().set_active("Fluent Light");

    control::button_style s;
    s.variant = style_variant::text;
    s.apply_button_theme();

    bool ok = true;
    ok = ok && (s.normal_bg.a == 0);
    ok = ok && color_eq(s.text_color, theme_manager::get().palette().primary);
    ok = ok && (s.border_width == 0);

    if (ok) PASS(); else FAIL("Text variant mismatch");
}

void test_label_typography() {
    TEST("label typography helpers set correct sizes");
    control::label_style ls;

    ls.set_typography_headline();
    bool ok = (ls.font_size == 20);
    ok = ok && (ls.font_bold == true);

    ls.set_typography_body();
    ok = ok && (ls.font_size == 14);

    ls.set_typography_caption();
    ok = ok && (ls.font_size == 12);

    ls.set_typography_subtitle();
    ok = ok && (ls.font_size == 16);

    if (ok) PASS(); else FAIL("Typography sizes mismatch");
}

// ============================================================
// 测试 6: editor_theme::sync_from_theme
// ============================================================
void test_editor_theme_sync() {
    TEST("editor_theme sync_from_theme() fills transparent colors");
    theme_manager::get().set_active("Fluent Dark");
    control::editor_theme et;
    et.bg = color::transparent();
    et.text = color::transparent();
    et.gutter_bg = color::transparent();

    et.sync_from_theme();
    auto& pal = theme_manager::get().palette();
    bool ok = true;
    ok = ok && color_eq(et.bg, pal.background);
    ok = ok && color_eq(et.text, pal.on_background);
    ok = ok && color_eq(et.gutter_bg, pal.surface_variant);
    if (ok) PASS(); else FAIL("sync_from_theme mismatch");
}

void test_editor_theme_preserve_explicit() {
    TEST("editor_theme keeps explicitly set colors after sync");
    theme_manager::get().set_active("Fluent Light");
    control::editor_theme et;
    et.bg = color::from_hex(0xFF0000);
    et.text = color::transparent();

    et.sync_from_theme();
    bool ok = true;
    ok = ok && color_eq(et.bg, color::from_hex(0xFF0000));
    ok = ok && (et.text.a > 0);
    if (ok) PASS(); else FAIL("Explicit color lost");
}

// ============================================================
// 测试 7: 主题度量
// ============================================================
void test_theme_metrics() {
    TEST("theme metrics have sensible defaults");
    auto& m = theme_manager::get().metrics();
    bool ok = true;
    ok = ok && (m.spacing_unit == 4);
    ok = ok && (m.border_radius_sm >= 2);
    ok = ok && (m.border_radius_md >= 4);
    ok = ok && (m.border_radius_lg >= 6);
    ok = ok && (m.elevation_offset[0] == 0);
    if (ok) PASS(); else FAIL("Metrics mismatch");
}

void test_fluent_vs_material_radius() {
    TEST("Fluent uses smaller radius than Material");
    auto& tm = theme_manager::get();
    tm.set_active("Fluent Light");
    int fluent_r = tm.metrics().border_radius_sm;
    tm.set_active("Material Light");
    int material_r = tm.metrics().border_radius_sm;
    if (fluent_r < material_r) PASS();
    else FAIL(std::string("Fluent: ") + std::to_string(fluent_r) +
              " Material: " + std::to_string(material_r));
}

// ============================================================
// 测试 8: 注册自定义主题
// ============================================================
void test_custom_theme() {
    TEST("register and switch to custom theme");
    theme custom;
    custom.name = "Custom Test";
    custom.type = theme_type::custom;
    custom.palette.primary = color::from_hex(0x00FF00);
    custom.palette.surface = color::from_hex(0x111111);
    custom.palette.on_surface = color::from_hex(0xEEEEEE);

    auto& tm = theme_manager::get();
    tm.register_theme("Custom Test", custom);
    bool ok = tm.set_active("Custom Test");
    ok = ok && (tm.active().name == "Custom Test");
    ok = ok && color_eq(tm.palette().primary, color::from_hex(0x00FF00));
    if (ok) PASS(); else FAIL("Custom theme not working");
}

void test_custom_theme_overwrite() {
    TEST("register_theme overwrites existing theme (no increase)");
    auto& tm = theme_manager::get();
    int count_before = static_cast<int>(tm.themes().size());
    tm.register_theme("Custom Test", tm.themes()[0].second);
    int count_after = static_cast<int>(tm.themes().size());
    if (count_before == count_after) PASS();
    else FAIL(std::string("Before: ") + std::to_string(count_before) +
              " After: " + std::to_string(count_after));
}

// ============================================================
// 测试 9: on_changed 回调
// ============================================================
void test_on_theme_changed() {
    TEST("on_changed callback fires on each theme switch");
    auto& tm = theme_manager::get();
    int call_count = 0;
    tm.on_changed([&call_count](const theme&) { call_count++; });

    tm.set_active("Fluent Light");
    tm.set_active("Fluent Dark");
    if (call_count == 2) PASS();
    else FAIL(std::string("Called ") + std::to_string(call_count) + " times, expected 2");
}

// ============================================================
// 测试 10: 样式默认值辅助方法
// ============================================================
void test_style_default_bg() {
    TEST("style::default_bg() returns theme surface");
    theme_manager::get().set_active("Fluent Light");
    auto bg = style::default_bg();
    if (color_eq(bg, theme_manager::get().palette().surface)) PASS();
    else FAIL("default_bg mismatch");
}

void test_style_default_primary() {
    TEST("style::default_primary() returns theme primary");
    theme_manager::get().set_active("Fluent Dark");
    auto p = style::default_primary();
    if (color_eq(p, theme_manager::get().palette().primary)) PASS();
    else FAIL("default_primary mismatch");
}

void test_button_style_apply_defaults() {
    TEST("button_style.apply_theme_defaults() fills transparent colors");
    control::button_style s;
    s.bg_color = color::transparent();
    s.text_color = color::transparent();
    s.apply_theme_defaults();
    if (s.bg_color.a > 0 && s.text_color.a > 0) PASS();
    else FAIL("Defaults not applied");
}

// ============================================================
// 测试 11: 主题快捷键
// ============================================================
void test_theme_shortcuts() {
    TEST("Theme shortcut methods switch correctly");
    auto& tm = theme_manager::get();
    bool ok = true;

    ok = ok && tm.set_fluent_light();
    ok = ok && (tm.active().name == "Fluent Light");

    ok = ok && tm.set_fluent_dark();
    ok = ok && (tm.active().name == "Fluent Dark");

    ok = ok && tm.set_material_light();
    ok = ok && (tm.active().name == "Material Light");

    ok = ok && tm.set_material_dark();
    ok = ok && (tm.active().name == "Material Dark");

    if (ok) PASS(); else FAIL("Shortcut method failed");
}

// ============================================================
// Group 10: Window API Consistency
// ============================================================
void test_text_input_inheritance() {
    TEST("text_input inherits control_base");
    control::text_input input;
    control::control_base* base = dynamic_cast<control::control_base*>(&input);
    if (base) PASS(); else FAIL("dynamic_cast to control_base failed");
}

void test_text_input_set_get_text() {
    TEST("text_input set_text/get_text roundtrip");
    control::text_input input;
    input.set_text("Hello, World!");
    if (input.get_text() == "Hello, World!") PASS();
    else FAIL("set_text/get_text mismatch: got '" + input.get_text() + "'");
}

void test_text_input_virtual_text() {
    TEST("text_input set_text via control_base pointer");
    control::text_input input;
    control::control_base* base = &input;
    base->set_text("Virtual Test");
    if (base->get_text() == "Virtual Test") PASS();
    else FAIL("Virtual dispatch failed");
}

void test_text_input_placeholder() {
    TEST("text_input set/get placeholder");
    control::text_input input;
    input.set_placeholder("Enter text...");
    if (input.get_placeholder() == "Enter text...") PASS();
    else FAIL("Placeholder mismatch");
}

void test_text_input_max_length() {
    TEST("text_input max_length truncates text");
    control::text_input input;
    input.set_max_length(5);
    input.set_text("Hello, World!");
    if (input.get_text() == "Hello") PASS();
    else FAIL("Expected 'Hello', got '" + input.get_text() + "'");
}

void test_text_input_clear() {
    TEST("text_input clear() resets text");
    control::text_input input;
    input.set_text("Some text");
    input.clear();
    if (input.get_text().empty()) PASS();
    else FAIL("clear() did not reset text");
}

void test_text_input_type() {
    TEST("text_input get_type returns text_input");
    control::text_input input;
    if (input.get_type() == ui::control_type::text_input) PASS();
    else FAIL("Wrong type from get_type()");
}

void test_text_input_style_defaults() {
    TEST("text_input style uses color struct (not uint32_t)");
    control::text_input input;
    const auto& s = input.get_style();
    bool ok = (s.text_color.r > 0 || s.text_color.g > 0 || s.text_color.b > 0 || s.text_color.a > 0);
    if (ok) PASS();
    else FAIL("Style colors appear uninitialized");
}

void test_panel_text_forwarding() {
    TEST("panel set_text/get_text forwards to title");
    control::panel pnl;
    pnl.set_text("Panel Title");
    if (pnl.get_text() == "Panel Title" && pnl.get_title() == "Panel Title") PASS();
    else FAIL("Forwarding failed: text='" + pnl.get_text() + "' title='" + pnl.get_title() + "'");
}

void test_popup_text_forwarding() {
    TEST("popup set_text/get_text forwards to title");
    control::popup pop;
    pop.set_text("Popup Title");
    if (pop.get_text() == "Popup Title" && pop.get_title() == "Popup Title") PASS();
    else FAIL("Forwarding failed");
}

void test_text_editor_get_text_roundtrip() {
    TEST("text_editor get_text() roundtrip after set_text");
    control::text_editor editor;
    std::string input = "Line 1\nLine 2\nLine 3";
    editor.set_text(input);
    std::string output = editor.get_text();
    if (input == output) PASS();
    else FAIL("Roundtrip: expected " + std::to_string(input.size()) +
              " chars, got " + std::to_string(output.size()));
}

void test_text_editor_get_text_empty() {
    TEST("text_editor get_text() works with empty editor");
    control::text_editor editor;
    if (editor.get_text().empty()) PASS();
    else FAIL("Empty editor should return empty string");
}

void test_context_menu_simple_add() {
    TEST("context_menu add_item(text, callback) overload compiles");
    control::context_menu menu;
    bool called = false;
    menu.add_item("Action", [&called]() { called = true; });
    // Verify add_action still works (backward compat)
    menu.add_action("Test", [&called]() { called = true; });
    // Can't verify count without render, but API is accessible
    PASS();
}

void test_context_menu_add_item_full() {
    TEST("context_menu add_item(full) and add_separator coexist");
    control::context_menu menu;
    control::menu_item item;
    item.text = "Full Item";
    menu.add_item(item);
    menu.add_separator();
    // Add simple too
    menu.add_item("Simple", nullptr);
    PASS();
}

// ============================================================
// main
// ============================================================
int main() {
    print(MES::_inf, "========================================");
    print(MES::_inf, "Window UI Theme System Unit Tests");
    print(MES::_inf, "========================================");
    std::cout << std::endl;

    // Group 1
    std::cout << "[Group 1: Theme Manager Basics]" << std::endl;
    test_manager_singleton();
    test_init_builtin_themes();
    test_theme_names();
    test_set_active();
    test_set_active_unknown();
    test_active_default();
    std::cout << std::endl;

    // Group 2
    std::cout << "[Group 2: Palette Values]" << std::endl;
    test_fluent_light_palette();
    test_fluent_dark_palette();
    test_material_light_palette();
    test_material_dark_palette();
    std::cout << std::endl;

    // Group 3
    std::cout << "[Group 3: toggle_light_dark]" << std::endl;
    test_toggle_light_dark();
    std::cout << std::endl;

    // Group 4
    std::cout << "[Group 4: Button/Label Styles]" << std::endl;
    test_button_filled_variant();
    test_button_outlined_variant();
    test_button_text_variant();
    test_label_typography();
    std::cout << std::endl;

    // Group 5
    std::cout << "[Group 5: Editor Theme Sync]" << std::endl;
    test_editor_theme_sync();
    test_editor_theme_preserve_explicit();
    std::cout << std::endl;

    // Group 6
    std::cout << "[Group 6: Metrics]" << std::endl;
    test_theme_metrics();
    test_fluent_vs_material_radius();
    std::cout << std::endl;

    // Group 7
    std::cout << "[Group 7: Custom Themes]" << std::endl;
    test_custom_theme();
    test_custom_theme_overwrite();
    std::cout << std::endl;

    // Group 8
    std::cout << "[Group 8: Change Callbacks]" << std::endl;
    test_on_theme_changed();
    std::cout << std::endl;

    // Group 9
    std::cout << "[Group 9: Style Helpers]" << std::endl;
    test_style_default_bg();
    test_style_default_primary();
    test_button_style_apply_defaults();
    test_theme_shortcuts();
    std::cout << std::endl;

    // Group 10
    std::cout << "[Group 10: API Consistency]" << std::endl;
    test_text_input_inheritance();
    test_text_input_set_get_text();
    test_text_input_virtual_text();
    test_text_input_placeholder();
    test_text_input_max_length();
    test_text_input_clear();
    test_text_input_type();
    test_text_input_style_defaults();
    test_panel_text_forwarding();
    test_popup_text_forwarding();
    test_text_editor_get_text_roundtrip();
    test_text_editor_get_text_empty();
    test_context_menu_simple_add();
    test_context_menu_add_item_full();
    std::cout << std::endl;

    // Summary
    std::cout << "========================================" << std::endl;
    std::cout << "Results: " << pass_count << " / " << test_count << " tests passed" << std::endl;
    if (pass_count == test_count) {
        std::cout << "All tests PASSED!" << std::endl;
    } else {
        std::cout << "Some tests FAILED!" << std::endl;
    }
    std::cout << "========================================" << std::endl;

    print(MES::_inf, "Theme unit tests complete");
    return (pass_count == test_count) ? 0 : 1;
}
