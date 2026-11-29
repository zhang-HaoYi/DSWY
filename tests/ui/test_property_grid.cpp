/**
 * @file test_property_grid.cpp
 * @brief property_grid 属性表格控件单元测试（T2 反哺入库）
 *
 * 覆盖（Q2 裁定的四项 + 事件路径佐证）：
 * 1. 可见列表 DFS / 展开折叠 / 同级 sort_order / 层级查询
 * 2. 回声安全：程序化 set_row_value / set_row_label / select_row / expand_row
 *    不触发 on_value_changed / on_value_commit（用户点击路径则正常触发）
 * 3. 底部按钮组使能随选中联动，禁用时 invoke_action 不回调
 * 4. remove_row 递归删除子孙行 + 选中行被删清选中
 * 5. 点击行触发选中（事件契约：命中行 → 选中 → on_select）
 *
 * 使用 debug::test 框架，无需图形窗口（render 未调用，仅事件路径）。
 */

// 本测试自带 main，不走 SDL 主循环：
// property_grid.h → control/text_input.h → <SDL2/SDL.h> 会把 main 重命名为 SDL_main，
// 而本目标未链接 SDL2main（见 tests/ui/CMakeLists.txt 既有配方），故先声明 SDL_MAIN_HANDLED
// 抑制该宏，保留原生 main 入口。
#define SDL_MAIN_HANDLED

#include <debug/test.hpp>

#include "UI/Window/control/model/property_grid.h"

#include <string>
#include <vector>

using namespace ui;
using namespace ui::control;

namespace {

// 行几何：默认 bounds(0,0,400,300)、row_height=26、toolbar 可见(34)
// → content = (0,0,392,266)，label_width 自动 = max(96, 400/2) = 200
// → 值列起点 x = 204
constexpr int kBoundsW = 400;
constexpr int kBoundsH = 300;
constexpr int kRowH    = 26;
constexpr int kValueX  = 204;

property_row make_row(const std::string& label, int parent = -1,
                      property_row_kind kind = property_row_kind::label) {
    property_row r;
    r.label = label;
    r.parent_id = parent;
    r.kind = kind;
    return r;
}

property_row make_group(const std::string& label, int parent = -1) {
    property_row r = make_row(label, parent);
    r.is_group = true;
    r.kind = property_row_kind::none;
    return r;
}

// handle_event 取左值引用 → 临时事件经此转发
bool send(property_grid& g, ui_event e) { return g.handle_event(e); }

// 主题未 init 时 theme_manager::palette() 会越界（控件布局/配色要读调色板）
void ensure_theme() { theme_manager::get().init(); }

// DEBUG_EXPECT_EQ 以 const auto& 接参：不能直接对「临时 vector 的元素」断言（悬垂），
// 先落到具名局部变量
std::vector<int> kids_of(const property_grid& g, int row_id) { return g.child_ids(row_id); }

} // namespace

// ============================================================
// 1. 可见列表 DFS / 展开折叠 / sort_order / 层级查询
// ============================================================
DEBUG_TEST(property_grid, visible_list_dfs_and_expand_collapse) {
    ensure_theme();
    property_grid g;
    g.set_bounds(rect(0, 0, kBoundsW, kBoundsH));

    property_row global = make_group("Global Options");
    const int r_global = g.add_row(global);
    DEBUG_EXPECT_TRUE(r_global > 0);

    const int r_fixed = g.add_row(make_row("Fixed Frame", r_global));
    property_row alpha = make_row("Alpha", r_global, property_row_kind::spinbox);
    alpha.value = property_value::make_real(0.7);
    const int r_alpha = g.add_row(alpha);

    const int r_map = g.add_row(make_group("Map"));
    const int r_topic = g.add_row(make_row("Topic", r_map, property_row_kind::dropdown));

    DEBUG_EXPECT_EQ(static_cast<int>(g.row_count()), 5);

    // 层级查询
    DEBUG_EXPECT_EQ(g.parent_of(r_fixed), r_global);
    DEBUG_EXPECT_EQ(g.depth_of(r_fixed), 1);
    DEBUG_EXPECT_EQ(g.depth_of(r_global), 0);
    DEBUG_EXPECT_TRUE(g.has_children(r_global));
    DEBUG_EXPECT_FALSE(g.has_children(r_fixed));
    DEBUG_EXPECT_TRUE(g.find_row(9999) == nullptr);

    // 非法父行 → -1
    property_row orphan = make_row("Orphan", 9999);
    DEBUG_EXPECT_EQ(g.add_row(orphan), -1);

    // 全折叠（默认）：只可见两个根
    DEBUG_EXPECT_EQ(g.visible_row_count(), 2);
    {
        std::vector<int> v = g.visible_row_ids();
        DEBUG_EXPECT_EQ(static_cast<int>(v.size()), 2);
        DEBUG_EXPECT_EQ(v[0], r_global);
        DEBUG_EXPECT_EQ(v[1], r_map);
    }

    // 展开一个根：DFS 父在前
    g.expand_row(r_global);
    DEBUG_EXPECT_EQ(g.visible_row_count(), 4);
    {
        std::vector<int> v = g.visible_row_ids();
        DEBUG_EXPECT_EQ(v[0], r_global);
        DEBUG_EXPECT_EQ(v[1], r_fixed);
        DEBUG_EXPECT_EQ(v[2], r_alpha);
        DEBUG_EXPECT_EQ(v[3], r_map);
    }
    DEBUG_EXPECT_TRUE(g.is_expanded(r_global));

    // 展开全部
    g.expand_all();
    DEBUG_EXPECT_EQ(g.visible_row_count(), 5);
    {
        std::vector<int> v = g.visible_row_ids();
        DEBUG_EXPECT_EQ(v[4], r_topic);
    }

    // 折叠父行 → 子树整体不可见（展开态保留）
    g.collapse_row(r_global);
    DEBUG_EXPECT_EQ(g.visible_row_count(), 3);   // global, map, topic
    DEBUG_EXPECT_FALSE(g.is_expanded(r_global));
    g.expand_row(r_global);
    DEBUG_EXPECT_EQ(g.visible_row_count(), 5);

    // 同级 sort_order（升序，稳定）
    {
        std::vector<int> k = kids_of(g, r_global);
        DEBUG_EXPECT_EQ(static_cast<int>(k.size()), 2);
        DEBUG_EXPECT_EQ(k[0], r_fixed);
        DEBUG_EXPECT_EQ(k[1], r_alpha);
    }
    g.find_row(r_alpha)->sort_order = -1;
    g.expand_all();                               // 触发可见列表重建
    {
        std::vector<int> k = kids_of(g, r_global);
        DEBUG_EXPECT_EQ(k[0], r_alpha);
        DEBUG_EXPECT_EQ(k[1], r_fixed);
    }
    {
        std::vector<int> v = g.visible_row_ids();
        DEBUG_EXPECT_EQ(v[1], r_alpha);
        DEBUG_EXPECT_EQ(v[2], r_fixed);
    }

    // toggle / collapse_all
    g.toggle_row(r_map);
    DEBUG_EXPECT_FALSE(g.is_expanded(r_map));
    g.collapse_all();
    DEBUG_EXPECT_EQ(g.visible_row_count(), 2);
}

// ============================================================
// 2. 回声安全：程序化写值不触发回调，用户点击路径正常触发
// ============================================================
DEBUG_TEST(property_grid, set_row_value_is_echo_safe) {
    ensure_theme();
    property_grid g;
    g.set_bounds(rect(0, 0, kBoundsW, kBoundsH));

    property_row r = make_row("Default Light", -1, property_row_kind::checkbox);
    r.value = property_value::make_boolean(false);
    const int id = g.add_row(r);
    DEBUG_EXPECT_TRUE(id > 0);

    int changed = 0;
    int commit  = 0;
    g.set_on_value_changed([&](int, const property_value&) { ++changed; });
    g.set_on_value_commit([&](int, const property_value&)  { ++commit; });

    // 用户路径（正控制）：点击值列复选框 → toggles → changed 各触发一次
    // 首次鼠标事件触发编辑器懒创建（handle_event → layout_editors）
    send(g, ui_event::mouse_move(10, 10));
    send(g, ui_event::mouse_down(kValueX + 6, 13, 1));
    send(g, ui_event::mouse_up(kValueX + 6, 13, 1));
    DEBUG_EXPECT_EQ(changed, 1);
    DEBUG_EXPECT_EQ(commit, 1);
    DEBUG_EXPECT_TRUE(g.get_row_value(id).as_boolean());

    // 程序化回声安全：不触发任何回调
    g.set_row_value(id, property_value::make_boolean(false));
    DEBUG_EXPECT_EQ(changed, 1);
    DEBUG_EXPECT_EQ(commit, 1);
    DEBUG_EXPECT_FALSE(g.get_row_value(id).as_boolean());

    // 值相同 → no-op，返回 false
    DEBUG_EXPECT_FALSE(g.set_row_value(id, property_value::make_boolean(false)));

    // 其余程序化接口同样不回调
    g.set_row_label(id, "Renamed");
    g.select_row(id);
    g.expand_row(id);
    g.set_row_enabled(id, false);
    g.set_row_enabled(id, true);
    DEBUG_EXPECT_EQ(changed, 1);
    DEBUG_EXPECT_EQ(commit, 1);

    // 行不存在 → 安全回落
    DEBUG_EXPECT_TRUE(g.get_row_value(9999).is_none());
    DEBUG_EXPECT_FALSE(g.set_row_value(9999, property_value::make_boolean(true)));
}

// ============================================================
// 3. 底部按钮组使能随选中联动
// ============================================================
DEBUG_TEST(property_grid, toolbar_button_enable_linkage) {
    ensure_theme();
    property_grid g;
    g.set_bounds(rect(0, 0, kBoundsW, kBoundsH));
    const int id = g.add_row(make_row("Display"));

    // 初始（无选中）：Add 可用，其余禁用
    DEBUG_EXPECT_TRUE(g.button_enabled(property_grid_button::add));
    DEBUG_EXPECT_FALSE(g.button_enabled(property_grid_button::duplicate));
    DEBUG_EXPECT_FALSE(g.button_enabled(property_grid_button::remove));
    DEBUG_EXPECT_FALSE(g.button_enabled(property_grid_button::rename));

    int dup_calls = 0;
    int rem_calls = 0;
    g.set_on_duplicate([&](int) { ++dup_calls; });
    g.set_on_remove([&](int)    { ++rem_calls; });

    // 禁用态 invoke_action：直接返回，不回调
    g.invoke_action(property_grid_button::duplicate);
    g.invoke_action(property_grid_button::remove);
    DEBUG_EXPECT_EQ(dup_calls, 0);
    DEBUG_EXPECT_EQ(rem_calls, 0);

    // 选中后：四按钮全可用
    g.select_row(id);
    DEBUG_EXPECT_TRUE(g.button_enabled(property_grid_button::add));
    DEBUG_EXPECT_TRUE(g.button_enabled(property_grid_button::duplicate));
    DEBUG_EXPECT_TRUE(g.button_enabled(property_grid_button::remove));
    DEBUG_EXPECT_TRUE(g.button_enabled(property_grid_button::rename));

    g.invoke_action(property_grid_button::duplicate);
    DEBUG_EXPECT_EQ(dup_calls, 1);

    // 清除选中 → 联动回到禁用，invoke 不再回调
    g.clear_selection();
    DEBUG_EXPECT_FALSE(g.button_enabled(property_grid_button::duplicate));
    g.invoke_action(property_grid_button::duplicate);
    DEBUG_EXPECT_EQ(dup_calls, 1);

    // Add 恒可用：无选中时回调参数为 -1（加到根级）
    int add_sel = -99;
    g.set_on_add([&](int selected) { add_sel = selected; });
    g.invoke_action(property_grid_button::add);
    DEBUG_EXPECT_EQ(add_sel, -1);

    // 选中行被 remove_row 删除 → 联动回禁用
    g.select_row(id);
    DEBUG_EXPECT_TRUE(g.remove_row(id));
    DEBUG_EXPECT_FALSE(g.button_enabled(property_grid_button::remove));
}

// ============================================================
// 4. remove_row 递归删除子孙行
// ============================================================
DEBUG_TEST(property_grid, remove_row_is_recursive) {
    ensure_theme();
    property_grid g;
    g.set_bounds(rect(0, 0, kBoundsW, kBoundsH));

    const int r_map    = g.add_row(make_group("Map"));
    const int r_topic  = g.add_row(make_row("Topic", r_map, property_row_kind::dropdown));
    const int r_name   = g.add_row(make_row("Name", r_topic));
    const int r_laser  = g.add_row(make_row("Laser"));
    g.expand_all();

    DEBUG_EXPECT_EQ(static_cast<int>(g.row_count()), 4);
    DEBUG_EXPECT_EQ(g.visible_row_count(), 4);

    g.select_row(r_topic);
    DEBUG_EXPECT_EQ(g.selected_row_id(), r_topic);

    DEBUG_EXPECT_TRUE(g.remove_row(r_topic));
    DEBUG_EXPECT_EQ(static_cast<int>(g.row_count()), 2);      // 孙子行一并删除
    DEBUG_EXPECT_TRUE(g.find_row(r_map) != nullptr);
    DEBUG_EXPECT_TRUE(g.find_row(r_topic) == nullptr);
    DEBUG_EXPECT_TRUE(g.find_row(r_name) == nullptr);
    DEBUG_EXPECT_TRUE(g.find_row(r_laser) != nullptr);
    DEBUG_EXPECT_EQ(g.selected_row_id(), -1);                 // 选中行被删 → 清选中
    DEBUG_EXPECT_EQ(g.visible_row_count(), 2);

    // 不存在的行 → false
    DEBUG_EXPECT_FALSE(g.remove_row(r_topic));

    // 删除根行 → 子树全清
    DEBUG_EXPECT_TRUE(g.remove_row(r_map));
    DEBUG_EXPECT_EQ(static_cast<int>(g.row_count()), 1);
    DEBUG_EXPECT_EQ(g.visible_row_count(), 1);

    // clear_rows 全清
    g.clear_rows();
    DEBUG_EXPECT_EQ(static_cast<int>(g.row_count()), 0);
    DEBUG_EXPECT_EQ(g.visible_row_count(), 0);
    DEBUG_EXPECT_EQ(g.selected_row_id(), -1);
}

// ============================================================
// 5. 点击行 → 选中 + on_select（事件契约）
// ============================================================
DEBUG_TEST(property_grid, click_row_selects_and_fires_on_select) {
    ensure_theme();
    property_grid g;
    g.set_bounds(rect(0, 0, kBoundsW, kBoundsH));
    const int a = g.add_row(make_row("First"));
    const int b = g.add_row(make_row("Second"));

    int selects = 0;
    int last    = -1;
    g.set_on_select([&](int id) { ++selects; last = id; });

    // 点第 2 行（行 1 的中点 y=39，左列标签区）
    send(g, ui_event::mouse_down(10, kRowH + 13, 1));
    DEBUG_EXPECT_EQ(g.selected_row_id(), b);
    DEBUG_EXPECT_EQ(selects, 1);
    DEBUG_EXPECT_EQ(last, b);
    send(g, ui_event::mouse_up(10, kRowH + 13, 1));

    // 再点同一行：选中不变 → 不重复回调
    send(g, ui_event::mouse_down(10, kRowH + 13, 1));
    DEBUG_EXPECT_EQ(selects, 1);

    // 点第 1 行
    send(g, ui_event::mouse_down(10, 13, 1));
    DEBUG_EXPECT_EQ(g.selected_row_id(), a);
    DEBUG_EXPECT_EQ(selects, 2);

    // 滚轮：行区消费并滚动（control_base 无 mouse_wheel 分支，靠整体覆盖）
    send(g, ui_event::mouse_wheel(10, 13, 0, 1));
    DEBUG_EXPECT_EQ(g.scroll_offset(), 0);          // 内容不足一屏，clamp 到 0

    // 程序化选中不触发 on_select
    g.select_row(b);
    DEBUG_EXPECT_EQ(selects, 2);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
