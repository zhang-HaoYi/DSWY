/**
 * @file test_terminal_list_view.cpp
 * @brief 终端 ListView 控件测试（debug::test 框架重构版）
 *
 * 测试 list_view 的项管理、选择、滚动、渲染和键盘事件处理。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/control/list_view.h"
#include "../../include/UI/Terminal/canvas.h"

#include <string>
#include <vector>

using namespace ui::terminal;

// ============================================================
// 测试用例
// ============================================================

// 1. 默认构造
DEBUG_TEST(list_view, default_construct) {
    list_view lv;
    DEBUG_EXPECT_TRUE(lv.item_count() == 0);
    DEBUG_EXPECT_TRUE(lv.is_empty());
    DEBUG_EXPECT_FALSE(lv.is_multi_select());
    DEBUG_EXPECT_EQ(lv.get_highlight(), 0);
}

// 2. 添加项
DEBUG_TEST(list_view, add_items) {
    list_view lv;
    lv.add_item(list_view_item(1, "第一项"));
    lv.add_item(list_view_item(2, "第二项"));
    lv.add_item(list_view_item(3, "第三项"));

    DEBUG_EXPECT_EQ(lv.item_count(), 3);

    const auto* item = lv.get_item(1);
    DEBUG_EXPECT_NE(item, nullptr);
    DEBUG_EXPECT_EQ(item->id, 2);
    DEBUG_EXPECT_EQ(item->text, "第二项");
}

// 3. 批量添加
DEBUG_TEST(list_view, add_items_batch) {
    list_view lv;
    std::vector<list_view_item> items = {
        list_view_item(1, "A"),
        list_view_item(2, "B"),
        list_view_item(3, "C")
    };
    lv.add_items(items);
    DEBUG_EXPECT_EQ(lv.item_count(), 3);
}

// 4. 插入项
DEBUG_TEST(list_view, insert_item) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(3, "C"));
    lv.insert_item(1, list_view_item(2, "B"));

    DEBUG_EXPECT_EQ(lv.item_count(), 3);
    const auto* item = lv.get_item(1);
    DEBUG_EXPECT_NE(item, nullptr);
    DEBUG_EXPECT_EQ(item->id, 2);
    DEBUG_EXPECT_EQ(item->text, "B");
}

// 5. 移除项
DEBUG_TEST(list_view, remove_item) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.add_item(list_view_item(3, "C"));

    lv.remove_item(1);
    DEBUG_EXPECT_EQ(lv.item_count(), 2);
    const auto* item = lv.get_item(1);
    DEBUG_EXPECT_NE(item, nullptr);
    DEBUG_EXPECT_EQ(item->id, 3);
}

// 6. 清空
DEBUG_TEST(list_view, clear) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.clear_items();
    DEBUG_EXPECT_TRUE(lv.is_empty());
    DEBUG_EXPECT_EQ(lv.item_count(), 0);
}

// 7. 单选
DEBUG_TEST(list_view, single_select) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.add_item(list_view_item(3, "C"));

    lv.select_item(2);
    DEBUG_EXPECT_EQ(lv.get_selected_id(), 2);

    lv.select_item(3);
    DEBUG_EXPECT_EQ(lv.get_selected_id(), 3);
    DEBUG_EXPECT_EQ(lv.selected_count(), 1);
}

// 8. 多选
DEBUG_TEST(list_view, multi_select) {
    list_view lv;
    lv.set_multi_select(true);
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.add_item(list_view_item(3, "C"));

    lv.select_item(1);
    lv.select_item(3);
    DEBUG_EXPECT_EQ(lv.selected_count(), 2);

    auto ids = lv.get_selected_ids();
    DEBUG_EXPECT_EQ(ids.size(), 2);
}

// 9. 切换选中
DEBUG_TEST(list_view, toggle_select) {
    list_view lv;
    lv.set_multi_select(true);
    lv.add_item(list_view_item(1, "A"));

    lv.toggle_select(1);
    DEBUG_EXPECT_EQ(lv.get_selected_id(), 1);

    lv.toggle_select(1);
    DEBUG_EXPECT_TRUE(lv.get_selected_id() == -1 || lv.selected_count() == 0);
}

// 10. 全选/取消全选
DEBUG_TEST(list_view, select_all) {
    list_view lv;
    lv.set_multi_select(true);
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.add_item(list_view_item(3, "C"));

    lv.select_all();
    DEBUG_EXPECT_EQ(lv.selected_count(), 3);

    lv.deselect_all();
    DEBUG_EXPECT_EQ(lv.selected_count(), 0);
}

// 11. 高亮设置
DEBUG_TEST(list_view, highlight) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.add_item(list_view_item(3, "C"));

    lv.set_highlight(1);
    DEBUG_EXPECT_EQ(lv.get_highlight(), 1);
}

// 12. 键盘导航
DEBUG_TEST(list_view, keyboard_nav) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.add_item(list_view_item(3, "C"));

    // 初始高亮为 0
    lv.handle_key(list_view::KEY_DOWN);
    DEBUG_EXPECT_EQ(lv.get_highlight(), 1);

    lv.handle_key(list_view::KEY_DOWN);
    DEBUG_EXPECT_EQ(lv.get_highlight(), 2);

    lv.handle_key(list_view::KEY_UP);
    DEBUG_EXPECT_EQ(lv.get_highlight(), 1);
}

// 13. HOME/END 导航
DEBUG_TEST(list_view, home_end) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));
    lv.add_item(list_view_item(3, "C"));

    lv.handle_key(list_view::KEY_HOME);
    DEBUG_EXPECT_EQ(lv.get_highlight(), 0);

    lv.handle_key(list_view::KEY_END);
    DEBUG_EXPECT_EQ(lv.get_highlight(), 2);
}

// 14. ENTER 选中
DEBUG_TEST(list_view, enter_select) {
    list_view lv;
    lv.add_item(list_view_item(1, "A"));
    lv.add_item(list_view_item(2, "B"));

    lv.handle_key(list_view::KEY_DOWN);
    bool selected = lv.handle_key(list_view::KEY_ENTER);
    DEBUG_EXPECT_TRUE(selected);
    DEBUG_EXPECT_EQ(lv.get_selected_id(), 2);
}

// 15. 禁用项
DEBUG_TEST(list_view, disabled_item) {
    list_view lv;
    lv.add_item(list_view_item(1, "A", true));
    lv.add_item(list_view_item(2, "B", false));  // 禁用
    lv.add_item(list_view_item(3, "C", true));

    // 尝试选中禁用项
    lv.set_highlight(1);
    bool selected = lv.handle_key(' ');
    DEBUG_EXPECT_FALSE(selected);
}

// 16. 画布渲染
DEBUG_TEST(list_view, render) {
    list_view lv;
    lv.add_item(list_view_item(1, "第一项"));
    lv.add_item(list_view_item(2, "第二项"));
    lv.add_item(list_view_item(3, "第三项"));

    canvas cvs(20, 5);
    lv.render(cvs, rect{0, 0, 20, 5});

    // 至少渲染了内容
    bool has_content = false;
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 20; ++x)
            if (cvs.get_cell(x, y).character != U' ')
                has_content = true;
    DEBUG_EXPECT_TRUE(has_content);
}

// 17. 自定义渲染器
DEBUG_TEST(list_view, custom_renderer) {
    list_view lv;
    lv.add_item(list_view_item(1, "自定义"));

    bool renderer_called = false;
    lv.set_item_renderer([&](canvas&, const rect&, const list_view_item&, bool) {
        renderer_called = true;
    });

    canvas cvs(20, 3);
    lv.render(cvs, rect{0, 0, 20, 3});
    DEBUG_EXPECT_TRUE(renderer_called);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}