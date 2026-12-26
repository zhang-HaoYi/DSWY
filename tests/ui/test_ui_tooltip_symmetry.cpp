/**
 * @file test_ui_tooltip_symmetry.cpp
 * @brief Window UI 与 Terminal UI 省略号/tooltip 属性对称性测试（debug::test 框架）
 */

#include <debug/test.hpp>
#include "../../include/UI/Widget/text_policy.h"
#include "../../include/UI/Window/control/model/tooltip.h"
#include "../../include/UI/Window/control/model/label.h"
#include "../../include/UI/Terminal/control/tooltip.h"
#include "../../include/UI/Terminal/control/widgets.h"
#include "../../include/UI/declarative/ui_node.h"
#include "../../include/UI/Terminal/html/terminal_html.h"
#include <string>

DEBUG_TEST(ui_tooltip_symmetry, shared_policy_defaults_and_control_type) {
    const ui::widget::TextPolicy policy;
    DEBUG_EXPECT_TRUE(policy.ellipsis_enabled);
    DEBUG_EXPECT_STREQ(policy.ellipsis_text.c_str(), "...");
    DEBUG_EXPECT_EQ(policy.ellipsis_text.size(), 3u);
    DEBUG_EXPECT_EQ(static_cast<int>(static_cast<unsigned char>(policy.ellipsis_text[0])), 46);
    DEBUG_EXPECT_EQ(static_cast<int>(static_cast<unsigned char>(policy.ellipsis_text[1])), 46);
    DEBUG_EXPECT_EQ(static_cast<int>(static_cast<unsigned char>(policy.ellipsis_text[2])), 46);
    DEBUG_EXPECT_TRUE(policy.tooltip_enabled);
    DEBUG_EXPECT_GE(policy.tooltip_delay_ms, 400);
    DEBUG_EXPECT_LE(policy.tooltip_delay_ms, 500);

    ui::control::Tooltip wt;
    ui::terminal::Tooltip tt;
    DEBUG_EXPECT_EQ(wt.get_delay_ms(), tt.get_delay_ms());
    DEBUG_EXPECT_STREQ(wt.get_ellipsis_text().c_str(), tt.get_ellipsis_text().c_str());
    DEBUG_EXPECT_EQ(wt.get_tooltip_enabled(), tt.get_tooltip_enabled());
    DEBUG_EXPECT_EQ(wt.get_text_policy().tooltip_delay_ms,
                    tt.get_text_policy().tooltip_delay_ms);

    DEBUG_EXPECT_EQ(static_cast<int>(ui::control::Tooltip::get_static_type()),
                    static_cast<int>(ui::control_type::tooltip));
    DEBUG_EXPECT_EQ(static_cast<int>(ui::declarative::node_type_from_name("tooltip")),
                    static_cast<int>(ui::declarative::node_type::tooltip));
    DEBUG_EXPECT_STREQ(ui::declarative::node_type_name(ui::declarative::node_type::tooltip),
                       "tooltip");
}

DEBUG_TEST(ui_tooltip_symmetry, same_html_attributes_both_sides) {
    const std::string attrs =
        "ellipsis=\"false\" ellipsis-text=\"..\" tooltip=\"Full Detail\" "
        "tooltip-delay=\"420\" tooltip-enabled=\"false\"";

    auto wc = ui::widget::parse_html("<label " + attrs + "/>");
    DEBUG_EXPECT_TRUE(wc.ok());
    auto tc = ui::widget::parse_html("<label " + attrs + "/>");
    DEBUG_EXPECT_TRUE(tc.ok());
    if (!wc.ok() || !tc.ok()) return;

    const auto w = ui::widget::parse_text_policy_attributes(wc.value().roots.front()->attrs);
    const auto t = ui::widget::parse_text_policy_attributes(tc.value().roots.front()->attrs);

    DEBUG_EXPECT_EQ(w.policy.ellipsis_enabled, t.policy.ellipsis_enabled);
    DEBUG_EXPECT_STREQ(w.policy.ellipsis_text.c_str(), t.policy.ellipsis_text.c_str());
    DEBUG_EXPECT_EQ(w.policy.tooltip_enabled, t.policy.tooltip_enabled);
    DEBUG_EXPECT_EQ(w.policy.tooltip_delay_ms, t.policy.tooltip_delay_ms);
    DEBUG_EXPECT_EQ(w.tooltip_text.has_value(), t.tooltip_text.has_value());
    DEBUG_EXPECT_STREQ(w.tooltip_text.value().c_str(), t.tooltip_text.value().c_str());

    ui::control::label wl;
    ui::terminal::terminal_label tl;
    wl.set_text_policy(w.policy);
    tl.set_text_policy(t.policy);
    wl.set_tooltip_text(w.tooltip_text.value());
    tl.set_tooltip_text(t.tooltip_text.value());
    DEBUG_EXPECT_EQ(wl.get_ellipsis_enabled(), tl.get_ellipsis_enabled());
    DEBUG_EXPECT_STREQ(wl.get_tooltip_text().c_str(), tl.get_tooltip_text().c_str());
    DEBUG_EXPECT_EQ(wl.get_tooltip_delay_ms(), tl.get_tooltip_delay_ms());

    auto doc = ui::terminal::html::load_terminal(
        "<terminal width=\"20\" height=\"6\"><label " + attrs +
        " x=\"0\" y=\"0\" width=\"6\" height=\"1\"/></terminal>");
    DEBUG_EXPECT_TRUE(doc.ok());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
