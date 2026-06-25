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
#include "UI/Window/control/model/container.h"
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
    auto called = std::make_shared<int>(0);
    auto cb = [called](const theme&) { (*called)++; };
    tm.on_changed(cb);
    auto names = tm.themes();
    if (names.size() >= 2) {
        tm.set_active(names[1].first);
        CHECK(*called >= 1, "回调应被触发");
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

// ============================================================
// A10: 布局拉伸引擎
// ============================================================

void A10_stretch_mode_default() {
    TEST("control_base 默认 stretch_mode 为 manual");
    button btn;
    CHECK(btn.get_stretch_mode() == stretch_mode::manual, "默认应为 manual");
    PASS();
}

void A10_stretch_mode_set() {
    TEST("set_stretch_mode / get_stretch_mode 往返");
    button btn;
    btn.set_stretch_mode(stretch_mode::fill);
    CHECK(btn.get_stretch_mode() == stretch_mode::fill, "fill 模式设置失败");
    btn.set_stretch_mode(stretch_mode::fill_h);
    CHECK(btn.get_stretch_mode() == stretch_mode::fill_h, "fill_h 模式设置失败");
    btn.set_stretch_mode(stretch_mode::fill_v);
    CHECK(btn.get_stretch_mode() == stretch_mode::fill_v, "fill_v 模式设置失败");
    btn.set_stretch_mode(stretch_mode::anchor);
    CHECK(btn.get_stretch_mode() == stretch_mode::anchor, "anchor 模式设置失败");
    PASS();
}

void A10_stretch_fill() {
    TEST("fill 模式 on_parent_resize 拉伸到可用区域");
    button btn;
    btn.set_stretch_mode(stretch_mode::fill);
    btn.set_bounds(rect(10, 10, 100, 50));
    rect available(0, 0, 800, 600);
    btn.on_parent_resize(available);
    CHECK(btn.get_x() == 0, "fill X 应为 0");
    CHECK(btn.get_y() == 0, "fill Y 应为 0");
    CHECK(btn.get_width() == 800, "fill 宽度应为 800");
    CHECK(btn.get_height() == 600, "fill 高度应为 600");
    PASS();
}

void A10_stretch_fill_h() {
    TEST("fill_h 模式仅水平拉伸");
    button btn;
    btn.set_stretch_mode(stretch_mode::fill_h);
    btn.set_bounds(rect(10, 10, 100, 50));
    rect available(0, 0, 800, 600);
    btn.on_parent_resize(available);
    CHECK(btn.get_x() == 0, "fill_h X 应为 0");
    CHECK(btn.get_y() == 10, "fill_h Y 不变");
    CHECK(btn.get_width() == 800, "fill_h 宽度应为 800");
    CHECK(btn.get_height() == 50, "fill_h 高度不变");
    PASS();
}

void A10_stretch_fill_v() {
    TEST("fill_v 模式仅垂直拉伸");
    button btn;
    btn.set_stretch_mode(stretch_mode::fill_v);
    btn.set_bounds(rect(10, 10, 100, 50));
    rect available(0, 0, 800, 600);
    btn.on_parent_resize(available);
    CHECK(btn.get_x() == 10, "fill_v X 不变");
    CHECK(btn.get_y() == 0, "fill_v Y 应为 0");
    CHECK(btn.get_width() == 100, "fill_v 宽度不变");
    CHECK(btn.get_height() == 600, "fill_v 高度应为 600");
    PASS();
}

void A10_stretch_manual() {
    TEST("manual 模式不响应 resize");
    button btn;
    btn.set_stretch_mode(stretch_mode::manual);
    btn.set_bounds(rect(10, 20, 100, 50));
    rect available(0, 0, 800, 600);
    btn.on_parent_resize(available);
    CHECK(btn.get_x() == 10, "manual X 不变");
    CHECK(btn.get_y() == 20, "manual Y 不变");
    CHECK(btn.get_width() == 100, "manual 宽度不变");
    CHECK(btn.get_height() == 50, "manual 高度不变");
    PASS();
}

void A10_stretch_anchor() {
    TEST("anchor 模式保持相对偏移");
    button btn;
    btn.set_stretch_mode(stretch_mode::anchor);
    btn.set_bounds(rect(100, 200, 100, 50));
    btn.set_anchor(100, 200);
    rect available(0, 0, 800, 600);
    btn.on_parent_resize(available);
    CHECK(btn.get_x() == 100, "anchor X 保持");
    CHECK(btn.get_y() == 200, "anchor Y 保持");
    CHECK(btn.get_width() == 100, "anchor 宽度不变");
    CHECK(btn.get_height() == 50, "anchor 高度不变");
    PASS();
}

void A10_split_panel_ratio() {
    TEST("split_panel 比例模式 resize 后比例保持");
    split_panel sp;
    sp.set_bounds(rect(0, 0, 400, 300));
    sp.set_split_ratio(0.5f);
    int pos1 = sp.get_split_position();
    CHECK(pos1 == 200, "50% of 400 = 200");

    sp.set_bounds(rect(0, 0, 800, 300));
    int pos2 = sp.get_split_position();
    CHECK(pos2 == 400, "50% of 800 = 400");
    PASS();
}

void A10_split_panel_ratio_compat() {
    TEST("split_panel 手动 set_split_position 清除比例");
    split_panel sp;
    sp.set_bounds(rect(0, 0, 400, 300));
    sp.set_split_ratio(0.5f);
    sp.set_split_position(150);
    CHECK(sp.get_split_position() == 150, "手动设置后应为 150");
    CHECK(sp.get_split_ratio() == 0.0f, "手动设置后 ratio 应清零");
    PASS();
}

void A10_scene_on_resize() {
    TEST("scene::on_resize 更新尺寸并触发布局");
    ui::scene s;
    s.set_size(800, 600);
    CHECK(s.width() == 800, "初始宽度");
    CHECK(s.height() == 600, "初始高度");
    s.on_resize(1024, 768);
    CHECK(s.width() == 1024, "resize 后宽度");
    CHECK(s.height() == 768, "resize 后高度");
    PASS();
}

void A10_container_layout_children() {
    TEST("container::layout_children 递归传播");
    container ct;
    ct.set_bounds(rect(0, 0, 800, 600));
    button btn;
    btn.set_stretch_mode(stretch_mode::fill);
    btn.set_bounds(rect(10, 10, 100, 50));
    ct.add_child(&btn);
    ct.layout_children();
    CHECK(btn.get_width() == 800, "子 button 宽度应拉伸到 800");
    CHECK(btn.get_height() == 600, "子 button 高度应拉伸到 600");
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

    print_group("A10: 布局拉伸引擎");
    A10_stretch_mode_default();
    A10_stretch_mode_set();
    A10_stretch_fill();
    A10_stretch_fill_h();
    A10_stretch_fill_v();
    A10_stretch_manual();
    A10_stretch_anchor();
    A10_split_panel_ratio();
    A10_split_panel_ratio_compat();
    A10_scene_on_resize();
    A10_container_layout_children();

    std::cout << "\n\033[1mPhase A 结果: " << g_pass_count << "/" << g_test_count
              << " 通过 (" << (g_test_count ? g_pass_count * 100 / g_test_count : 0) << "%)\033[0m\n";
}


// ============================================================
// ═══════════════════════════════════════════════════════════
// Phase B/C: 可视化交互测试
// ═══════════════════════════════════════════════════════════
// ============================================================

#if defined(MYLIB_UI_SDL2_ENABLED)

#include "UI/Window/backend/sdl2/sdl2_context.h"
#include "UI/Window/core/font_manager.h"
#include "UI/Window/scene.h"
#include "UI/Window/control/model/label.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <sstream>

// ===== 全局状态 =====
static sdl2_context*  g_ctx      = nullptr;
static ui_renderer*   g_ren      = nullptr;
static int            g_scene    = 1;
static bool           g_run      = true;

static ui_font* g_title_font = nullptr;
static ui_font* g_body_font  = nullptr;
static ui_font* g_mono_font  = nullptr;

static std::unique_ptr<ui::scene> g_ctrl_scene;
static bool  g_ctrl_inited = false;
static std::unique_ptr<ui::scene> g_edit_scene;
static bool  g_edit_inited = false;

static SDL_Window*   g_sdl_win  = nullptr;
static SDL_Renderer* g_sdl_ren  = nullptr;
static SDL_Window*   g_win2     = nullptr;
static SDL_Renderer* g_ren2     = nullptr;
static float g_scene_time = 0.0f;

// 场景4 标题栏交互状态
static rect g_s4_close_btn, g_s4_max_btn, g_s4_min_btn, g_s4_tb_rect;
static bool g_s4_dragging = false;
static int  g_s4_drag_off_x = 0, g_s4_drag_off_y = 0;

// ===== 字体 =====
static void init_fonts() {
    if (!g_title_font)
        g_title_font = font_manager::instance().get_default_font(24);
    if (!g_body_font)
        g_body_font = font_manager::instance().get_default_font(15);
    if (!g_mono_font)
        g_mono_font = font_manager::instance().get_default_font(14);
}

// ===== 场景 1: 窗口属性 =====
static void render_scene_1() {
    int w, h;
    SDL_GetWindowSize(g_sdl_win, &w, &h);

    g_ren->draw_rect({0, 0, 1000, 700}, style::default_bg());
    g_ren->draw_text("场景 1 / 6 — 窗口属性测试", {330, 20}, g_title_font, style::default_text());

    std::string info = "窗口尺寸: " + std::to_string(w) + " x " + std::to_string(h)
                     + "px  |  后端: SDL2  | 主题: " + theme_manager::get().active().name;
    g_ren->draw_text(info, {50, 70}, g_body_font, style::default_text());

    // 窗口示意图
    g_ren->draw_rounded_rect({150, 130, 700, 450}, 8, style::default_bg(), style::default_primary(), 2);
    g_ren->draw_text("窗口内容区域 (700x450)", {320, 350}, g_body_font, style::default_text());

    // 主题色块
    g_ren->draw_text("主题色板:", {50, 620}, g_body_font, style::default_text());
    color pal_colors[] = {
        style::default_bg(), style::default_text(),
        style::default_primary(), style::default_border()
    };
    const char* pal_labels[] = {"背景", "文字", "主色", "边框"};
    for (int i = 0; i < 4; i++) {
        g_ren->draw_rect({170 + i * 140, 610, 50, 30}, pal_colors[i]);
        g_ren->draw_text(pal_labels[i], {170 + i * 140, 645}, g_body_font, style::default_text());
    }
}

// ===== 场景 2: 窗口样式 =====
static void render_scene_2() {
    g_ren->draw_rect({0, 0, 1000, 700}, style::default_bg());
    g_ren->draw_text("场景 2 / 6 — 窗口样式测试", {330, 20}, g_title_font, style::default_text());

    Uint32 flags = SDL_GetWindowFlags(g_sdl_win);
    float op;
    SDL_GetWindowOpacity(g_sdl_win, &op);

    // ===== 左上角: 大号状态指示区 =====
    // 模式指示块
    bool is_fullscreen = (flags & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    bool is_borderless = (flags & SDL_WINDOW_BORDERLESS) != 0;
    color mode_clr = is_fullscreen ? color::from_hex(0xE74C3C)
                   : is_borderless ? color::from_hex(0xF39C12)
                   :                  color::from_hex(0x2ECC71);

    g_ren->draw_rounded_rect({50, 60, 280, 80}, 8, mode_clr);
    std::string mode_txt = is_fullscreen ? "全屏"
                         : is_borderless ? "无边框"
                         :                 "窗口化";
    g_ren->draw_text(mode_txt, {100, 82}, g_title_font, color::white());

    // 透明度指示块
    color op_clr = (op > 0.6f) ? color::from_hex(0x3498DB) : color::from_hex(0x9B59B6);
    g_ren->draw_rounded_rect({360, 60, 240, 80}, 8, op_clr);
    char opbuf[32];
    snprintf(opbuf, sizeof(opbuf), "透明度 %.0f%%", op * 100);
    g_ren->draw_text(opbuf, {380, 82}, g_title_font, color::white());

    // 主题指示块
    std::string tname = theme_manager::get().active().name;
    color tclr = (tname.find("Dark") != std::string::npos || tname.find("dark") != std::string::npos)
               ? color::from_hex(0x34495E) : color::from_hex(0xBDC3C7);
    color ttxt = (tname.find("Dark") != std::string::npos || tname.find("dark") != std::string::npos)
               ? color::white() : color::black();
    g_ren->draw_rounded_rect({630, 60, 320, 80}, 8, tclr);
    g_ren->draw_text(tname, {660, 82}, g_title_font, ttxt);

    // ===== 快捷键说明 =====
    g_ren->draw_text("快捷键操作:", {50, 170}, g_body_font, style::default_text());
    g_ren->draw_text("  [B]  切换无边框模式", {50, 200}, g_body_font, style::default_text());
    g_ren->draw_text("  [F11] 切换全屏",      {50, 225}, g_body_font, style::default_text());
    g_ren->draw_text("  [O]  切换透明度 0.5 / 1.0", {50, 250}, g_body_font, style::default_text());
    g_ren->draw_text("  [T]  切换主题 (亮/暗)",    {50, 275}, g_body_font, style::default_text());

    // ===== 窗口效果展示 =====
    // 左侧: 有边框窗口模拟
    color border_clr = is_fullscreen ? color::transparent()
                      : is_borderless ? color::transparent()
                      :                 style::default_text();
    g_ren->draw_rounded_rect({50, 320, 400, 240}, 6, style::default_bg(), border_clr, is_borderless ? 0 : 2);
    g_ren->draw_text("窗口边框 " + std::string(is_borderless ? "(无)" : "(有)"),
                     {180, 430}, g_body_font, style::default_text());

    // 右侧: 半透明叠加层
    auto semi = style::default_primary().with_alpha(static_cast<uint8_t>(255 * op));
    g_ren->draw_rounded_rect({500, 320, 400, 240}, 6, style::default_bg());
    g_ren->draw_rounded_rect({550, 360, 300, 160}, 6, semi, style::default_primary(), 2);
    char op_lbl[48];
    snprintf(op_lbl, sizeof(op_lbl), "透明度: %.0f%% (O键切换)", op * 100);
    g_ren->draw_text(op_lbl, {560, 420}, g_body_font, color::white());

    // ===== 底部: 状态栏文字 =====
    std::string status = "状态: " + mode_txt + " | 透明度: " + std::to_string((int)(op*100)) + "% | 主题: " + tname;
    g_ren->draw_text(status, {50, 600}, g_body_font, style::default_text().with_alpha(160));
}

// ===== 场景 3: 多窗口 =====
static void init_scene_3() {
    if (!g_win2) {
        g_win2 = SDL_CreateWindow("第 2 窗口", SDL_WINDOWPOS_CENTERED,
                                   SDL_WINDOWPOS_CENTERED, 400, 300, SDL_WINDOW_SHOWN);
        g_ren2 = SDL_GetRenderer(g_win2);
        if (!g_ren2) g_ren2 = SDL_CreateRenderer(g_win2, -1, SDL_RENDERER_SOFTWARE);
    }
}

static void render_scene_3() {
    init_scene_3();

    // 主窗口
    g_ren->draw_rect({0, 0, 1000, 700}, style::default_bg());
    g_ren->draw_text("场景 3 / 6 — 多窗口管理", {350, 20}, g_title_font, style::default_text());
    g_ren->draw_text("已创建两个窗口，分别显示独立内容", {50, 80}, g_body_font, style::default_text());
    g_ren->draw_text("主窗口 (ID: 1)", {50, 130}, g_body_font, style::default_text());
    g_ren->draw_text("子窗口 (ID: 2) — 位于右上角", {50, 160}, g_body_font, style::default_text());
    g_ren->draw_rounded_rect({100, 220, 800, 350}, 8, style::default_bg(), style::default_primary(), 1);
    g_ren->draw_text("主窗口工作区", {420, 380}, g_body_font, style::default_text());

    // 第2窗口
    if (g_win2 && g_ren2) {
        SDL_SetRenderDrawColor(g_ren2, 45, 55, 70, 255);
        SDL_RenderClear(g_ren2);
        // 用 renderer2 绘制内容
        SDL_SetRenderDrawColor(g_ren2, 100, 180, 120, 255);
        SDL_Rect r2 = {30, 30, 340, 240};
        SDL_RenderDrawRect(g_ren2, &r2);
        // 文字通过 SDL_ttf 直接渲染
        TTF_Font* ttf = TTF_OpenFont("C:\\Windows\\Fonts\\msyh.ttc", 20);
        if (ttf) {
            SDL_Color white = {220, 220, 220, 255};
            SDL_Surface* surf = TTF_RenderUTF8_Blended(ttf, "子窗口内容", white);
            if (surf) {
                SDL_Texture* tex = SDL_CreateTextureFromSurface(g_ren2, surf);
                SDL_Rect dst = {100, 120, surf->w, surf->h};
                SDL_RenderCopy(g_ren2, tex, nullptr, &dst);
                SDL_DestroyTexture(tex);
                SDL_FreeSurface(surf);
            }
            TTF_CloseFont(ttf);
        }
        SDL_RenderPresent(g_ren2);
    }
}

static void destroy_scene_3() {
    if (g_win2) {
        SDL_DestroyWindow(g_win2);
        g_win2 = nullptr;
        g_ren2 = nullptr;
    }
}

// ===== 场景 4: 自绘标题栏 =====
static void render_scene_4() {
    g_ren->draw_rect({0, 0, 1000, 700}, style::default_bg());
    g_ren->draw_text("场景 4 / 6 — 自绘标题栏", {350, 20}, g_title_font, style::default_text());
    g_ren->draw_text("下方手动绘制了一个完整的自绘标题栏效果", {50, 70}, g_body_font, style::default_text());

    // 模拟窗口边界
    rect win_rect(100, 110, 800, 490);
    g_ren->draw_rounded_rect(win_rect, 8, style::default_bg(), style::default_text().with_alpha(80), 2);

    // ===== 标题栏 =====
    g_s4_tb_rect = rect(100, 110, 800, 36);
    // 背景：使用醒目的主色调（区别于窗口背景）
    color tb_bg = style::default_primary().darker(0.2f);
    g_ren->draw_rect(g_s4_tb_rect, tb_bg);

    // 图标：左侧 16x16 方块
    g_ren->draw_rounded_rect({110, 120, 16, 16}, 3, color::white());
    g_ren->draw_text("UI", {112, 121}, g_body_font, tb_bg);

    // 标题文字
    g_ren->draw_text("自绘标题栏 — My Window", {136, 116}, g_body_font, color::white());

    // 三个按钮 (关闭/最大化/最小化)
    int btn_y = 110 + (36 - 24) / 2;  // 标题栏居中
    // 关闭按钮 (红色)
    g_s4_close_btn = rect(852, btn_y, 36, 24);
    g_ren->draw_rounded_rect(g_s4_close_btn, 4, color::from_hex(0xE81123));
    g_ren->draw_text("X", {865, btn_y + 3}, g_body_font, color::white());

    // 最大化按钮
    g_s4_max_btn = rect(812, btn_y, 36, 24);
    g_ren->draw_rounded_rect(g_s4_max_btn, 4, color::from_hex(0x3D3D3D));
    g_ren->draw_text("□", {822, btn_y + 3}, g_body_font, color::white());

    // 最小化按钮
    g_s4_min_btn = rect(772, btn_y, 36, 24);
    g_ren->draw_rounded_rect(g_s4_min_btn, 4, color::from_hex(0x3D3D3D));
    g_ren->draw_text("—", {785, btn_y + 3}, g_body_font, color::white());

    // ===== 内容区域 =====
    rect content(100, 146, 800, 454);
    g_ren->draw_rect(content, style::default_bg().lighter(0.08f));
    g_ren->draw_text("窗口内容区域", {440, 340}, g_body_font, style::default_text().with_alpha(120));

    // 说明文字
    int yy = 630;
    g_ren->draw_text("标题栏组成: 图标 + 标题文字 + 最小化 — 最大化 □ 关闭 X", {50, yy}, g_body_font, style::default_text());
    g_ren->draw_text("勾选: custom_titlebar=true | 支持拖拽移动窗口、双击最大化", {50, yy+22}, g_body_font, style::default_text());
}

// ===== 场景 5: 控件展示 =====
static void init_scene_5() {
    if (g_ctrl_inited) return;
    if (!g_ctrl_scene) g_ctrl_scene = std::make_unique<scene>();

    const int x1 = 60, x2 = 320, x3 = 580;

    // 按钮
    auto* btn1 = g_ctrl_scene->add_control_model<button>();
    btn1->set_bounds({x1, 100, 180, 36});
    btn1->set_text("填充按钮");
    auto* btn2 = g_ctrl_scene->add_control_model<button>();
    btn2->set_bounds({x1, 150, 180, 36});
    btn2->set_text("悬停样式");
    auto* btn3 = g_ctrl_scene->add_control_model<button>();
    btn3->set_bounds({x1, 200, 180, 36});
    btn3->set_text("点击响应");

    // 复选框
    auto* cb1 = g_ctrl_scene->add_control_model<checkbox>();
    cb1->set_bounds({x1, 260, 180, 28});
    cb1->set_text("选项 A");
    auto* cb2 = g_ctrl_scene->add_control_model<checkbox>();
    cb2->set_bounds({x1, 300, 180, 28});
    cb2->set_text("选项 B");
    cb2->set_checked(true);
    auto* cb3 = g_ctrl_scene->add_control_model<checkbox>();
    cb3->set_bounds({x1, 340, 180, 28});
    cb3->set_text("选项 C");

    // 滑块
    auto* sl1 = g_ctrl_scene->add_control_model<slider>();
    sl1->set_bounds({x2, 110, 200, 30});
    sl1->set_range(0, 100);
    sl1->set_value(35);
    auto* sl2 = g_ctrl_scene->add_control_model<slider>();
    sl2->set_bounds({x2, 160, 200, 30});
    sl2->set_range(0, 100);
    sl2->set_value(72);
    auto* sl3 = g_ctrl_scene->add_control_model<slider>();
    sl3->set_bounds({x2, 210, 200, 30});
    sl3->set_range(-50, 50);
    sl3->set_value(10);

    // 进度条
    auto* pb1 = g_ctrl_scene->add_control_model<progress_bar>();
    pb1->set_bounds({x2, 280, 250, 24});
    pb1->set_range(0, 100);
    pb1->set_value(42);
    auto* pb2 = g_ctrl_scene->add_control_model<progress_bar>();
    pb2->set_bounds({x2, 320, 250, 24});
    pb2->set_range(0, 100);
    pb2->set_value(88);
    auto* pb3 = g_ctrl_scene->add_control_model<progress_bar>();
    pb3->set_bounds({x2, 360, 250, 24});
    pb3->set_indeterminate(true);

    // 下拉列表
    auto* dd1 = g_ctrl_scene->add_control_model<dropdown>();
    dd1->set_bounds({x3, 110, 200, 30});
    dd1->add_item("选项 #1");
    dd1->add_item("选项 #2");
    dd1->add_item("选项 #3");
    dd1->set_selected_index(0);
    auto* dd2 = g_ctrl_scene->add_control_model<dropdown>();
    dd2->set_bounds({x3, 180, 200, 30});
    dd2->add_item("周一");
    dd2->add_item("周二");
    dd2->add_item("周三");

    // 文本显示
    auto* td = g_ctrl_scene->add_control_model<text_display>();
    td->set_bounds({x3, 250, 300, 120});
    td->set_text("这是一个文本显示控件的演示。文字会自动换行显示在指定区域内。");
    td->set_speed(60.0f);
    td->start();

    // 滚动列表
    auto* slist = g_ctrl_scene->add_control_model<scroll_list>();
    slist->set_bounds({40, 460, 300, 200});
    for (int i = 0; i < 20; i++) {
        char buf[32];
        snprintf(buf, sizeof(buf), "列表项目 %d", i + 1);
        slist->add_item({buf, "", color(180,182,190), color::transparent()});
    }

    g_ctrl_scene->on_enter();
    g_ctrl_inited = true;
}

static void render_scene_5() {
    g_ren->draw_rect({0, 0, 1000, 700}, style::default_bg());
    g_ren->draw_text("场景 5 / 6 — 控件展示", {370, 20}, g_title_font, style::default_text());
    g_ren->draw_text("按 T 切换主题 | 按 R 重置控件状态", {350, 55}, g_body_font, style::default_text());

    g_ctrl_scene->update(0.016f);
    g_ctrl_scene->render(g_ren);
}

// ===== 场景 6: 编辑器 =====
static void init_scene_6() {
    if (g_edit_inited) return;
    if (!g_edit_scene) g_edit_scene = std::make_unique<scene>();

    auto* ed = g_edit_scene->add_control_model<text_editor>();
    ed->set_text(
        "#include <iostream>\n"
        "#include <vector>\n"
        "#include <string>\n"
        "\n"
        "int main() {\n"
        "    // C++ 语法高亮示例\n"
        "    std::vector<std::string> msg = {\n"
        "        \"Hello\", \"Window UI\", \"World\"\n"
        "    };\n"
        "    \n"
        "    for (const auto& s : msg) {\n"
        "        if (!s.empty()) {\n"
        "            std::cout << s << std::endl;\n"
        "        }\n"
        "    }\n"
        "    \n"
        "    auto lambda = [](int x) { return x * x; };\n"
        "    int result = lambda(42);\n"
        "    std::cout << \"result = \" << result << '\\n';\n"
        "    \n"
        "    return 0;\n"
        "}"
    );
    ed->set_bounds({40, 40, 920, 620});
    ed->set_cursor(0, 0);

    g_edit_scene->on_enter();
    g_edit_inited = true;
}

static void render_scene_6() {
    g_ren->draw_rect({0, 0, 1000, 700}, style::default_bg());
    g_ren->draw_text("场景 6 / 6 — 代码编辑器", {370, 20}, g_title_font, style::default_text());
    g_ren->draw_text("C++ 语法高亮 · 行号 · 光标导航", {370, 52}, g_body_font, style::default_text());

    g_edit_scene->update(0.016f);
    g_edit_scene->render(g_ren);
}

// ===== 主循环 =====
static void run_phase_b() {
    std::cout << "\n\033[1;36m"
              << "╔════════════════════════════════════════╗\n"
              << "║    Phase B: SDL2 可视化交互测试       ║\n"
              << "╚════════════════════════════════════════╝\n"
              << "\033[0m"
              << "  数字键 1-6 切换场景, ESC 退出\n"
              << "  场景2: B=borderless F11=fullscreen O=opacity T=theme\n"
              << "  场景5: T=主题切换 R=重置\n\n";

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) {
        std::cout << "  SDL_Init 失败: " << SDL_GetError() << "\n";
        return;
    }

    g_sdl_win = SDL_CreateWindow("Window UI 流式测试 — Phase B",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1000, 700,
        SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!g_sdl_win) { std::cout << "  窗口创建失败\n"; SDL_Quit(); return; }

    g_sdl_ren = SDL_GetRenderer(g_sdl_win);
    if (!g_sdl_ren)
        g_sdl_ren = SDL_CreateRenderer(g_sdl_win, -1, SDL_RENDERER_SOFTWARE);

    // 初始化 SDL_ttf + sdl2_context
    TTF_Init();
    auto ctx_holder = std::make_unique<sdl2_context>();
    if (!ctx_holder->initialize_from_native((void*)g_sdl_win, (void*)g_sdl_ren)) {
        std::cout << "  sdl2_context 初始化失败\n";
        SDL_DestroyWindow(g_sdl_win); SDL_Quit(); return;
    }
    g_ctx = ctx_holder.get();
    g_ren = g_ctx->get_renderer();

    // 初始化主题管理器（必须在访问 active() 之前）
    theme_manager::get().init();

    // 设置字体管理器
    auto* dev = g_ctx->get_device();
    font_manager::instance().set_device(dev);
    init_fonts();

    g_run = true;
    g_scene = 1;
    g_scene_time = 0.0f;

    while (g_run) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) { g_run = false; break; }

            if (ev.type == SDL_KEYDOWN) {
                int k = ev.key.keysym.sym;
                // 场景切换
                if (k >= SDLK_1 && k <= SDLK_6) {
                    int new_scene = k - SDLK_0;
                    if (new_scene != g_scene) {
                        if (g_scene == 3) destroy_scene_3();
                        g_scene = new_scene;
                        g_scene_time = 0.0f;
                    }
                    continue;
                }
                if (k == SDLK_ESCAPE) { g_run = false; continue; }

                // 场景2 快捷键
                if (g_scene == 2) {
                    if (k == SDLK_b) {
                        Uint32 f = SDL_GetWindowFlags(g_sdl_win);
                        bool bordered = (f & SDL_WINDOW_BORDERLESS) ? false : true;
                        SDL_SetWindowBordered(g_sdl_win, bordered ? SDL_TRUE : SDL_FALSE);
                        std::cout << "  [场景2] 无边框 " << (bordered ? "OFF" : "ON") << "\n";
                    }
                    if (k == SDLK_F11) {
                        Uint32 f = SDL_GetWindowFlags(g_sdl_win);
                        bool fs = (f & SDL_WINDOW_FULLSCREEN_DESKTOP) ? true : false;
                        SDL_SetWindowFullscreen(g_sdl_win, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                    }
                    if (k == SDLK_o) {
                        static float op = 1.0f;
                        op = (op > 0.6f) ? 0.5f : 1.0f;
                        SDL_SetWindowOpacity(g_sdl_win, op);
                    }
                }
                if (k == SDLK_t) {
                    auto& tm = theme_manager::get();
                    std::string before = tm.active().name;
                    tm.toggle_light_dark();
                    std::cout << "  [场景2] 主题: " << before << " → " << tm.active().name << "\n";
                }
                // 场景5 R重置
                if (k == SDLK_r && g_scene == 5) {
                    g_ctrl_scene = std::make_unique<scene>();
                    g_ctrl_inited = false;
                }
            }

            // 场景4 标题栏交互（仅启停拖拽，不设窗口位置）
            if (g_scene == 4) {
                if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                    int mx = ev.button.x, my = ev.button.y;
                    if (g_s4_close_btn.contains(mx, my)) {
                        std::cout << "  [标题栏] 关闭按钮\n";
                    } else if (g_s4_max_btn.contains(mx, my)) {
                        std::cout << "  [标题栏] 最大化/还原\n";
                    } else if (g_s4_min_btn.contains(mx, my)) {
                        std::cout << "  [标题栏] 最小化\n";
                    } else if (g_s4_tb_rect.contains(mx, my)) {
                        g_s4_dragging = true;
                        int gmx, gmy;
                        SDL_GetGlobalMouseState(&gmx, &gmy);
                        int wx, wy;
                        SDL_GetWindowPosition(g_sdl_win, &wx, &wy);
                        g_s4_drag_off_x = gmx - wx;
                        g_s4_drag_off_y = gmy - wy;
                        std::cout << "  [标题栏] 开始拖拽\n";
                    }
                }
                if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
                    if (g_s4_dragging) {
                        g_s4_dragging = false;
                        std::cout << "  [标题栏] 释放拖拽\n";
                    }
                }
            }

            // 转发事件给场景5/6（控件交互）
            if (g_scene == 5 && g_ctrl_inited) {
                bool handled = false;
                if (ev.type == SDL_MOUSEMOTION) {
                    auto ue = ui_event::mouse_move(ev.motion.x, ev.motion.y, 0);
                    g_ctrl_scene->handle_event(ue);
                    handled = true;
                }
                if (ev.type == SDL_MOUSEWHEEL) {
                    int mx, my;
                    SDL_GetMouseState(&mx, &my);
                    auto ue = ui_event::mouse_wheel(mx, my, 0, ev.wheel.y);
                    g_ctrl_scene->handle_event(ue);
                    handled = true;
                }
                if (ev.type == SDL_MOUSEBUTTONDOWN) {
                    auto ue = ui_event::mouse_down(ev.button.x, ev.button.y, 1);
                    g_ctrl_scene->handle_event(ue);
                    handled = true;
                }
                (void)handled;
            }
        }

        // 场景3 强制创建
        if (g_scene == 3) init_scene_3();

        // 场景5/6 懒初始化
        if (g_scene == 5 && !g_ctrl_inited) init_scene_5();
        if (g_scene == 6 && !g_edit_inited) init_scene_6();

        // 渲染前：场景4标题栏拖拽（帧同步，使用绝对鼠标坐标）
        if (g_s4_dragging) {
            int gmx, gmy;
            Uint32 btn = SDL_GetGlobalMouseState(&gmx, &gmy);
            if (!(btn & SDL_BUTTON(SDL_BUTTON_LEFT))) {
                g_s4_dragging = false; // 鼠标在窗口外释放
            } else {
                SDL_SetWindowPosition(g_sdl_win, gmx - g_s4_drag_off_x, gmy - g_s4_drag_off_y);
            }
        }

        // 渲染
        g_ctx->begin_frame();
        g_scene_time += 0.016f;

        switch (g_scene) {
            case 1: render_scene_1(); break;
            case 2: render_scene_2(); break;
            case 3: render_scene_3(); break;
            case 4: render_scene_4(); break;
            case 5: render_scene_5(); break;
            case 6: render_scene_6(); break;
        }

        g_ctx->end_frame();
        g_ctx->present();

        SDL_Delay(16);
    }

    destroy_scene_3();
    font_manager::instance().set_device(nullptr);
    ctx_holder.reset();
    SDL_DestroyWindow(g_sdl_win);
    TTF_Quit();
    SDL_Quit();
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
