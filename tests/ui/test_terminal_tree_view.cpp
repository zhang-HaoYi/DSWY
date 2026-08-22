/**
 * @file test_terminal_tree_view.cpp
 * @brief 终端 TreeView 控件测试（debug::test 框架重构版）
 *
 * 测试 tree_view_terminal 的节点管理、展开/折叠、选择、导航和渲染。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/control/tree_view_terminal.h"
#include "../../include/UI/Terminal/canvas.h"

#include <string>
#include <vector>

using namespace ui::terminal;

// ============================================================
// 辅助函数
// ============================================================

// 构建一个简单的树：
// root1 (id=1)
//   child1 (id=2)
//   child2 (id=3)
// root2 (id=4)
static void build_sample_tree(tree_view_terminal& tv) {
    tv.add_node(tree_view_node{1, -1, "根节点1", "📁", true, true, false});
    tv.add_node(tree_view_node{2, 1,  "子节点1", "📄", true, false, false});
    tv.add_node(tree_view_node{3, 1,  "子节点2", "📄", true, false, false});
    tv.add_node(tree_view_node{4, -1, "根节点2", "📁", true, true, false});
}

// ============================================================
// 测试用例
// ============================================================

// 1. 默认构造
DEBUG_TEST(tree_view, default_construct) {
    tree_view_terminal tv;
    DEBUG_EXPECT_EQ(tv.node_count(), 0);
    DEBUG_EXPECT_EQ(tv.get_highlight(), -1);
    DEBUG_EXPECT_FALSE(tv.is_multi_select());
}

// 2. 添加节点
DEBUG_TEST(tree_view, add_nodes) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根节点"});
    tv.add_node(tree_view_node{2, 1, "子节点"});

    DEBUG_EXPECT_EQ(tv.node_count(), 2);

    auto* node = tv.find_node(1);
    DEBUG_EXPECT_NE(node, nullptr);
    DEBUG_EXPECT_EQ(node->text, "根节点");
    DEBUG_EXPECT_EQ(node->depth, 0);

    auto* child = tv.find_node(2);
    DEBUG_EXPECT_NE(child, nullptr);
    DEBUG_EXPECT_EQ(child->depth, 1);
}

// 3. 批量添加
DEBUG_TEST(tree_view, batch_add) {
    tree_view_terminal tv;
    std::vector<tree_view_node> nodes = {
        {1, -1, "A"}, {2, 1, "A1"}, {3, 1, "A2"}
    };
    tv.add_nodes(nodes);
    DEBUG_EXPECT_EQ(tv.node_count(), 3);
}

// 4. 移除节点
DEBUG_TEST(tree_view, remove_node) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根"});
    tv.add_node(tree_view_node{2, 1, "子"});
    tv.add_node(tree_view_node{3, 1, "子2"});

    tv.remove_node(2);
    DEBUG_EXPECT_EQ(tv.node_count(), 2);
    DEBUG_EXPECT_TRUE(tv.find_node(2) == nullptr);
}

// 5. 清空
DEBUG_TEST(tree_view, clear) {
    tree_view_terminal tv;
    build_sample_tree(tv);
    tv.clear_nodes();
    DEBUG_EXPECT_EQ(tv.node_count(), 0);
    DEBUG_EXPECT_EQ(tv.get_highlight(), -1);
}

// 6. 展开/折叠
DEBUG_TEST(tree_view, expand_collapse) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根", "", true, false, false});  // 折叠
    tv.add_node(tree_view_node{2, 1, "子"});

    // 初始折叠
    DEBUG_EXPECT_FALSE(tv.is_expanded(1));

    // 展开
    tv.expand_node(1);
    DEBUG_EXPECT_TRUE(tv.is_expanded(1));

    // 折叠
    tv.collapse_node(1);
    DEBUG_EXPECT_FALSE(tv.is_expanded(1));
}

// 7. 切换展开/折叠
DEBUG_TEST(tree_view, toggle) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根", "", true, false, false});
    tv.add_node(tree_view_node{2, 1, "子"});

    tv.toggle_node(1);
    DEBUG_EXPECT_TRUE(tv.is_expanded(1));

    tv.toggle_node(1);
    DEBUG_EXPECT_FALSE(tv.is_expanded(1));
}

// 8. 展开全部/折叠全部
DEBUG_TEST(tree_view, expand_all) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根", "", true, false, false});
    tv.add_node(tree_view_node{2, 1, "子", "", true, false, false});
    tv.add_node(tree_view_node{3, 2, "孙", "", true, false, false});

    tv.expand_all();
    DEBUG_EXPECT_TRUE(tv.is_expanded(1));
    DEBUG_EXPECT_TRUE(tv.is_expanded(2));

    tv.collapse_all();
    DEBUG_EXPECT_FALSE(tv.is_expanded(1));
}

// 9. 单选
DEBUG_TEST(tree_view, single_select) {
    tree_view_terminal tv;
    build_sample_tree(tv);

    tv.select_node(2);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 2);

    tv.select_node(3);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 3);
}

// 10. 多选
DEBUG_TEST(tree_view, multi_select) {
    tree_view_terminal tv;
    tv.set_multi_select(true);
    build_sample_tree(tv);

    tv.select_node(2);
    tv.select_node(3);
    auto ids = tv.get_selected_ids();
    DEBUG_EXPECT_EQ(ids.size(), 2);
}

// 11. 键盘导航 — 上下
DEBUG_TEST(tree_view, keyboard_up_down) {
    tree_view_terminal tv;
    build_sample_tree(tv);

    // 选中根节点1
    tv.select_node(1);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 1);

    tv.handle_key(tree_view_terminal::KEY_DOWN);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 2);

    tv.handle_key(tree_view_terminal::KEY_DOWN);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 3);

    tv.handle_key(tree_view_terminal::KEY_DOWN);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 4);

    tv.handle_key(tree_view_terminal::KEY_UP);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 3);
}

// 12. 键盘导航 — 左右
DEBUG_TEST(tree_view, keyboard_left_right) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根", "", true, false, false});  // 折叠
    tv.add_node(tree_view_node{2, 1, "子"});

    tv.select_node(1);

    // RIGHT: 展开
    tv.handle_key(tree_view_terminal::KEY_RIGHT);
    DEBUG_EXPECT_TRUE(tv.is_expanded(1));

    // RIGHT: 移动到子节点
    tv.handle_key(tree_view_terminal::KEY_RIGHT);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 2);

    // LEFT: 回到父节点
    tv.handle_key(tree_view_terminal::KEY_LEFT);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 1);

    // LEFT: 折叠
    tv.handle_key(tree_view_terminal::KEY_LEFT);
    DEBUG_EXPECT_FALSE(tv.is_expanded(1));
}

// 13. HOME/END
DEBUG_TEST(tree_view, home_end) {
    tree_view_terminal tv;
    build_sample_tree(tv);

    tv.select_node(2);
    tv.handle_key(tree_view_terminal::KEY_HOME);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 1);

    tv.handle_key(tree_view_terminal::KEY_END);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 4);
}

// 14. ENTER 展开/折叠
DEBUG_TEST(tree_view, enter_toggle) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根", "", true, false, false});  // 折叠
    tv.add_node(tree_view_node{2, 1, "子"});

    tv.select_node(1);
    tv.handle_key(tree_view_terminal::KEY_ENTER);
    DEBUG_EXPECT_TRUE(tv.is_expanded(1));
}

// 15. 空格选中
DEBUG_TEST(tree_view, space_select) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根"});

    tv.set_highlight(1);
    bool selected = tv.handle_key(' ');
    DEBUG_EXPECT_TRUE(selected);
    DEBUG_EXPECT_EQ(tv.get_selected_id(), 1);
}

// 16. 回调
DEBUG_TEST(tree_view, callbacks) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根", "", true, false, false});
    tv.add_node(tree_view_node{2, 1, "子"});

    int selected_id = -1;
    tv.set_on_select([&](int id) { selected_id = id; });

    int toggled_id = -1;
    bool toggled_state = false;
    tv.set_on_toggle([&](int id, bool expanded) {
        toggled_id = id;
        toggled_state = expanded;
    });

    tv.set_highlight(1);
    tv.handle_key(' ');
    DEBUG_EXPECT_EQ(selected_id, 1);

    tv.handle_key(tree_view_terminal::KEY_ENTER);
    DEBUG_EXPECT_EQ(toggled_id, 1);
    DEBUG_EXPECT_TRUE(toggled_state);
}

// 17. 画布渲染
DEBUG_TEST(tree_view, render) {
    tree_view_terminal tv;
    build_sample_tree(tv);

    canvas cvs(30, 10);
    tv.render(cvs, rect{0, 0, 30, 10});

    // 至少渲染了内容
    bool has_content = false;
    for (int y = 0; y < 10; ++y)
        for (int x = 0; x < 30; ++x)
            if (cvs.get_cell(x, y).character != U' ')
                has_content = true;
    DEBUG_EXPECT_TRUE(has_content);
}

// 18. 深度计算
DEBUG_TEST(tree_view, depth) {
    tree_view_terminal tv;
    tv.add_node(tree_view_node{1, -1, "根"});
    tv.add_node(tree_view_node{2, 1, "子"});
    tv.add_node(tree_view_node{3, 2, "孙"});

    DEBUG_EXPECT_EQ(tv.find_node(1)->depth, 0);
    DEBUG_EXPECT_EQ(tv.find_node(2)->depth, 1);
    DEBUG_EXPECT_EQ(tv.find_node(3)->depth, 2);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}