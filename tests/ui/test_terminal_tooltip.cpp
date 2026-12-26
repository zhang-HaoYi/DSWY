/**
 * @file test_terminal_tooltip.cpp
 * @brief Terminal UI 自动省略号截断与独立悬浮气泡 tooltip 测试（debug::test 框架）
 *
 * 覆盖 T6 终端侧验收：ASCII 与 CJK/UTF-8 截断、省略号非表情、覆盖开关、
 * 悬浮延时阈值、鼠标移动即隐藏、左右边界钳制、HTML 标签映射与 Hover 链路。
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/control/widgets.h"
#include "../../include/UI/Terminal/control/tooltip.h"
#include "../../include/UI/Terminal/html/terminal_html.h"
#include "../../include/UI/Terminal/text_utils.h"
#include <string>

using namespace ui::terminal;

namespace {

terminal_mouse_event mouse_event(terminal_mouse_event::kind type, int x, int y) {
    terminal_mouse_event m;
    m.type = type;
    m.x = x;
    m.y = y;
    return m;
}

std::string row_text(const canvas& cvs, int y, int width) {
    std::string out;
    for (int x = 0; x < width; ++x) {
        const cell c = cvs.get_cell(x, y);
        if (c.character == U'\0') continue;
        out += text_utils::encode_utf8(c.character);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool valid_utf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        const size_t len = ui::widget::utf8_codepoint_length(s.data() + i, s.size() - i);
        if (static_cast<unsigned char>(s[i]) >= 0x80 && len < 2) return false;
        i += len;
    }
    return true;
}

} // namespace

DEBUG_TEST(terminal_tooltip, ellipsis_ascii_and_utf8_non_emoji) {
    canvas cvs(40, 6);

    terminal_label lb;
    lb.set_bounds(rect{0, 0, 8, 1});
    lb.set_text("Hello World Tooltip");
    lb.render(cvs);
    DEBUG_EXPECT_STREQ(row_text(cvs, 0, 8).c_str(), "Hello...");
    DEBUG_EXPECT_TRUE(lb.is_text_truncated());
    DEBUG_EXPECT_STREQ(lb.effective_tooltip_text().c_str(), "Hello World Tooltip");

    canvas cjk_cvs(40, 6);
    lb.set_text("中文标签很长需要截断");
    lb.render(cjk_cvs);
    const std::string cjk = row_text(cjk_cvs, 0, 8);
    DEBUG_EXPECT_TRUE(valid_utf8(cjk));
    DEBUG_EXPECT_STREQ(cjk.c_str(), std::string("\xE4\xB8\xAD\xE6\x96\x87...").c_str());
    DEBUG_EXPECT_LE(text_utils::string_width(cjk), 8);

    canvas btn_cvs(40, 6);
    terminal_button btn;
    btn.set_bounds(rect{0, 0, 8, 1});
    btn.set_text("LongButton");
    btn.render(btn_cvs);
    DEBUG_EXPECT_STREQ(row_text(btn_cvs, 0, 8).c_str(), "LongB...");
}

DEBUG_TEST(terminal_tooltip, override_and_disable_policy) {
    canvas cvs(40, 6);
    terminal_label lb;
    lb.set_bounds(rect{0, 0, 8, 1});
    lb.set_text("Hello World");

    ui::widget::TextPolicy custom;
    custom.ellipsis_text = "..";
    lb.set_text_policy(custom);
    lb.render(cvs);
    DEBUG_EXPECT_STREQ(row_text(cvs, 0, 8).c_str(), "Hello ..");

    terminal_label disabled;
    disabled.set_bounds(rect{0, 0, 8, 1});
    disabled.set_text("Hello World");
    disabled.set_ellipsis_enabled(false);
    disabled.render(cvs);
    DEBUG_EXPECT_STREQ(row_text(cvs, 0, 8).c_str(), "Hello Wo");
    DEBUG_EXPECT_FALSE(disabled.is_text_truncated());
    DEBUG_EXPECT_TRUE(disabled.effective_tooltip_text().empty());

    disabled.set_ellipsis_enabled(true);
    disabled.set_tooltip_enabled(false);
    DEBUG_EXPECT_TRUE(disabled.effective_tooltip_text().empty());
    disabled.set_tooltip_enabled(true);
    disabled.set_tooltip_text("Explicit Full Text");
    DEBUG_EXPECT_STREQ(disabled.effective_tooltip_text().c_str(), "Explicit Full Text");
}

DEBUG_TEST(terminal_tooltip, delay_motion_hide_and_bounds_clamp) {
    canvas cvs(30, 10);
    Tooltip tip;
    tip.set_window_bounds(rect{0, 0, 20, 6});
    tip.set_text("Long full tooltip text");
    tip.set_anchor(point{18, 2});
    tip.set_delay_ms(450);
    tip.set_hovered(true);

    tip.update(400);
    DEBUG_EXPECT_FALSE(tip.is_shown());
    tip.update(50);
    DEBUG_EXPECT_TRUE(tip.is_shown());

    const rect b = tip.get_bubble_rect();
    DEBUG_EXPECT_GE(b.left(), 0);
    DEBUG_EXPECT_LE(b.right(), 19);
    DEBUG_EXPECT_GE(b.top(), 0);
    DEBUG_EXPECT_LE(b.bottom(), 5);
    tip.render(cvs);
    DEBUG_EXPECT_FALSE(row_text(cvs, b.top(), 30).empty());

    tip.on_mouse_motion(18, 2);
    DEBUG_EXPECT_FALSE(tip.is_shown());
    tip.update(449);
    DEBUG_EXPECT_FALSE(tip.is_shown());
    tip.update(1);
    DEBUG_EXPECT_TRUE(tip.is_shown());

    tip.set_hovered(false);
    DEBUG_EXPECT_FALSE(tip.is_shown());

    tip.set_anchor(point{0, 2});
    tip.set_hovered(true);
    tip.update(450);
    const rect left_b = tip.get_bubble_rect();
    DEBUG_EXPECT_GE(left_b.left(), 0);
    DEBUG_EXPECT_LE(left_b.right(), 19);
}

DEBUG_TEST(terminal_tooltip, document_hover_chain_and_html_mapping) {
    auto result = html::load_terminal(
        "<terminal width=\"20\" height=\"6\">"
        "<label id=\"l1\" text=\"Hello World Long\" x=\"0\" y=\"1\" "
        "width=\"8\" height=\"1\" tooltip-delay=\"300\"/>"
        "</terminal>");
    DEBUG_EXPECT_TRUE(result.ok());
    if (!result.ok()) return;

    auto doc = result.value();
    doc.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 2, 1));
    doc.update(299);
    DEBUG_EXPECT_FALSE(doc.tooltip.bubble().is_shown());
    doc.update(1);
    DEBUG_EXPECT_TRUE(doc.tooltip.bubble().is_shown());
    DEBUG_EXPECT_STREQ(doc.tooltip.bubble().get_text().c_str(), "Hello World Long");

    doc.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 3, 1));
    DEBUG_EXPECT_FALSE(doc.tooltip.bubble().is_shown());

    auto tip_result = html::load_terminal(
        "<terminal width=\"20\" height=\"6\">"
        "<tooltip id=\"t1\" text=\"Full Tip\" tooltip-delay=\"200\" "
        "tooltip-enabled=\"false\" ellipsis-text=\"..\"/>"
        "</terminal>");
    DEBUG_EXPECT_TRUE(tip_result.ok());
    if (!tip_result.ok()) return;
    auto tip_doc = tip_result.value();
    auto* t1 = tip_doc.find_as<Tooltip>("t1");
    DEBUG_EXPECT_TRUE(t1 != nullptr);
    if (t1) {
        DEBUG_EXPECT_STREQ(t1->get_text().c_str(), "Full Tip");
        DEBUG_EXPECT_EQ(t1->get_delay_ms(), 200);
        DEBUG_EXPECT_FALSE(t1->get_tooltip_enabled());
        DEBUG_EXPECT_STREQ(t1->get_ellipsis_text().c_str(), "..");
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
