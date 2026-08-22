/// @file test_terminal_html.cpp
/// @brief 终端 UI HTML 控件文本解析测试
///
/// 验证 ui::terminal::html 模块：把编写为 <window>/<terminal> 的控件文本
/// 解析为终端控件树，渲染到画布，并进行焦点导航与按键交互。
/// 同时验证需求：允许把编写为 window 的布局解析为终端 UI。

#include <debug/test.hpp>
#include <UI/Terminal/html/terminal_html.h>
#include <UI/Terminal/control/widget.h>
#include <UI/Terminal/control/widgets.h>
#include <UI/Terminal/canvas.h>

#include <string>
#include <memory>

using namespace ui::terminal;
using namespace ui::terminal::html;
using namespace ui::widget;

// =============================================================================
// 基础加载
// =============================================================================

DEBUG_TEST(terminal_html, load_window_written_layout_as_terminal) {
    // 编写为 <window> 的布局，显式解析为终端 UI（需求：window 控件 -> 终端）
    const char* html = R"(
        <window width="100" height="30">
            <panel id="main" title="主面板">
                <button id="btn_ok" text="确定" x="2" y="2" width="10" height="3"/>
                <label id="lbl" text="提示信息" x="2" y="6" width="20" height="1"/>
            </panel>
        </window>
    )";
    auto result = load_terminal(html, ui_target::terminal);
    DEBUG_ASSERT_TRUE(result.ok());

    const terminal_document& doc = result.value();
    DEBUG_EXPECT_EQ(doc.width, 100);
    DEBUG_EXPECT_EQ(doc.height, 30);
    DEBUG_ASSERT_NE(doc.root, nullptr);

    // 根控件是 panel
    auto root_panel = std::dynamic_pointer_cast<terminal_panel>(doc.root);
    DEBUG_ASSERT_NE(root_panel, nullptr);

    // 子控件（main panel + btn + label）可通过名称查找
    auto* main_panel = doc.find_as<terminal_panel>("main");
    DEBUG_ASSERT_NE(main_panel, nullptr);
    DEBUG_EXPECT_STREQ(main_panel->title().c_str(), "主面板");

    auto* btn = doc.find_as<terminal_button>("btn_ok");
    DEBUG_ASSERT_NE(btn, nullptr);
    DEBUG_EXPECT_STREQ(btn->get_text().c_str(), "确定");
    DEBUG_EXPECT_EQ(btn->get_bounds().x, 2);
    DEBUG_EXPECT_EQ(btn->get_bounds().y, 2);

    auto* lbl = doc.find_as<terminal_label>("lbl");
    DEBUG_ASSERT_NE(lbl, nullptr);
    DEBUG_EXPECT_STREQ(lbl->get_text().c_str(), "提示信息");
}

DEBUG_TEST(terminal_html, load_terminal_root) {
    const char* html = R"(
        <terminal width="80" height="24" theme="ocean">
            <status-bar id="sb" text="就绪"/>
        </terminal>
    )";
    auto result = load_terminal(html);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().width, 80);
    DEBUG_EXPECT_EQ(result.value().height, 24);
    // 主题已切换
    DEBUG_EXPECT_STREQ(terminal_theme_manager::instance().name().c_str(), "ocean");
    // 恢复默认主题，避免影响其他测试
    terminal_theme_manager::instance().set_theme(terminal_palette::opencode());

    auto* sb = result.value().find_as<terminal_status_bar>("sb");
    DEBUG_ASSERT_NE(sb, nullptr);
    DEBUG_EXPECT_STREQ(sb->get_text().c_str(), "就绪");
}

// =============================================================================
// 控件属性解析
// =============================================================================

DEBUG_TEST(terminal_html, widget_attributes) {
    const char* html = R"(
        <terminal width="80" height="24">
            <checkbox id="cb" text="启用" checked="true"/>
            <slider id="sl" min="0" max="100" value="40" step="5"/>
            <progress-bar id="pb" value="70"/>
            <dropdown id="dd" items="选项A,选项B,选项C" selected="1"/>
            <text-input id="ti" value="hello" placeholder="输入..."/>
        </terminal>
    )";
    auto result = load_terminal(html);
    DEBUG_ASSERT_TRUE(result.ok());
    const terminal_document& doc = result.value();

    auto* cb = doc.find_as<terminal_checkbox>("cb");
    DEBUG_ASSERT_NE(cb, nullptr);
    DEBUG_EXPECT_TRUE(cb->is_checked());

    auto* sl = doc.find_as<terminal_slider>("sl");
    DEBUG_ASSERT_NE(sl, nullptr);
    DEBUG_EXPECT_EQ(static_cast<int>(sl->value()), 40);

    auto* pb = doc.find_as<terminal_progress_bar>("pb");
    DEBUG_ASSERT_NE(pb, nullptr);
    DEBUG_EXPECT_TRUE(pb->progress() > 0.69f && pb->progress() <= 0.71f);

    auto* dd = doc.find_as<terminal_dropdown>("dd");
    DEBUG_ASSERT_NE(dd, nullptr);
    DEBUG_EXPECT_EQ(dd->options().size(), 3u);
    DEBUG_EXPECT_EQ(dd->selected_index(), 1);
    DEBUG_EXPECT_STREQ(dd->selected_text().c_str(), "选项B");

    auto* ti = doc.find_as<terminal_text_input>("ti");
    DEBUG_ASSERT_NE(ti, nullptr);
    DEBUG_EXPECT_STREQ(ti->value().c_str(), "hello");
}

// =============================================================================
// 渲染
// =============================================================================

DEBUG_TEST(terminal_html, render_to_canvas) {
    const char* html = R"(
        <terminal width="60" height="20">
            <label id="lbl" text="Hello Terminal" x="2" y="1" width="20" height="1"/>
            <button id="btn" text="OK" x="2" y="3" width="8" height="3"/>
        </terminal>
    )";
    auto result = load_terminal(html);
    DEBUG_ASSERT_TRUE(result.ok());

    canvas cvs(60, 20);
    result.value().render(cvs);

    // 标签内容已绘制
    bool found_text = false;
    for (int y = 0; y < 20 && !found_text; ++y)
        for (int x = 0; x < 60 && !found_text; ++x)
            if (cvs.get_cell(x, y).character != U' ')
                found_text = true;
    DEBUG_EXPECT_TRUE(found_text);
}

// =============================================================================
// 焦点导航与按键交互
// =============================================================================

DEBUG_TEST(terminal_html, focus_and_key) {
    const char* html = R"(
        <terminal width="80" height="24">
            <button id="b1" text="按钮1"/>
            <checkbox id="c1" text="选项"/>
            <text-input id="t1" value=""/>
        </terminal>
    )";
    auto result = load_terminal(html);
    DEBUG_ASSERT_TRUE(result.ok());
    terminal_document doc = std::move(result.value());

    // 初始聚焦第一个可聚焦控件（b1）
    doc.focus_first();
    DEBUG_ASSERT_NE(doc.focused_widget(), nullptr);
    DEBUG_EXPECT_STREQ(doc.focused_widget()->get_name().c_str(), "b1");

    // Tab 切到 checkbox
    doc.handle_key('\t');
    DEBUG_ASSERT_NE(doc.focused_widget(), nullptr);
    DEBUG_EXPECT_STREQ(doc.focused_widget()->get_name().c_str(), "c1");

    // 空格切换勾选
    doc.handle_key(' ');
    auto* c1 = doc.find_as<terminal_checkbox>("c1");
    DEBUG_ASSERT_NE(c1, nullptr);
    DEBUG_EXPECT_TRUE(c1->is_checked());

    // 再 Tab 切到 text-input，输入字符
    doc.handle_key('\t');
    DEBUG_EXPECT_STREQ(doc.focused_widget()->get_name().c_str(), "t1");
    doc.handle_key('A');
    doc.handle_key('B');
    auto* t1 = doc.find_as<terminal_text_input>("t1");
    DEBUG_ASSERT_NE(t1, nullptr);
    DEBUG_EXPECT_STREQ(t1->value().c_str(), "AB");
}

// =============================================================================
// 未知标签错误
// =============================================================================

DEBUG_TEST(terminal_html, unknown_tag) {
    const char* html = R"(<terminal><unknown-widget id="x"/></terminal>)";
    auto result = load_terminal(html);
    DEBUG_EXPECT_FALSE(result.ok());
}

// =============================================================================
// 统一控件文本往返 -> 终端
// =============================================================================

DEBUG_TEST(terminal_html, widget_tree_to_terminal) {
    // 从统一控件文本出发：解析为统一控件树，再构建终端文档
    const char* html =
        R"(<window width="80" height="24" target="terminal">)"
        R"(<panel id="root" title="窗口布局-终端解析">)"
        R"(<button id="go" text="运行"/>)"
        R"(</panel></window>)";
    auto tree = parse_html(html);
    DEBUG_ASSERT_TRUE(tree.ok());
    // target 属性指定为 terminal
    DEBUG_EXPECT_EQ(static_cast<int>(tree.value().infer_target()), static_cast<int>(ui_target::terminal));

    auto doc = build_document(tree.value());
    DEBUG_ASSERT_TRUE(doc.ok());
    auto* go = doc.value().find_as<terminal_button>("go");
    DEBUG_ASSERT_NE(go, nullptr);
    DEBUG_EXPECT_STREQ(go->get_text().c_str(), "运行");
}

// =============================================================================
// 入口
// =============================================================================

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
