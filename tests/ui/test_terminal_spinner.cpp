/**
 * @file test_terminal_spinner.cpp
 * @brief 终端 Spinner 控件测试（debug::test 框架重构版）
 *
 * 测试 spinner 的帧动画、配置、渲染和状态控制。
 *
 * 注意：DEBUG_EXPECT_EQ 内部使用 operator<< 格式化值，
 * 枚举类型和 char32_t 使用 DEBUG_EXPECT_TRUE 进行比较。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/control/spinner.h"
#include "../../include/UI/Terminal/canvas.h"

#include <string>

using namespace ui::terminal;

// ============================================================
// 测试用例
// ============================================================

// 1. 默认构造
DEBUG_TEST(spinner, default_construct) {
    spinner s;
    DEBUG_EXPECT_TRUE(s.get_style() == spinner_style::braille);
    DEBUG_EXPECT_TRUE(s.get_size() == spinner_size::medium);
    DEBUG_EXPECT_EQ(s.get_speed(), 80);
    DEBUG_EXPECT_FALSE(s.is_running());
    DEBUG_EXPECT_EQ(s.current_frame(), "⠋");
    DEBUG_EXPECT_EQ(s.frame_count(), 10);
}

// 2. 配置构造
DEBUG_TEST(spinner, config_construct) {
    spinner_config cfg;
    cfg.style = spinner_style::dots;
    cfg.size = spinner_size::large;
    cfg.frame_interval_ms = 50;
    cfg.color = colors::opencode::success;
    cfg.text = "加载中...";

    spinner s(cfg);
    DEBUG_EXPECT_TRUE(s.get_style() == spinner_style::dots);
    DEBUG_EXPECT_TRUE(s.get_size() == spinner_size::large);
    DEBUG_EXPECT_EQ(s.get_speed(), 50);
    DEBUG_EXPECT_EQ(s.get_text(), "加载中...");
}

// 3. 帧动画推进
DEBUG_TEST(spinner, frame_advance) {
    spinner s;
    int initial_frame = s.current_frame_index();
    DEBUG_EXPECT_EQ(initial_frame, 0);

    s.next_frame();
    DEBUG_EXPECT_EQ(s.current_frame_index(), 1);

    // 循环回到开头
    for (int i = 0; i < s.frame_count() - 1; ++i)
        s.next_frame();
    DEBUG_EXPECT_EQ(s.current_frame_index(), 0);

    s.reset();
    DEBUG_EXPECT_EQ(s.current_frame_index(), 0);
}

// 4. 不同风格帧数验证
DEBUG_TEST(spinner, styles) {
    // simple
    spinner s1;
    s1.set_style(spinner_style::simple);
    DEBUG_EXPECT_EQ(s1.frame_count(), 4);

    // arc
    s1.set_style(spinner_style::arc);
    DEBUG_EXPECT_EQ(s1.frame_count(), 4);

    // line
    s1.set_style(spinner_style::line);
    DEBUG_EXPECT_EQ(s1.frame_count(), 4);

    // dots
    s1.set_style(spinner_style::dots);
    DEBUG_EXPECT_EQ(s1.frame_count(), 8);

    // braille
    s1.set_style(spinner_style::braille);
    DEBUG_EXPECT_EQ(s1.frame_count(), 10);
}

// 5. 大小切换
DEBUG_TEST(spinner, size_switch) {
    spinner s;
    s.set_style(spinner_style::simple);
    DEBUG_EXPECT_EQ(s.frame_count(), 4);

    s.set_size(spinner_size::large);
    s.build_frames();
    // large simple 使用 █▓▒░
    DEBUG_EXPECT_EQ(s.frame_count(), 4);
    DEBUG_EXPECT_EQ(s.current_frame(), "█");
}

// 6. 颜色设置
DEBUG_TEST(spinner, color) {
    spinner s;
    s.set_color(colors::opencode::error);
    DEBUG_EXPECT_TRUE(s.get_color() == colors::opencode::error);
}

// 7. 速度设置下限
DEBUG_TEST(spinner, speed_clamp) {
    spinner s;
    s.set_speed(5);
    DEBUG_EXPECT_EQ(s.get_speed(), 16);
}

// 8. 画布渲染
DEBUG_TEST(spinner, render) {
    canvas cvs(20, 3);
    spinner s;
    s.set_text("测试");
    s.render(cvs, 0, 0);

    // 检查第一帧字符
    cell first = cvs.get_cell(0, 0);
    DEBUG_EXPECT_TRUE(first.character != U' ');
    DEBUG_EXPECT_TRUE(first.foreground == colors::opencode::accent);
}

// 9. 居中渲染
DEBUG_TEST(spinner, render_centered) {
    canvas cvs(20, 5);
    spinner s;
    s.set_text("居中");
    s.render_centered(cvs, rect{0, 0, 20, 5});

    // 至少渲染了内容
    bool has_content = false;
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 20; ++x)
            if (cvs.get_cell(x, y).character != U' ')
                has_content = true;
    DEBUG_EXPECT_TRUE(has_content);
}

// 10. start/stop 控制
DEBUG_TEST(spinner, start_stop) {
    spinner s;
    DEBUG_EXPECT_FALSE(s.is_running());

    s.start();
    DEBUG_EXPECT_TRUE(s.is_running());

    s.stop();
    DEBUG_EXPECT_FALSE(s.is_running());
}

// 11. 显示文本开关
DEBUG_TEST(spinner, show_text) {
    spinner s;
    s.set_text("文本");
    DEBUG_EXPECT_TRUE(s.get_show_text());

    s.set_show_text(false);
    DEBUG_EXPECT_FALSE(s.get_show_text());

    s.set_show_text(true);
    DEBUG_EXPECT_TRUE(s.get_show_text());
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}