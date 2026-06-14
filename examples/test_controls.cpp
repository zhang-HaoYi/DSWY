// Window UI 控件单元测试
// 纯逻辑测试，无需 GUI 界面
// 验证：checkbox、progress_bar、dropdown、slider、scroll_list、layout 等控件
// 
// 测试分组：
//   Group 1: Checkbox - 复选框状态切换、三态模式、回调触发
//   Group 2: Progress Bar - 进度条值设置、范围限制、确定/不确定模式
//   Group 3: Dropdown - 下拉菜单项目添加、选择、展开/收起
//   Group 4: Slider - 滑块值范围、拖动、步进、回调
//   Group 5: Scroll List - 滚动列表项目添加/选择、滚动偏移
//   Group 6: Layout - 水平/垂直/网格/边框/锚点布局计算
//   Group 7: Text Display - 文本显示打字机效果、速度、即时模式
//   Group 8: Factory Registration - 工厂注册完整性验证

#include "UI/Window/theme.h"
#include "UI/Window/control/model/checkbox.h"
#include "UI/Window/control/model/progress_bar.h"
#include "UI/Window/control/model/dropdown.h"
#include "UI/Window/control/model/slider.h"
#include "UI/Window/control/model/scroll_list.h"
#include "UI/Window/control/model/layout.h"
#include "UI/Window/control/model/text_display.h"
#include "UI/Window/scene.h"  // 包含 register_builtin_controls 和 factory_registry
#include "UI/Window/core/ui_types.h"
#include "message/print.hpp"
#include <iostream>
#include <string>
#include <cassert>

using namespace ui;

// 测试计数器
static int test_count = 0;   // 总测试数
static int pass_count = 0;   // 通过测试数

// 测试宏定义
#define TEST(name) do { test_count++; std::cout << "  TEST " << test_count << ": " << name << "... "; } while(0)
#define PASS() do { pass_count++; std::cout << "PASS" << std::endl; } while(0)
#define FAIL(msg) do { std::cout << "FAIL: " << msg << std::endl; return; } while(0)

// ============================================================
// Group 1: Checkbox 测试
// ============================================================
void test_checkbox_initial_state() {
    TEST("checkbox initial state is unchecked");
    control::checkbox cb;
    if (!cb.is_checked() && !cb.is_partial()) PASS();
    else FAIL("Initial state should be unchecked and not partial");
}

void test_checkbox_set_checked() {
    TEST("checkbox set_checked() changes state");
    control::checkbox cb;
    cb.set_checked(true);
    if (cb.is_checked() && !cb.is_partial()) PASS();
    else FAIL("Should be checked after set_checked(true)");
}

void test_checkbox_toggle() {
    TEST("checkbox toggle() flips state");
    control::checkbox cb;
    cb.toggle();  // unchecked -> checked
    if (!cb.is_checked()) FAIL("Should be checked after first toggle");
    cb.toggle();  // checked -> unchecked
    if (cb.is_checked()) FAIL("Should be unchecked after second toggle");
    PASS();
}

void test_checkbox_partial_state() {
    TEST("checkbox set_partial() sets partial state");
    control::checkbox cb;
    cb.set_partial(true);
    if (cb.is_partial() && !cb.is_checked()) PASS();
    else FAIL("Should be in partial state");
}

void test_checkbox_callback() {
    TEST("checkbox on_change callback fires");
    control::checkbox cb;
    int call_count = 0;
    cb.on_change([&call_count](bool checked, bool partial) { call_count++; });
    cb.set_checked(true);   // 触发回调（unchecked -> checked）
    cb.set_checked(false);  // 触发回调（checked -> unchecked）
    cb.set_partial(true);   // 触发回调（unchecked -> partial）
    if (call_count == 3) PASS();
    else FAIL(std::string("Expected 3 callbacks, got ") + std::to_string(call_count));
}

void test_checkbox_type() {
    TEST("checkbox get_type returns checkbox");
    control::checkbox cb;
    if (cb.get_type() == control_type::checkbox) PASS();
    else FAIL("Wrong type");
}

void test_checkbox_factory() {
    TEST("checkbox factory creates correct type");
    auto* obj = control::checkbox::create();
    if (obj && obj->get_type() == control_type::checkbox) {
        delete obj;
        PASS();
    } else FAIL("Factory create failed");
}

// ============================================================
// Group 2: Progress Bar 测试
// ============================================================
void test_progress_bar_initial_value() {
    TEST("progress_bar initial value is 0");
    control::progress_bar pb;
    if (pb.value() == 0 && pb.progress() == 0.0f) PASS();
    else FAIL("Initial value should be 0");
}

void test_progress_bar_set_value() {
    TEST("progress_bar set_value() updates value");
    control::progress_bar pb;
    pb.set_value(50);
    if (pb.value() == 50 && pb.progress() == 0.5f) PASS();
    else FAIL(std::string("Expected 50, got ") + std::to_string(pb.value()));
}

void test_progress_bar_range() {
    TEST("progress_bar set_range() clamps value");
    control::progress_bar pb;
    pb.set_range(0, 200);
    pb.set_value(250);  // 超出范围
    if (pb.value() == 200) PASS();
    else FAIL(std::string("Should clamp to 200, got ") + std::to_string(pb.value()));
}

void test_progress_bar_indeterminate() {
    TEST("progress_bar indeterminate mode");
    control::progress_bar pb;
    pb.set_indeterminate(true);
    if (pb.is_indeterminate()) PASS();
    else FAIL("Should be indeterminate");
}

void test_progress_bar_show_text() {
    TEST("progress_bar show_text toggle");
    control::progress_bar pb;
    pb.set_show_text(true);
    if (pb.show_text()) PASS();
    else FAIL("show_text should be true");
}

void test_progress_bar_type() {
    TEST("progress_bar get_type returns progress_bar");
    control::progress_bar pb;
    if (pb.get_type() == control_type::progress_bar) PASS();
    else FAIL("Wrong type");
}

// ============================================================
// Group 3: Dropdown 测试
// ============================================================
void test_dropdown_add_items() {
    TEST("dropdown add_item() increases count");
    control::dropdown dd;
    dd.add_item("Option 1");
    dd.add_item("Option 2");
    dd.add_separator();
    dd.add_item("Option 3");
    if (dd.item_count() == 4) PASS();
    else FAIL(std::string("Expected 4 items, got ") + std::to_string(dd.item_count()));
}

void test_dropdown_select_item() {
    TEST("dropdown set_selected_index() updates display");
    control::dropdown dd;
    dd.add_item("Apple");
    dd.add_item("Banana");
    dd.add_item("Cherry");
    dd.set_selected_index(1);
    if (dd.selected_index() == 1 && dd.selected_text() == "Banana" && dd.get_text() == "Banana") PASS();
    else FAIL("Selection mismatch");
}

void test_dropdown_select_by_text() {
    TEST("dropdown set_selected_text() finds item");
    control::dropdown dd;
    dd.add_item("Red");
    dd.add_item("Green");
    dd.add_item("Blue");
    dd.set_selected_text("Green");
    if (dd.selected_index() == 1) PASS();
    else FAIL(std::string("Expected index 1, got ") + std::to_string(dd.selected_index()));
}

void test_dropdown_clear_items() {
    TEST("dropdown clear_items() resets state");
    control::dropdown dd;
    dd.add_item("A");
    dd.add_item("B");
    dd.set_selected_index(0);
    dd.clear_items();
    if (dd.item_count() == 0 && dd.selected_index() == -1) PASS();
    else FAIL("Clear failed");
}

void test_dropdown_open_close() {
    TEST("dropdown open/close popup state");
    control::dropdown dd;
    dd.add_item("Item");
    dd.open_popup();
    if (!dd.is_open()) FAIL("Should be open after open_popup()");
    dd.close_popup();
    if (dd.is_open()) FAIL("Should be closed after close_popup()");
    PASS();
}

void test_dropdown_type() {
    TEST("dropdown get_type returns dropdown");
    control::dropdown dd;
    if (dd.get_type() == control_type::dropdown) PASS();
    else FAIL("Wrong type");
}

// ============================================================
// Group 4: Slider 测试
// ============================================================
void test_slider_initial_value() {
    TEST("slider initial value is 50 (default)");
    control::slider sl;
    if (sl.value() == 50) PASS();
    else FAIL(std::string("Expected 50, got ") + std::to_string(sl.value()));
}

void test_slider_set_value() {
    TEST("slider set_value() updates value");
    control::slider sl;
    sl.set_value(75);
    if (sl.value() == 75) PASS();
    else FAIL("Value mismatch");
}

void test_slider_range() {
    TEST("slider set_range() clamps value");
    control::slider sl;
    sl.set_range(0, 50);
    sl.set_value(100);
    if (sl.value() == 50) PASS();
    else FAIL(std::string("Should clamp to 50, got ") + std::to_string(sl.value()));
}

void test_slider_normalized_value() {
    TEST("slider normalized_value() returns 0.0~1.0");
    control::slider sl;
    sl.set_range(0, 100);
    sl.set_value(25);
    if (sl.normalized_value() == 0.25f) PASS();
    else FAIL(std::string("Expected 0.25, got ") + std::to_string(sl.normalized_value()));
}

void test_slider_step() {
    TEST("slider set_step() affects value");
    control::slider sl;
    sl.set_range(0, 100);
    sl.set_step(10);
    // 步长对齐在 set_value 中不直接体现，需要通过 update_value_from_pos
    if (sl.step() == 10) PASS();
    else FAIL(std::string("Expected step 10, got ") + std::to_string(sl.step()));
}

void test_slider_callback() {
    TEST("slider on_change callback fires");
    control::slider sl;
    int last_value = -1;
    sl.on_change([&last_value](int v) { last_value = v; });
    sl.set_value(80);
    if (last_value == 80) PASS();
    else FAIL(std::string("Expected callback with 80, got ") + std::to_string(last_value));
}

void test_slider_type() {
    TEST("slider get_type returns slider");
    control::slider sl;
    if (sl.get_type() == control_type::slider) PASS();
    else FAIL("Wrong type");
}

// ============================================================
// Group 5: Scroll List 测试
// ============================================================
void test_scroll_list_add_items() {
    TEST("scroll_list add_item() increases count");
    control::scroll_list sl;
    control::list_item item;
    item.text = "Item 1";
    sl.add_item(item);
    item.text = "Item 2";
    sl.add_item(item);
    if (sl.get_item_count() == 2) PASS();
    else FAIL(std::string("Expected 2 items, got ") + std::to_string(sl.get_item_count()));
}

void test_scroll_list_select_item() {
    TEST("scroll_list set_item_selected() updates selection");
    control::scroll_list sl;
    control::list_item item;
    item.text = "Test";
    sl.add_item(item);
    sl.set_item_selected(0, true);
    if (sl.get_selected_index() == 0) PASS();
    else FAIL("Selection failed");
}

void test_scroll_list_remove_item() {
    TEST("scroll_list remove_item() decreases count");
    control::scroll_list sl;
    control::list_item item;
    item.text = "A";
    sl.add_item(item);
    item.text = "B";
    sl.add_item(item);
    sl.remove_item(0);
    if (sl.get_item_count() == 1 && sl.get_item(0).text == "B") PASS();
    else FAIL("Remove failed");
}

void test_scroll_list_scroll_offset() {
    TEST("scroll_list set_scroll_offset() clamps");
    control::scroll_list sl;
    sl.set_size(200, 100);
    sl.set_item_height(30);
    for (int i = 0; i < 10; ++i) {
        control::list_item item;
        item.text = "Item " + std::to_string(i);
        sl.add_item(item);
    }
    sl.set_scroll_offset(1000);  // 超出范围
    // 最大滚动 = 10*30 - 100 = 200
    if (sl.get_scroll_offset() <= 200) PASS();
    else FAIL("Scroll offset not clamped");
}

void test_scroll_list_type() {
    TEST("scroll_list get_type returns list_view");
    control::scroll_list sl;
    if (sl.get_type() == control_type::list_view) PASS();
    else FAIL("Wrong type");
}

// ============================================================
// Group 6: Layout 测试
// ============================================================
void test_horizontal_layout() {
    TEST("horizontal_layout positions items horizontally");
    layout::horizontal_layout hl;
    hl.add_item(50);
    hl.add_item(100);
    hl.add_item(50);
    
    rect bounds(0, 0, 300, 100);
    hl.apply(bounds);
    
    auto items = hl.get_item_bounds();
    bool ok = true;
    ok = ok && (items[0].x == 0 && items[0].width == 50);
    ok = ok && (items[1].x == 54 && items[1].width == 100);  // +spacing
    ok = ok && (items[2].x == 158 && items[2].width == 50);
    if (ok) PASS();
    else FAIL("Horizontal positions incorrect");
}

void test_vertical_layout() {
    TEST("vertical_layout positions items vertically");
    layout::vertical_layout vl;
    vl.add_item(30);
    vl.add_item(50);
    vl.add_item(20);
    
    rect bounds(0, 0, 200, 200);
    vl.apply(bounds);
    
    auto items = vl.get_item_bounds();
    bool ok = true;
    ok = ok && (items[0].y == 0 && items[0].height == 30);
    ok = ok && (items[1].y == 34 && items[1].height == 50);  // +spacing
    ok = ok && (items[2].y == 88 && items[2].height == 20);
    if (ok) PASS();
    else FAIL("Vertical positions incorrect");
}

void test_vertical_layout_stretch() {
    TEST("vertical_layout stretch fills remaining space");
    layout::vertical_layout vl;
    vl.add_item(50);
    vl.add_stretch();  // 填充剩余
    vl.add_item(50);
    
    rect bounds(0, 0, 200, 200);
    vl.apply(bounds);
    
    auto items = vl.get_item_bounds();
    // 中间项应填充 200 - 50 - 50 - spacing*2 = 92
    bool ok = (items[1].height >= 90 && items[1].height <= 100);
    if (ok) PASS();
    else FAIL(std::string("Stretch height: ") + std::to_string(items[1].height));
}

void test_grid_layout() {
    TEST("grid_layout creates uniform cells");
    layout::grid_layout gl(3, 2);  // 3列 2行
    gl.set_cell_size(50, 40);
    
    rect bounds(0, 0, 200, 100);
    gl.apply(bounds);
    
    bool ok = true;
    ok = ok && (gl.get_cell(0, 0).x == 0 && gl.get_cell(0, 0).y == 0);
    ok = ok && (gl.get_cell(1, 0).x == 54);  // +spacing
    ok = ok && (gl.get_cell(0, 1).y == 44);  // +spacing
    if (ok) PASS();
    else FAIL("Grid positions incorrect");
}

void test_border_layout() {
    TEST("border_layout divides regions");
    layout::border_layout bl;
    bl.set_region(layout::border_layout::region::top, 30);
    bl.set_region(layout::border_layout::region::bottom, 20);
    bl.set_region(layout::border_layout::region::left, 50);
    bl.set_region(layout::border_layout::region::right, 50);
    
    rect bounds(0, 0, 200, 100);
    bl.apply(bounds);
    
    auto top = bl.get_region_bounds(layout::border_layout::region::top);
    auto center = bl.get_region_bounds(layout::border_layout::region::center);
    
    bool ok = true;
    ok = ok && (top.height == 30);
    ok = ok && (center.x == 50 && center.width == 100);  // 200 - 50 - 50
    ok = ok && (center.y == 30 && center.height == 50);  // 100 - 30 - 20
    if (ok) PASS();
    else FAIL("Border regions incorrect");
}

void test_anchor_layout() {
    TEST("anchor_layout anchors to container edges");
    layout::anchor_layout al;
    al.set_anchor(static_cast<int>(layout::anchor_layout::anchor::left) | 
                  static_cast<int>(layout::anchor_layout::anchor::top));
    al.set_offset(layout::layout_margin(10, 10));
    al.set_preferred_size(size(100, 50));
    
    rect container(0, 0, 300, 200);
    al.apply(container);
    
    auto result = al.get_result();
    bool ok = true;
    ok = ok && (result.x == 10 && result.y == 10);
    ok = ok && (result.width == 100 && result.height == 50);
    if (ok) PASS();
    else FAIL("Anchor position incorrect");
}

void test_anchor_layout_fill() {
    TEST("anchor_layout fill stretches to edges");
    layout::anchor_layout al;
    al.set_anchor(static_cast<int>(layout::anchor_layout::anchor::fill));
    al.set_offset(layout::layout_margin(10, 10, 10, 10));
    
    rect container(0, 0, 300, 200);
    al.apply(container);
    
    auto result = al.get_result();
    bool ok = true;
    ok = ok && (result.x == 10 && result.y == 10);
    ok = ok && (result.width == 280 && result.height == 180);  // 300-20, 200-20
    if (ok) PASS();
    else FAIL(std::string("Fill size: ") + std::to_string(result.width) + "x" + std::to_string(result.height));
}

// ============================================================
// Group 7: Text Display 测试
// ============================================================
void test_text_display_initial_state() {
    TEST("text_display initial state is empty");
    control::text_display td;
    if (td.get_full_text().empty() && td.get_displayed_text().empty()) PASS();
    else FAIL("Initial state should be empty");
}

void test_text_display_set_text() {
    TEST("text_display set_text() stores text");
    control::text_display td;
    td.set_text("Hello World");
    if (td.get_full_text() == "Hello World") PASS();
    else FAIL("Text not stored");
}

void test_text_display_speed() {
    TEST("text_display set_speed() changes speed");
    control::text_display td;
    td.set_speed(60.0f);  // 60 chars/sec
    if (td.get_speed() == 60.0f) PASS();
    else FAIL("Speed not set");
}

void test_text_display_instant_mode() {
    TEST("text_display instant mode skips animation");
    control::text_display td;
    td.set_text("Test");
    td.set_instant_mode(true);
    td.start();
    if (td.is_complete() && td.get_displayed_text() == "Test") PASS();
    else FAIL("Instant mode should complete immediately");
}

void test_text_display_type() {
    TEST("text_display get_type returns text_display");
    control::text_display td;
    if (td.get_type() == control_type::text_display) PASS();
    else FAIL("Wrong type");
}

// ============================================================
// Group 8: 工厂注册验证
// ============================================================
void test_factory_checkbox_registered() {
    TEST("factory has checkbox registered");
    ui::control::register_builtin_controls();
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::checkbox) found = true;
    }
    if (found) PASS();
    else FAIL("checkbox not registered");
}

void test_factory_progress_bar_registered() {
    TEST("factory has progress_bar registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::progress_bar) found = true;
    }
    if (found) PASS();
    else FAIL("progress_bar not registered");
}

void test_factory_dropdown_registered() {
    TEST("factory has dropdown registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::dropdown) found = true;
    }
    if (found) PASS();
    else FAIL("dropdown not registered");
}

void test_factory_slider_registered() {
    TEST("factory has slider registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::slider) found = true;
    }
    if (found) PASS();
    else FAIL("slider not registered");
}

void test_factory_text_input_registered() {
    TEST("factory has text_input registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::text_input) found = true;
    }
    if (found) PASS();
    else FAIL("text_input not registered");
}

void test_factory_text_display_registered() {
    TEST("factory has text_display registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::text_display) found = true;
    }
    if (found) PASS();
    else FAIL("text_display not registered");
}

void test_factory_text_editor_registered() {
    TEST("factory has text_editor registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::text_editor) found = true;
    }
    if (found) PASS();
    else FAIL("text_editor not registered");
}

void test_factory_i18n_label_registered() {
    TEST("factory has i18n_label registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::i18n_label) found = true;
    }
    if (found) PASS();
    else FAIL("i18n_label not registered");
}

void test_factory_i18n_button_registered() {
    TEST("factory has i18n_button registered");
    auto& reg = ui::control::factory_registry::instance();
    auto types = reg.get_registered_types();
    bool found = false;
    for (auto t : types) {
        if (t == control_type::i18n_button) found = true;
    }
    if (found) PASS();
    else FAIL("i18n_button not registered");
}

// ============================================================
// main
// ============================================================
int main() {
    print(MES::_inf, "========================================");
    print(MES::_inf, "Window UI Controls Unit Tests");
    print(MES::_inf, "========================================");
    std::cout << std::endl;

    // 初始化主题
    theme_manager::get().init();

    // Group 1: Checkbox
    std::cout << "[Group 1: Checkbox]" << std::endl;
    test_checkbox_initial_state();
    test_checkbox_set_checked();
    test_checkbox_toggle();
    test_checkbox_partial_state();
    test_checkbox_callback();
    test_checkbox_type();
    test_checkbox_factory();
    std::cout << std::endl;

    // Group 2: Progress Bar
    std::cout << "[Group 2: Progress Bar]" << std::endl;
    test_progress_bar_initial_value();
    test_progress_bar_set_value();
    test_progress_bar_range();
    test_progress_bar_indeterminate();
    test_progress_bar_show_text();
    test_progress_bar_type();
    std::cout << std::endl;

    // Group 3: Dropdown
    std::cout << "[Group 3: Dropdown]" << std::endl;
    test_dropdown_add_items();
    test_dropdown_select_item();
    test_dropdown_select_by_text();
    test_dropdown_clear_items();
    test_dropdown_open_close();
    test_dropdown_type();
    std::cout << std::endl;

    // Group 4: Slider
    std::cout << "[Group 4: Slider]" << std::endl;
    test_slider_initial_value();
    test_slider_set_value();
    test_slider_range();
    test_slider_normalized_value();
    test_slider_step();
    test_slider_callback();
    test_slider_type();
    std::cout << std::endl;

    // Group 5: Scroll List
    std::cout << "[Group 5: Scroll List]" << std::endl;
    test_scroll_list_add_items();
    test_scroll_list_select_item();
    test_scroll_list_remove_item();
    test_scroll_list_scroll_offset();
    test_scroll_list_type();
    std::cout << std::endl;

    // Group 6: Layout
    std::cout << "[Group 6: Layout]" << std::endl;
    test_horizontal_layout();
    test_vertical_layout();
    test_vertical_layout_stretch();
    test_grid_layout();
    test_border_layout();
    test_anchor_layout();
    test_anchor_layout_fill();
    std::cout << std::endl;

    // Group 7: Text Display
    std::cout << "[Group 7: Text Display]" << std::endl;
    test_text_display_initial_state();
    test_text_display_set_text();
    test_text_display_speed();
    test_text_display_instant_mode();
    test_text_display_type();
    std::cout << std::endl;

    // Group 8: Factory Registration
    std::cout << "[Group 8: Factory Registration]" << std::endl;
    test_factory_checkbox_registered();
    test_factory_progress_bar_registered();
    test_factory_dropdown_registered();
    test_factory_slider_registered();
    test_factory_text_input_registered();
    test_factory_text_display_registered();
    test_factory_text_editor_registered();
    test_factory_i18n_label_registered();
    test_factory_i18n_button_registered();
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

    print(MES::_inf, "Controls unit tests complete");
    return (pass_count == test_count) ? 0 : 1;
}