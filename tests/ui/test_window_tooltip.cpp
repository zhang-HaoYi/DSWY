/**
 * @file test_window_tooltip.cpp
 * @brief Window UI 自动省略号截断与独立悬浮气泡 tooltip 测试（debug::test 框架）
 *
 * 覆盖 T6 窗口侧验收：ASCII 与 CJK/UTF-8 截断、省略号非表情、覆盖开关、
 * 悬浮延时阈值、鼠标移动即隐藏、左右边界钳制、场景事件链与 HTML 语义映射。
 */

#include <debug/test.hpp>
#include "../../include/UI/Window/scene.h"
#include "../../include/UI/Window/core/mock_renderer.h"
#include "../../include/UI/Window/window_titlebar.h"
#include "../../include/UI/declarative/html_semantic.h"
#include "../../include/UI/Widget/text_policy.h"
#include <memory>
#include <string>

using namespace ui;
using namespace ui::control;

namespace {

// 可控宽度字体：ASCII 6px，CJK 12px，确保截图式断言稳定
class TestFont : public ui_font {
public:
    size measure_text(const std::string& text) override {
        int w = 0;
        size_t i = 0;
        while (i < text.size()) {
            const size_t len = ui::widget::utf8_codepoint_length(text.data() + i,
                                                                 text.size() - i);
            w += len >= 3 ? 12 : 6;
            i += len;
        }
        return {w, 16};
    }
    bool get_glyph(char32_t, ui_glyph& glyph) override {
        glyph.width = 6;
        glyph.height = 16;
        glyph.advance_x = 6.0f;
        return true;
    }
    int get_font_size() const override { return 16; }
    const std::string& get_font_path() const override {
        static const std::string path = "test://font.ttf";
        return path;
    }
    int get_line_height() const override { return 20; }
    int get_ascent() const override { return 14; }
    int get_descent() const override { return -2; }
    void* get_native_handle() const override { return nullptr; }
};

class TestDevice : public ui_device {
public:
    std::unique_ptr<ui_texture> create_texture(int, int, texture_format) override { return nullptr; }
    std::unique_ptr<ui_texture> load_texture(const std::string&) override { return nullptr; }
    std::unique_ptr<ui_font> create_font(const std::string&, int) override {
        return std::make_unique<TestFont>();
    }
    std::unique_ptr<ui_font> create_default_font(int) override {
        return std::make_unique<TestFont>();
    }
    ui_renderer* get_renderer() override { return nullptr; }
    size_t get_texture_count() const override { return 0; }
    size_t get_font_count() const override { return 0; }
    size_t get_memory_usage() const override { return 0; }
    std::string get_device_name() const override { return "test"; }
    ui_backend_type get_backend_type() const override { return ui_backend_type::none; }
    bool is_feature_supported(const std::string&) const override { return false; }
};

void install_TestFont() {
    static TestDevice device;
    theme_manager::get().init();
    font_manager::instance().clear();
    font_manager::instance().set_device(&device);
    font_manager::instance().register_font_owned("default", 16,
                                                 std::make_unique<TestFont>());
}

std::string last_text(const mock_renderer& r, primitive_type type = primitive_type::text) {
    for (auto it = r.get_commands().rbegin(); it != r.get_commands().rend(); ++it) {
        if (it->type == type) return it->text;
    }
    return std::string();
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

DEBUG_TEST(window_tooltip, ellipsis_ascii_and_utf8_non_emoji) {
    install_TestFont();
    mock_renderer r;

    label lb;
    lb.set_bounds(rect(0, 0, 60, 24));
    lb.set_text("Hello World Tooltip");
    lb.render(&r);
    const std::string ascii = last_text(r);
    DEBUG_EXPECT_STREQ(ascii.c_str(), "Hello...");
    DEBUG_EXPECT_EQ(ascii.size(), 8u);
    DEBUG_EXPECT_EQ(static_cast<int>(static_cast<unsigned char>(ascii[ascii.size() - 3])), 46);
    DEBUG_EXPECT_EQ(static_cast<int>(static_cast<unsigned char>(ascii[ascii.size() - 2])), 46);
    DEBUG_EXPECT_EQ(static_cast<int>(static_cast<unsigned char>(ascii[ascii.size() - 1])), 46);
    DEBUG_EXPECT_TRUE(lb.is_text_truncated());
    DEBUG_EXPECT_STREQ(lb.effective_tooltip_text().c_str(), "Hello World Tooltip");

    r.clear_commands();
    lb.set_text("中文标签很长需要截断");
    lb.render(&r);
    const std::string cjk = last_text(r);
    DEBUG_EXPECT_TRUE(valid_utf8(cjk));
    DEBUG_EXPECT_TRUE(cjk.size() >= 6);
    DEBUG_EXPECT_STREQ(cjk.c_str(), std::string("\xE4\xB8\xAD\xE6\x96\x87...").c_str());
    DEBUG_EXPECT_LE(text_metrics::text_width(
        font_manager::instance().get_default_font(), cjk), 52);

    r.clear_commands();
    button btn;
    btn.set_bounds(rect(0, 0, 50, 24));
    btn.set_padding(0, 0, 0, 0);
    btn.set_text("Confirm Very Long Button");
    btn.render(&r);
    DEBUG_EXPECT_STREQ(last_text(r).c_str(), "Confi...");
}

DEBUG_TEST(window_tooltip, override_and_disable_policy) {
    install_TestFont();
    mock_renderer r;

    label lb;
    lb.set_bounds(rect(0, 0, 60, 24));
    lb.set_text("Hello World Tooltip");

    ui::widget::TextPolicy custom;
    custom.ellipsis_text = "..";
    lb.set_text_policy(custom);
    lb.render(&r);
    DEBUG_EXPECT_STREQ(last_text(r).c_str(), "Hello ..");

    r.clear_commands();
    custom.ellipsis_text.clear();
    lb.set_text_policy(custom);
    lb.render(&r);
    DEBUG_EXPECT_STREQ(last_text(r).c_str(), "Hello Wo");
    DEBUG_EXPECT_TRUE(lb.is_text_truncated());

    r.clear_commands();
    lb.set_text_ellipsis(false);
    lb.render(&r);
    DEBUG_EXPECT_STREQ(last_text(r).c_str(), "Hello World Tooltip");
    DEBUG_EXPECT_FALSE(lb.is_text_truncated());
    DEBUG_EXPECT_TRUE(lb.effective_tooltip_text().empty());

    lb.set_text_ellipsis(true);
    lb.set_tooltip_enabled(false);
    DEBUG_EXPECT_TRUE(lb.effective_tooltip_text().empty());

    lb.set_tooltip_enabled(true);
    lb.set_tooltip_text("Explicit Full Text");
    DEBUG_EXPECT_STREQ(lb.effective_tooltip_text().c_str(), "Explicit Full Text");
}

DEBUG_TEST(window_tooltip, delay_motion_hide_and_bounds_clamp) {
    install_TestFont();
    mock_renderer r;

    Tooltip tip;
    tip.set_window_bounds(rect(0, 0, 200, 100));
    tip.set_text("Very Long Tooltip Text");
    tip.set_anchor(point(180, 20));
    tip.set_delay_ms(450);
    tip.set_hovered(true);

    tip.update_ms(400);
    DEBUG_EXPECT_FALSE(tip.is_shown());
    tip.update_ms(50);
    DEBUG_EXPECT_TRUE(tip.is_shown());

    const rect b = tip.get_bubble_rect();
    DEBUG_EXPECT_GE(b.x, 0);
    DEBUG_EXPECT_LE(b.get_right(), 200);
    DEBUG_EXPECT_GE(b.y, 0);
    DEBUG_EXPECT_LE(b.get_bottom(), 100);
    tip.render(&r);
    DEBUG_EXPECT_TRUE(r.draw_call_count() > 0);
    DEBUG_EXPECT_STREQ(last_text(r).c_str(), "Very Long Tooltip Text");

    tip.on_mouse_motion(180, 20);
    DEBUG_EXPECT_FALSE(tip.is_shown());
    tip.update_ms(449);
    DEBUG_EXPECT_FALSE(tip.is_shown());
    tip.update_ms(1);
    DEBUG_EXPECT_TRUE(tip.is_shown());

    tip.set_hovered(false);
    DEBUG_EXPECT_FALSE(tip.is_shown());

    tip.set_anchor(point(0, 20));
    tip.set_hovered(true);
    tip.update_ms(450);
    const rect left_b = tip.get_bubble_rect();
    DEBUG_EXPECT_GE(left_b.x, 0);
    DEBUG_EXPECT_LE(left_b.get_right(), 200);
}

DEBUG_TEST(window_tooltip, scene_hover_chain_and_titlebar) {
    install_TestFont();
    ui::scene sc;
    sc.set_size(200, 100);
    sc.set_state(scene_state::active);
    auto* lb = sc.add_control<label>("Hello World Tooltip");
    lb->set_bounds(rect(10, 30, 60, 24));
    lb->set_tooltip_delay_ms(450);

    ui_event move = ui_event::mouse_move(20, 35);
    sc.handle_event(move);
    sc.update(0.40f);
    DEBUG_EXPECT_FALSE(sc.get_tooltip_manager().bubble().is_shown());
    sc.update(0.05f);
    DEBUG_EXPECT_TRUE(sc.get_tooltip_manager().bubble().is_shown());
    DEBUG_EXPECT_STREQ(sc.get_tooltip_manager().bubble().get_text().c_str(), "Hello World Tooltip");

    ui_event moved = ui_event::mouse_move(22, 35);
    sc.handle_event(moved);
    DEBUG_EXPECT_FALSE(sc.get_tooltip_manager().bubble().is_shown());

    mock_renderer r;
    window_titlebar tb;
    tb.set_bounds(rect(0, 0, 200, 30));
    tb.set_title("A Very Long Window Title That Must Be Truncated");
    DEBUG_EXPECT_TRUE(tb.is_title_truncated());
    tb.render(&r);
    DEBUG_EXPECT_FALSE(last_text(r).empty());
    DEBUG_EXPECT_STREQ(last_text(r).substr(last_text(r).size() - 3).c_str(), "...");
    DEBUG_EXPECT_LE(text_metrics::text_width(
        font_manager::instance().get_default_font(), last_text(r)),
        tb.get_title_text_rect().width);
}

DEBUG_TEST(window_tooltip, html_semantic_mapping_and_symmetric_attrs) {
    std::string error;
    const auto node = declarative::semantic::load(
        "<tooltip id=\"tip1\" text=\"Full Text\" tooltip=\"Full Text\" "
        "tooltip-delay=\"300\" ellipsis=\"false\" ellipsis-text=\"..\" "
        "tooltip-enabled=\"false\"/>", &error);
    DEBUG_EXPECT_EQ(static_cast<int>(node.type),
                    static_cast<int>(declarative::node_type::tooltip));
    const auto parsed = ui::widget::parse_text_policy_attributes(node.attrs);
    DEBUG_EXPECT_FALSE(parsed.policy.ellipsis_enabled);
    DEBUG_EXPECT_STREQ(parsed.policy.ellipsis_text.c_str(), "..");
    DEBUG_EXPECT_EQ(parsed.policy.tooltip_delay_ms, 300);
    DEBUG_EXPECT_FALSE(parsed.policy.tooltip_enabled);
    DEBUG_EXPECT_TRUE(parsed.tooltip_text.has_value());
    DEBUG_EXPECT_STREQ(parsed.tooltip_text.value().c_str(), "Full Text");

    auto model = declarative::semantic::build(
        "<panel><label id=\"l1\" text=\"Long text\" ellipsis=\"false\" "
        "tooltip=\"Custom tip\"/></panel>");
    DEBUG_EXPECT_TRUE(model != nullptr);
    if (model) {
        auto* panel_ctrl = dynamic_cast<ui::control::panel*>(model->get_control());
        DEBUG_EXPECT_TRUE(panel_ctrl != nullptr);
        if (panel_ctrl) {
            const auto& kids = static_cast<const ui::control::panel*>(panel_ctrl)->children();
            DEBUG_EXPECT_EQ(kids.size(), 1u);
            if (!kids.empty()) {
                auto* lb = dynamic_cast<ui::control::label*>(kids[0]);
                DEBUG_EXPECT_TRUE(lb != nullptr);
                if (lb) {
                    DEBUG_EXPECT_FALSE(lb->get_ellipsis_enabled());
                    DEBUG_EXPECT_STREQ(lb->get_tooltip_text().c_str(), "Custom tip");
                }
            }
        }
    }
    DEBUG_EXPECT_EQ(static_cast<int>(Tooltip::get_static_type()),
                    static_cast<int>(control_type::tooltip));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
