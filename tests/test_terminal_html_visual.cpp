/**
 * @file test_terminal_html_visual.cpp
 * @brief 终端 UI HTML 控件文本解析 —— 可视化（文本快照）验证
 *
 * 将"编写为 window 的布局"解析为终端 UI 并渲染到离屏 canvas，
 * 序列化为文本快照输出（人工可直接查看渲染效果），同时断言关键内容。
 *
 * 运行方式：直接执行（debug::test 框架）；输出快照便于人工核验。
 */

#include <debug/test.hpp>
#include <UI/Terminal/html/terminal_html.h>
#include <UI/Terminal/control/widget.h>
#include <UI/Terminal/control/widgets.h>
#include <UI/Terminal/canvas.h>
#include <UI/Terminal/text_utils.h>

#include <iostream>
#include <string>

using namespace ui::terminal;
using namespace ui::terminal::html;
using namespace ui::widget;

// =============================================================================
// 辅助：将画布序列化为文本快照（逐格取字符）
// =============================================================================

static std::string snapshot(const canvas& cvs) {
    std::string out;
    for (int y = 0; y < cvs.height(); ++y) {
        std::string line;
        for (int x = 0; x < cvs.width(); ++x) {
            char32_t ch = cvs.get_cell(x, y).character;
            if (ch == U'\0') continue;   // 跳过宽字符第二格的占位，保持文本连续
            line += text_utils::encode_utf8(ch);
        }
        out += line + "\n";
    }
    return out;
}

/// 移除快照中的尾部空白，便于比较
static std::string trimmed(const std::string& s) {
    std::string out;
    for (char ch : s) {
        if (ch != ' ' && ch != '\t') {
            out += ch;
        }
    }
    return out;
}

// =============================================================================
// 测试：window 写法布局 -> 终端 UI 文本快照
// =============================================================================

DEBUG_TEST(terminal_html_visual, snapshot_window_written_layout) {
    const char* html = R"(
        <window width="60" height="12">
            <panel id="main" title="主面板" x="0" y="0" width="60" height="12">
                <label id="title" text="HTML 布局可视化" x="2" y="1" width="30" height="1"/>
                <button id="ok_btn" text="确定" x="2" y="3" width="10" height="3"/>
                <button id="cancel_btn" text="取消" x="14" y="3" width="10" height="3"/>
                <progress-bar id="prog" value="60" x="2" y="8" width="40" height="1"/>
                <status-bar id="sb" text="就绪" x="0" y="11" width="60" height="1"/>
            </panel>
        </window>
    )";
    auto result = load_terminal(html, ui_target::terminal);
    DEBUG_ASSERT_TRUE(result.ok());

    // 推进帧动画，使进度条/滑块等平滑过渡到目标值，展示完整状态
    for (int i = 0; i < 40; ++i) result.value().update(16);

    canvas cvs(result.value().width, result.value().height);
    result.value().render(cvs);

    std::string snap = snapshot(cvs);
    std::cout << "===== 文本快照 (window 布局 -> 终端 UI) =====\n" << snap
              << "=============================================\n";

    // 断言：关键内容已被真实绘制到画布
    DEBUG_EXPECT_TRUE(snap.find("主面板") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("确定") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("取消") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("HTML 布局可视化") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("就绪") != std::string::npos);

    // 进度条应绘制了填充字符（进度 60%）
    std::string compact = trimmed(snap);
    DEBUG_EXPECT_TRUE(compact.find("█") != std::string::npos);
}

// =============================================================================
// 测试：主题切换不影响快照内容
// =============================================================================

DEBUG_TEST(terminal_html_visual, snapshot_theme_switch) {
    const char* html = R"(
        <terminal width="40" height="6" theme="ocean">
            <label id="t" text="Ocean 主题" x="1" y="1" width="20" height="1"/>
            <button id="b" text="运行" x="1" y="3" width="8" height="3"/>
        </terminal>
    )";
    auto result = load_terminal(html);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(terminal_theme_manager::instance().name().c_str(), "ocean");

    canvas cvs(result.value().width, result.value().height);
    result.value().render(cvs);
    std::string snap = snapshot(cvs);

    DEBUG_EXPECT_TRUE(snap.find("Ocean 主题") != std::string::npos);
    DEBUG_EXPECT_TRUE(snap.find("运行") != std::string::npos);

    // 恢复默认主题，避免影响其他测试
    terminal_theme_manager::instance().set_theme(terminal_palette::opencode());
}

// =============================================================================
// 测试：布局与控件树一致
// =============================================================================

DEBUG_TEST(terminal_html_visual, layout_matches_tree) {
    const char* html = R"(
        <window width="50" height="10">
            <panel id="root" title="根面板">
                <button id="b1" text="一" x="1" y="2" width="6" height="3"/>
                <label id="l1" text="标签" x="1" y="6" width="8" height="1"/>
            </panel>
        </window>
    )";
    auto result = load_terminal(html);
    DEBUG_ASSERT_TRUE(result.ok());
    const terminal_document& doc = result.value();

    auto* b1 = doc.find_as<terminal_button>("b1");
    DEBUG_ASSERT_NE(b1, nullptr);
    DEBUG_EXPECT_EQ(b1->get_bounds().x, 1);
    DEBUG_EXPECT_EQ(b1->get_bounds().y, 2);
    DEBUG_EXPECT_EQ(b1->get_bounds().width, 6);
    DEBUG_EXPECT_EQ(b1->get_bounds().height, 3);

    auto* l1 = doc.find_as<terminal_label>("l1");
    DEBUG_ASSERT_NE(l1, nullptr);
    DEBUG_EXPECT_STREQ(l1->get_text().c_str(), "标签");
}

// =============================================================================
// 入口
// =============================================================================

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
