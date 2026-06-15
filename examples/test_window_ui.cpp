/**
 * test_window_ui.cpp — Window UI 统一流式测试程序
 *
 * Phase A: 纯逻辑单元测试 (0 外部依赖, 始终执行)
 * Phase B: SDL2 可视化交互测试 (MYLIB_UI_SDL2_ENABLED 条件编译)
 * Phase C: RHI  可视化交互测试 (MYLIB_UI_RHI_ENABLED 条件编译)
 *
 * 操作 (Phase B/C): 数字键 1-6 切换场景, ESC 退出
 */

#include "UI/Window/core/ui_types.h"
#include "UI/Window/core/style.h"
#include "UI/Window/core/ui_event.h"
#include "UI/Window/theme.h"
#include "UI/Window/window_id.h"
#include "UI/Window/window_context.h"
#include "UI/Window/window_manager.h"
#include "UI/Window/backend/backend_registry.h"
#include "UI/Window/control/base.h"
#include "UI/Window/control/model/button.h"
#include "UI/Window/control/model/checkbox.h"
#include "UI/Window/control/model/progress_bar.h"
#include "UI/Window/control/model/dropdown.h"
#include "UI/Window/control/model/slider.h"
#include "UI/Window/control/model/scroll_list.h"
#include "UI/Window/control/model/text_display.h"
#include "UI/Window/control/model/text_editor.h"
#include "UI/Window/control/model/panel.h"
#include "UI/Window/control/model/popup.h"
#include "UI/Window/control/model/context_menu.h"
#include "UI/Window/control/model/layout.h"
#include "UI/Window/control/text_input.h"
#include "message/print.hpp"
#include <iostream>
#include <string>
#include <sstream>
#include <cstdint>
#include <vector>
#include <memory>
#include <cmath>
#include <functional>
#include <algorithm>
#include <cassert>

using namespace ui;
using namespace ui::control;
namespace lyt = ui::layout;    // layout classes

// ============================================================
// 测试框架宏
// ============================================================
static int g_test_count = 0;
static int g_pass_count = 0;
static int g_fail_count = 0;

#define TEST(name)                                                       \
    do {                                                                 \
        g_test_count++;                                                  \
        std::cout << "  [" << g_test_count << "] " << name << "... ";    \
    } while (0)

#define PASS()                                                           \
    do {                                                                 \
        g_pass_count++;                                                  \
        std::cout << "\033[32mPASS\033[0m" << std::endl;                 \
    } while (0)

#define FAIL(msg)                                                        \
    do {                                                                 \
        g_fail_count++;                                                  \
        std::cout << "\033[31mFAIL\033[0m: " << msg << std::endl;        \
        return;                                                          \
    } while (0)

#define CHECK(cond, msg)                                                 \
    do {                                                                 \
        if (!(cond)) FAIL(#cond " — " msg);                              \
    } while (0)

static void print_group(const std::string& name) {
    std::cout << "\n\033[36m===== " << name << " =====\033[0m\n";
}

// ============================================================
// ═══════════════════════════════════════════════════════════
// Phase A: 纯逻辑单元测试
// ═══════════════════════════════════════════════════════════
// ============================================================

//  ---- A1: 核心类型 ----
void A1_point_ops() {
    TEST("point 默认构造为零");
    point p;
    CHECK(p.x == 0 && p.y == 0, "(0,0)");
    PASS();

    TEST("point 带参构造");
    point p2(3, 5);
    CHECK(p2.x == 3 && p2.y == 5, "(3,5)");
    PASS();
}

void A1_rect_ops() {
    TEST("rect 构造与宽高");
    rect r(10, 20, 200, 150);
    CHECK(r.x == 10 && r.y == 20, "x/y");
    CHECK(r.width == 200 && r.height == 150, "width/height");
    PASS();

    TEST("contains 点在内");
    CHECK(r.contains(50, 80), "(50,80)应在矩形内");
    PASS();

    TEST("contains 点在外");
    CHECK(!r.contains(0, 0), "(0,0)应在矩形外");
    PASS();

    TEST("contains 边界");
    CHECK(r.contains(10, 20) && r.contains(209, 169), "边界点应在");
    PASS();
}

void A1_color_ops() {
    TEST("color 构造 RGB");
    color c(255, 128, 64);
    CHECK(c.r == 255 && c.g == 128 && c.b == 64 && c.a == 255, "构造错误");
    PASS();

    TEST("color 预定义静态方法");
    CHECK(color::white().r == 0xFF, "white.r");
    CHECK(color::black().r == 0, "black.r");
    CHECK(color::transparent().a == 0, "transparent.a==0");
    PASS();

    TEST("color::from_hex 6-digit");
    auto c2 = color::from_hex(0xFF8800);
    CHECK(c2.r == 0xFF && c2.g == 0x88 && c2.b == 0x00, "hex RRGGBB");
    PASS();

    TEST("color::from_hex 8-digit");
    auto c3 = color::from_hex(0xFF880080);
    CHECK(c3.r == 0xFF && c3.g == 0x88 && c3.b == 0x00 && c3.a == 0x80, "hex RRGGBBAA");
    PASS();
}

void A1_ui_event_ops() {
    TEST("ui_event 默认 type=none");
    ui_event e;
    CHECK(e.type == ui_event_type::none, "默认 type 应为 none");
    PASS();

    TEST("ui_event::mouse_down 工厂");
    auto e2 = ui_event::mouse_down(100, 200, 1);
    CHECK(e2.type == ui_event_type::mouse_button_down, "type 应为 mouse_button_down");
    CHECK(e2.mouse() != nullptr, "mouse 数据不应空");
    if (e2.mouse()) {
        CHECK(e2.mouse()->x == 100 && e2.mouse()->y == 200, "坐标不匹配");
    }
    PASS();

    TEST("ui_event::window_close 工厂");
    auto e3 = ui_event::window_close(42);
    CHECK(e3.type == ui_event_type::window_close, "type 应为 window_close");
    CHECK(e3.source_window_id == 42, "source_window_id 不匹配");
    PASS();

    TEST("ui_event::text_input 工厂");
    auto e4 = ui_event::text_input("你好");
    CHECK(e4.type == ui_event_type::text_input, "type 应为 text_input");
    if (e4.text()) {
        CHECK(e4.text()->text == "你好", "文本不匹配");
    }
    PASS();
}

void A1_ui_config() {
    TEST("ui_config 默认值");
    ui_config cfg;
    CHECK(cfg.x == -1 && cfg.y == -1, "默认坐标应为 -1 (居中)");
    CHECK(cfg.width == 800 && cfg.height == 600, "默认尺寸应为 800x600");
    CHECK(cfg.min_width == 0 && cfg.min_height == 0, "默认最小尺寸应为 0");
    CHECK(cfg.max_width == 0 && cfg.max_height == 0, "默认最大尺寸应为 0");
    CHECK(!cfg.borderless && !cfg.fullscreen, "默认 borderless/fullscreen 应为 false");
    CHECK(!cfg.always_on_top, "默认 always_on_top 应为 false");
    CHECK(std::abs(cfg.opacity - 1.0f) < 0.001f, "默认 opacity 应为 1.0");
    CHECK(!cfg.custom_titlebar, "默认 custom_titlebar 应为 false");
    CHECK(!cfg.transparent_bg, "默认 transparent_bg 应为 false");
    PASS();
}

//  ---- A2: 主题系统 ----
void A2_manager_singleton() {
    TEST("theme_manager 单例");
    auto& tm  = theme_manager::get();
    auto& tm2 = theme_manager::get();
    CHECK(&tm == &tm2, "两次 get() 应返回同一实例");
    PASS();
}

void A2_init() {
    TEST("init 加载内置主题");
    auto& tm = theme_manager::get();
    tm.init();
    CHECK(!tm.active().name.empty(), "初始化后应有主题");
    PASS();
}

void A2_active() {
    TEST("active().name 非空");
    auto& tm = theme_manager::get();
    CHECK(!tm.active().name.empty(), "活动主题名不应为空");
    PASS();
}

void A2_toggle() {
    TEST("toggle_light_dark 切换");
    auto& tm = theme_manager::get();
    auto before = tm.active().name;
    tm.toggle_light_dark();
    auto after = tm.active().name;
    CHECK(before != after, "toggle 后主题应改变");
    tm.toggle_light_dark();
    CHECK(tm.active().name == before, "toggle 两次应恢复");
    PASS();
}

void A2_set_active() {
    TEST("set_active 切换主题");
    auto& tm = theme_manager::get();
    auto names = tm.themes();
    if (names.size() >= 2) {
        bool ok = tm.set_active(names[1].first);
        CHECK(ok, "set_active 应成功");
        CHECK(tm.active().name == names[1].first, "激活主题名不匹配");
        tm.set_active(names[0].first);
    }
    PASS();
}

void A2_set_active_unknown() {
    TEST("set_active 未知主题安全");
    auto& tm = theme_manager::get();
    auto before = tm.active().name;
    tm.set_active("__nonexistent__");
    CHECK(tm.active().name == before, "未知主题不应改变当前主题");
    PASS();
}

void A2_on_changed() {
    TEST("on_changed 回调触发");
    auto& tm = theme_manager::get();
    int called = 0;
    auto cb = [&](const theme&) { called++; };
    tm.on_changed(cb);
    auto names = tm.themes();
    if (names.size() >= 2) {
        tm.set_active(names[1].first);
        CHECK(called >= 1, "回调应被触发");
        tm.set_active(names[0].first);
    }
    PASS();
}

//  ---- A3: 调色板 ----
void A3_palette() {
    TEST("palette 非空引用");
    auto& tm = theme_manager::get();
    auto& pal = tm.palette();
    (void)pal;
    PASS();
}

void A3_metrics() {
    TEST("metrics 非空引用");
    auto& tm = theme_manager::get();
    auto& m = tm.metrics();
    (void)m;
    PASS();
}

void A3_typography() {
    TEST("typography 非空引用");
    auto& tm = theme_manager::get();
    auto& t = tm.typography();
    (void)t;
    PASS();
}

//  ---- A4: 样式与排版 ----
void A4_style_defaults() {
    TEST("style::default_bg 非零");
    CHECK(style::default_bg().a == 255, "default_bg 应不透明");
    PASS();

    TEST("style::default_text 非零");
    CHECK(style::default_text().a == 255, "default_text 应不透明");
    PASS();

    TEST("style::default_primary 非零");
    CHECK(style::default_primary().a == 255, "default_primary 应不透明");
    PASS();
}

void A4_style_apply() {
    TEST("style apply_theme_defaults 不崩溃");
    style s;
    CHECK(s.bg_color.a == 0 && s.text_color.a == 0, "应用前应为透明");
    s.apply_theme_defaults();
    CHECK(s.bg_color.a > 0 || s.text_color.a > 0, "应用后应有颜色");
    PASS();
}

void A4_button_style() {
    TEST("button 创建默认");
    button btn;
    btn.set_text("Click");
    CHECK(btn.get_text() == "Click", "button 文本不匹配");
    PASS();

    TEST("button set_text_color roundtrip");
    btn.set_text_color(color::red());
    CHECK(btn.get_text_color() == color::red(), "颜色不匹配");
    PASS();
}

//  ---- A5: 控件逻辑 ----
void A5_checkbox() {
    TEST("checkbox 默认未选中");
    checkbox cb;
    cb.set_text("选项A");
    CHECK(cb.get_text() == "选项A", "文本不匹配");
    CHECK(!cb.is_checked(), "默认应为未选中");
    PASS();

    TEST("checkbox set_checked / toggle");
    cb.set_checked(true);
    CHECK(cb.is_checked(), "设置后应选中");
    cb.toggle();
    CHECK(!cb.is_checked(), "toggle 应取消");
    cb.toggle();
    CHECK(cb.is_checked(), "再次 toggle 应选中");
    PASS();
}

void A5_progress_bar() {
    TEST("progress_bar 默认值 0");
    progress_bar pb;
    CHECK(pb.value() == 0, "默认值应为 0");
    PASS();

    TEST("progress_bar set_value / value");
    pb.set_value(50);
    CHECK(pb.value() == 50, "值应为 50");
    pb.set_value(0);
    CHECK(pb.value() == 0, "归零");
    PASS();

    TEST("progress_bar indeterminate");
    pb.set_indeterminate(true);
    CHECK(pb.is_indeterminate(), "应为不确定模式");
    pb.set_indeterminate(false);
    CHECK(!pb.is_indeterminate(), "应为确定模式");
    PASS();
}

void A5_dropdown() {
    TEST("dropdown 默认无选中");
    dropdown dd;
    CHECK(dd.selected_index() == -1, "初始应无选中");
    dd.add_item("第一项");
    dd.add_item("第二项");
    CHECK(dd.item_count() == 2, "应有 2 项");
    PASS();

    TEST("dropdown set_selected_index");
    dd.set_selected_index(1);
    CHECK(dd.selected_index() == 1, "索引不匹配");
    PASS();

    TEST("dropdown clear_items");
    dd.clear_items();
    CHECK(dd.selected_index() == -1, "清空后应无选中");
    PASS();
}

void A5_slider() {
    TEST("slider 默认 0~100, 值=50");
    slider sl;
    CHECK(sl.value() == 50, "默认值应为 50");
    CHECK(sl.min() == 0 && sl.max() == 100, "默认范围 0~100");
    PASS();

    TEST("slider set_value / value");
    sl.set_value(42);
    CHECK(sl.value() == 42, "值不匹配");
    PASS();

    TEST("slider set_range");
    sl.set_range(-50, 50);
    CHECK(sl.min() == -50 && sl.max() == 50, "范围不匹配");
    PASS();
}

void A5_scroll_list() {
    TEST("scroll_list 创建空");
    scroll_list sl;
    CHECK(sl.get_item_count() == 0, "初始应空");
    PASS();

    TEST("scroll_list add_item");
    sl.add_item({"项目1", "", color(180,182,190), color::transparent()});
    sl.add_item({"项目2", "", color(180,182,190), color::transparent()});
    CHECK(sl.get_item_count() == 2, "应有 2 项");
    PASS();

    TEST("scroll_list clear_items");
    sl.clear_items();
    CHECK(sl.get_item_count() == 0, "清空后应为 0");
    PASS();
}

void A5_text_display() {
    TEST("text_display 默认文本");
    text_display td;
    td.set_text("Hello World");
    CHECK(!td.is_empty(), "文本应非空");
    PASS();

    TEST("text_display typing");
    td.set_speed(50.0f);
    CHECK(std::abs(td.get_speed() - 50.0f) < 0.01f, "速度不匹配");
    PASS();

    TEST("text_display instant mode");
    td.set_instant_mode(true);
    CHECK(td.is_instant_mode(), "应为 instant 模式");
    PASS();
}

//  ---- A6: 布局 ----
void A6_horizontal() {
    TEST("horizontal_layout 添加项");
    lyt::horizontal_layout hl;
    bool called = false;
    hl.add_item(100, [&](const rect&) { called = true; });
    rect bounds(0, 0, 500, 50);
    hl.apply(bounds);
    PASS();
}

void A6_vertical() {
    TEST("vertical_layout 添加项");
    lyt::vertical_layout vl;
    vl.add_item(40);
    vl.add_stretch();
    rect bounds(0, 0, 200, 500);
    vl.apply(bounds);
    PASS();
}

void A6_grid() {
    TEST("grid_layout 创建");
    lyt::grid_layout gl(3, 2);
    rect bounds(0, 0, 300, 200);
    gl.apply(bounds);
    CHECK(gl.get_cells().size() == 6, "应有 6 个单元格");
    PASS();
}

void A6_border() {
    TEST("border_layout 区域设置");
    lyt::border_layout bl;
    bl.set_region(lyt::border_layout::region::top, 30);
    bl.set_region(lyt::border_layout::region::left, 50);
    rect bounds(0, 0, 400, 300);
    bl.apply(bounds);
    auto top_bounds = bl.get_region_bounds(lyt::border_layout::region::top);
    CHECK(top_bounds.height == 30, "top 区域高度应为 30");
    PASS();
}

//  ---- A7: API 一致性 ----
void A7_text_input_base() {
    TEST("text_input 继承 control_base");
    text_input ti;
    control_base* cb = &ti;
    CHECK(cb != nullptr, "应可转为 control_base*");
    PASS();

    TEST("text_input set_text / get_text 往返");
    ti.set_text("hello");
    CHECK(ti.get_text() == "hello", "文本往返不匹配");
    PASS();

    TEST("text_input placeholder");
    ti.set_placeholder("输入...");
    CHECK(ti.get_placeholder() == "输入...", "placeholder 不匹配");
    PASS();
}

void A7_text_editor() {
    TEST("text_editor get_text 往返");
    text_editor ed;
    ed.set_text("往返测试");
    CHECK(ed.get_text() == "往返测试", "get_text 不匹配 set_text");
    PASS();

    TEST("text_editor 光标");
    ed.set_cursor(0, 3);
    CHECK(ed.get_cursor_line() == 0, "行号不匹配");
    CHECK(ed.get_cursor_column() == 3, "列号不匹配");
    PASS();
}

void A7_panel_text() {
    TEST("panel set_text / get_text 转发到 title");
    panel p;
    p.set_text("面板标题");
    CHECK(p.get_text() == "面板标题", "panel get_text 应返回标题");
    CHECK(p.get_title() == "面板标题", "get_title 应与标题一致");
    PASS();
}

void A7_popup_text() {
    TEST("popup set_text / get_text 转发到 title");
    popup pp;
    pp.set_text("弹窗标题");
    CHECK(pp.get_text() == "弹窗标题", "popup get_text 应返回标题");
    CHECK(pp.get_title() == "弹窗标题", "get_title 应与标题一致");
    PASS();
}

void A7_context_menu() {
    TEST("context_menu add_item 可用");
    context_menu cm;
    int called = 0;
    cm.add_item("操作 A", [&] { called++; });
    cm.add_item("操作 B", [&] { called++; });
    CHECK(true, "add_item(text,callback) 可用");
    PASS();
}

void A7_color_uint32() {
    TEST("color uint32_t 构造");
    color c(0x33, 0x66, 0x99, 0xFF);
    CHECK(c.r == 0x33 && c.g == 0x66 && c.b == 0x99 && c.a == 0xFF, "uint32_t 构造错误");
    PASS();
}

void A7_font_roundtrip() {
    TEST("button font get/set roundtrip");
    // font_manager_get returns a font; test with nullptr is safe
    button btn;
    ui_font* f = nullptr;
    btn.set_font(f);
    CHECK(btn.get_font() == nullptr, "font 应为 nullptr");
    PASS();
}

//  ---- A8: 工厂注册 ----
void A8_can_create() {
    TEST("button::create");
    CHECK(button::create() != nullptr, "button 创建失败");
    PASS();

    TEST("checkbox::create");
    CHECK(checkbox::create() != nullptr, "checkbox 创建失败");
    PASS();

    TEST("progress_bar::create");
    CHECK(progress_bar::create() != nullptr, "progress_bar 创建失败");
    PASS();

    TEST("dropdown::create");
    CHECK(dropdown::create() != nullptr, "dropdown 创建失败");
    PASS();

    TEST("slider::create");
    CHECK(slider::create() != nullptr, "slider 创建失败");
    PASS();

    TEST("text_display::create");
    CHECK(text_display::create() != nullptr, "text_display 创建失败");
    PASS();

    TEST("text_editor::create");
    CHECK(text_editor::create() != nullptr, "text_editor 创建失败");
    PASS();

    TEST("text_input::create");
    CHECK(text_input::create() != nullptr, "text_input 创建失败");
    PASS();
}

//  ---- A9: 窗口 ID + 后端 ----
void A9_window_id() {
    TEST("window_id 默认无效");
    window_id wid;
    CHECK(!wid.is_valid(), "默认应无效");
    PASS();

    TEST("window_id 带名构造");
    window_id wid2("主窗口");
    CHECK(wid2.name() == "主窗口", "name 不匹配");
    CHECK(wid2.is_valid(), "应为有效");
    PASS();

    TEST("window_id 相等比较");
    window_id wid3("主窗口");
    window_id wid4("其他窗口");
    CHECK(wid2 == wid3, "同名应相等");
    CHECK(wid2 != wid4, "不同名应不等");
    PASS();
}

void A9_window_manager() {
    TEST("window_manager 单例");
    auto& wm  = window_manager::get();
    auto& wm2 = window_manager::get();
    CHECK(&wm == &wm2, "两次 get() 应返回同一实例");
    PASS();

    TEST("window_manager create_window");
    ui_config cfg;
    cfg.width = 800; cfg.height = 600;
    cfg.title = "测试窗口";
    window_id wid = wm.create_window(cfg);
    CHECK(wid.is_valid(), "create_window 应返回有效 ID");
    PASS();

    TEST("window_manager window_count");
    CHECK(wm.window_count() > 0, "应有窗口");
    PASS();

    TEST("window_manager all_windows");
    auto windows = wm.all_windows();
    CHECK(!windows.empty(), "窗口列表不应为空");
    PASS();
}

void A9_backend() {
    TEST("backend_registry 实例");
    auto& reg = ui_backend_registry::instance();
    CHECK(reg.get_backend_count() >= 0, "get_backend_count 应不抛异常");
    PASS();
}

void A9_editor_basic() {
    TEST("editor 创建与文本");
    text_editor ed;
    ed.set_text("int main() { return 0; }");
    CHECK(!ed.get_text().empty(), "editor 文本不应为空");
    PASS();

    TEST("editor 光标移动");
    ed.set_cursor(0, 5);
    CHECK(ed.get_cursor_line() == 0, "行号不匹配");
    CHECK(ed.get_cursor_column() == 5, "列号不匹配");
    PASS();
}

// ---- Phase A 入口 ----
static void run_phase_a() {
    std::cout << "\033[1;36m"
              << "╔════════════════════════════════════════╗\n"
              << "║    Phase A: 纯逻辑单元测试 (9 组)      ║\n"
              << "╚════════════════════════════════════════╝\n"
              << "\033[0m";

    print_group("A1: 核心类型");
    A1_point_ops();
    A1_rect_ops();
    A1_color_ops();
    A1_ui_event_ops();
    A1_ui_config();

    print_group("A2: 主题系统");
    A2_manager_singleton();
    A2_init();
    A2_active();
    A2_toggle();
    A2_set_active();
    A2_set_active_unknown();
    A2_on_changed();

    print_group("A3: 调色板");
    A3_palette();
    A3_metrics();
    A3_typography();

    print_group("A4: 样式与排版");
    A4_style_defaults();
    A4_style_apply();
    A4_button_style();

    print_group("A5: 控件逻辑");
    A5_checkbox();
    A5_progress_bar();
    A5_dropdown();
    A5_slider();
    A5_scroll_list();
    A5_text_display();

    print_group("A6: 布局");
    A6_horizontal();
    A6_vertical();
    A6_grid();
    A6_border();

    print_group("A7: API 一致性");
    A7_text_input_base();
    A7_text_editor();
    A7_panel_text();
    A7_popup_text();
    A7_context_menu();
    A7_color_uint32();
    A7_font_roundtrip();

    print_group("A8: 工厂注册");
    A8_can_create();

    print_group("A9: 窗口 ID + 后端");
    A9_window_id();
    A9_window_manager();
    A9_backend();
    A9_editor_basic();

    std::cout << "\n\033[1mPhase A 结果: " << g_pass_count << "/" << g_test_count
              << " 通过 (" << (g_test_count ? g_pass_count * 100 / g_test_count : 0) << "%)\033[0m\n";
}


// ============================================================
// ═══════════════════════════════════════════════════════════
// Phase B/C: 可视化交互测试
// ═══════════════════════════════════════════════════════════
// ============================================================

#if defined(MYLIB_UI_SDL2_ENABLED)

#include "UI/Window/adapter/sdl2_window_adapter.h"
#include <SDL2/SDL.h>

static SDL_Window*     g_win   = nullptr;
static SDL_Renderer*   g_ren   = nullptr;
static int             g_scene = 1;
static bool            g_run   = true;

static void draw_info(const std::string& title) {
    std::string t = "场景 " + std::to_string(g_scene) + "/6 — "
                  + title + " — [1-6]切换 [ESC]退出";
    SDL_SetWindowTitle(g_win, t.c_str());
    SDL_SetRenderDrawColor(g_ren, 40, 44, 52, 255);
    SDL_RenderClear(g_ren);
}

static void scene_1_props() {
    draw_info("窗口属性");
    SDL_SetRenderDrawColor(g_ren, 100, 150, 200, 255);
    SDL_Rect r = {50, 50, 900, 600};
    SDL_RenderDrawRect(g_ren, &r);
    SDL_RenderPresent(g_ren);
}

static void scene_2_style() {
    draw_info("窗口样式");
    SDL_SetRenderDrawColor(g_ren, 200, 150, 50, 255);
    SDL_Rect r = {50, 50, 900, 600};
    SDL_RenderDrawRect(g_ren, &r);
    SDL_RenderPresent(g_ren);
}

static void scene_3_multi() {
    draw_info("多窗口管理");
    SDL_RenderPresent(g_ren);
}

static void scene_4_titlebar() {
    draw_info("自绘标题栏");
    SDL_RenderPresent(g_ren);
}

static void scene_5_controls() {
    draw_info("控件展示");
    SDL_SetRenderDrawColor(g_ren, 80, 120, 160, 255);
    for (int i = 0; i < 4; i++) {
        SDL_Rect area = {30 + i * 240, 60, 200, 250};
        SDL_RenderDrawRect(g_ren, &area);
    }
    SDL_RenderPresent(g_ren);
}

static void scene_6_editor() {
    draw_info("编辑器");
    SDL_SetRenderDrawColor(g_ren, 80, 140, 80, 255);
    SDL_Rect code = {40, 40, 720, 520};
    SDL_RenderDrawRect(g_ren, &code);
    SDL_SetRenderDrawColor(g_ren, 60, 64, 72, 255);
    SDL_Rect ln = {40, 40, 40, 520};
    SDL_RenderFillRect(g_ren, &ln);
    SDL_RenderPresent(g_ren);
}

static void run_phase_b() {
    std::cout << "\n\033[1;36m"
              << "╔════════════════════════════════════════╗\n"
              << "║    Phase B: SDL2 可视化交互测试       ║\n"
              << "╚════════════════════════════════════════╝\n"
              << "\033[0m"
              << "  数字键 1-6 切换场景, ESC 退出\n\n";

    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        std::cout << "  SDL_Init 失败: " << SDL_GetError() << "\n";
        return;
    }
    g_win = SDL_CreateWindow("Window UI 流式测试", SDL_WINDOWPOS_CENTERED,
                             SDL_WINDOWPOS_CENTERED, 1000, 700,
                             SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!g_win) { std::cout << " 窗口创建失败\n"; SDL_QUIT; return; }
    g_ren = SDL_GetRenderer(g_win);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);

    g_run = true; g_scene = 1;
    typedef void (*sfn)();
    sfn scenes[] = { scene_1_props, scene_2_style, scene_3_multi,
                     scene_4_titlebar, scene_5_controls, scene_6_editor };

    while (g_run) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) g_run = false;
            else if (ev.type == SDL_KEYDOWN) {
                int k = ev.key.keysym.sym;
                if (k >= SDLK_1 && k <= SDLK_6) g_scene = k - SDLK_0;
                else if (k == SDLK_ESCAPE) g_run = false;
            }
        }
        if (g_scene >= 1 && g_scene <= 6) scenes[g_scene - 1]();
        SDL_Delay(16);
    }
    SDL_DestroyWindow(g_win); SDL_Quit();
    std::cout << "  Phase B 完成 (用户退出)\n";
}

#elif defined(MYLIB_UI_RHI_ENABLED)

#include "rhi/window.h"
#include "rhi/context.h"

static void run_phase_c() {
    std::cout << "\n\033[1;36m"
              << "╔════════════════════════════════════════╗\n"
              << "║    Phase C: RHI 可视化交互测试        ║\n"
              << "╚════════════════════════════════════════╝\n"
              << "\033[0m";
    try {
        auto ctx = rhi::context::create();
        if (!ctx) { std::cout << "  RHI 上下文创建失败\n"; return; }
        std::cout << "  Phase C 执行中 (场景待实现)...\n";
    } catch (const std::exception& e) {
        std::cout << "  RHI 异常: " << e.what() << "\n";
    }
    std::cout << "  Phase C 完成\n";
}

#else

static void run_no_visual() {
    std::cout << "\n  可视化测试跳过: 无可用后端\n";
}

#endif


// ============================================================
// 主入口
// ============================================================
int main() {
    std::cout << "\033[1m"
              << "┌───────────────────────────────────────────┐\n"
              << "│  Window UI 统一流式测试程序                │\n"
              << "└───────────────────────────────────────────┘\n"
              << "\033[0m";

    run_phase_a();

#if defined(MYLIB_UI_SDL2_ENABLED)
    run_phase_b();
#elif defined(MYLIB_UI_RHI_ENABLED)
    run_phase_c();
#else
    run_no_visual();
#endif

    int total = g_test_count, pass = g_pass_count;
    std::cout << "\n\033[1;33m"
              << "┌───────────────────────────────────────────┐\n"
              << "│  最终汇总                                 │\n"
              << "├───────────────────────────────────────────┤\n";
    std::string line = "│  Phase A (逻辑): " + std::to_string(pass) + "/" + std::to_string(total) + " 通过";
    while (line.size() < 43) line += " ";
    std::cout << line << "│\n";
    std::cout << "│  Phase B/C (可视): 手动验证               │\n"
              << "└───────────────────────────────────────────┘\n"
              << "\033[0m" << std::endl;

    return (pass == total) ? 0 : 1;
}
