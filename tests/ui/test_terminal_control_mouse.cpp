/**
 * @file test_terminal_control_mouse.cpp
 * @brief 终端控件统一鼠标虚接口、悬浮态与滚轮反哺测试（debug::test 框架）
 *
 * 覆盖 T10A 库层反哺：
 *   1. terminal_widget / event_handler 统一 handle_mouse(mouse, bounds) 与 hover 状态
 *   2. list_view 点击按行选中、滚轮滚动、悬浮高亮与鼠标折键
 *   3. widgets.h 按钮/复选框/滑块/下拉/输入框/列表包装的鼠标转发
 *   4. markdown_renderer 与滚动容器的滚轮、旧版 handle_mouse(int,int,bool) 兼容
 *   5. text_input 既有签名语义与悬浮视觉
 */

#include <debug/test.hpp>
#include "../../include/UI/Terminal/control/console_output.h"
#include "../../include/UI/Terminal/control/container.h"
#include "../../include/UI/Terminal/control/list_view.h"
#include "../../include/UI/Terminal/control/markdown_renderer.h"
#include "../../include/UI/Terminal/control/popup_menu.h"
#include "../../include/UI/Terminal/control/scroll_view.h"
#include "../../include/UI/Terminal/control/split_panel.h"
#include "../../include/UI/Terminal/control/text_input.h"
#include "../../include/UI/Terminal/control/widgets.h"

#include <memory>
#include <string>

using namespace ui::terminal;

namespace {

terminal_mouse_event mouse_event(terminal_mouse_event::kind type, int x, int y,
                                 int button = 1, int wheel_delta = 0) {
    terminal_mouse_event m;
    m.type = type;
    m.x = x;
    m.y = y;
    m.button = static_cast<std::uint8_t>(button);
    m.wheel_delta = wheel_delta;
    return m;
}

/// 用于钉住基类虚分发与 hover 状态的最小控件
class probe_widget : public terminal_widget {
public:
    int calls = 0;
    terminal_mouse_event last{};

    void render(canvas&) override {}

    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        ++calls;
        last = m;
        return terminal_widget::handle_mouse(m, bounds);
    }
};

/// 覆写 on_mouse 的控件，验证基类调用派发到子类的统一入口
class consuming_widget : public terminal_widget {
public:
    void render(canvas&) override {}
    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        terminal_widget::handle_mouse(m, bounds);
        return m.type == terminal_mouse_event::kind::press;
    }
};

/// 计数消费控件：钉住重叠子控件的逆序消费即停
class count_consuming_widget : public terminal_widget {
public:
    explicit count_consuming_widget(const rect& r) { set_bounds(r); }
    int calls = 0;
    void render(canvas&) override {}
    bool handle_mouse(const terminal_mouse_event& m, const rect& bounds) override {
        if (m.type == terminal_mouse_event::kind::press) {
            ++calls;
            return true;
        }
        return terminal_widget::handle_mouse(m, bounds);
    }
};

}  // namespace

DEBUG_TEST(terminal_control_mouse, unified_virtual_dispatch_and_hover) {
    rect b{0, 0, 10, 4};
    auto probe = std::make_shared<probe_widget>();
    probe->set_bounds(b);
    terminal_widget* base = probe.get();

    DEBUG_EXPECT_TRUE(base->handle_mouse(mouse_event(terminal_mouse_event::kind::move, 2, 1), b));
    DEBUG_EXPECT_TRUE(probe->is_hovered());
    DEBUG_EXPECT_EQ(1, probe->calls);

    DEBUG_EXPECT_FALSE(base->handle_mouse(
        mouse_event(terminal_mouse_event::kind::move, 20, 1), b));
    DEBUG_EXPECT_FALSE(probe->is_hovered());
    DEBUG_EXPECT_EQ(2, probe->calls);

    // 点击命中但基类默认不消费；子类覆写可消费
    auto consumer = std::make_shared<consuming_widget>();
    consumer->set_bounds(b);
    terminal_widget* cb = consumer.get();
    DEBUG_EXPECT_TRUE(cb->handle_mouse(mouse_event(terminal_mouse_event::kind::press, 1, 1), b));
    DEBUG_EXPECT_FALSE(cb->handle_mouse(mouse_event(terminal_mouse_event::kind::wheel, 1, 1, 0, -120), b));

    // 子控件命中后由父容器逆序分发；移出父区域时父子 hover 一并清除
    terminal_panel panel(b);
    panel.add_child(probe);
    DEBUG_EXPECT_TRUE(panel.handle_mouse(
        mouse_event(terminal_mouse_event::kind::move, 2, 1), b));
    DEBUG_EXPECT_TRUE(probe->is_hovered());
    DEBUG_EXPECT_FALSE(panel.handle_mouse(
        mouse_event(terminal_mouse_event::kind::move, 30, 1), b));
    DEBUG_EXPECT_FALSE(probe->is_hovered());
}

DEBUG_TEST(terminal_control_mouse, list_view_click_hover_wheel) {
    list_view lv;
    for (int i = 0; i < 8; ++i) {
        lv.add_item(list_view_item(i, "item " + std::to_string(i)));
    }
    const rect area{0, 0, 20, 3};
    canvas cvs(20, 3);

    // 点击第 2 行：高亮与选中同步更新
    DEBUG_EXPECT_TRUE(lv.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 2, 1), area));
    DEBUG_EXPECT_EQ(1, lv.get_highlight());
    DEBUG_EXPECT_EQ(1, lv.get_selected_id());

    // 悬浮第 3 行：hover 索引随坐标更新，移出后清零
    DEBUG_EXPECT_TRUE(lv.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 2, 2), area));
    DEBUG_EXPECT_TRUE(lv.is_hovered());
    DEBUG_EXPECT_EQ(2, lv.hovered_index());
    lv.render(cvs, area);
    DEBUG_EXPECT_FALSE(lv.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 30, 2), area));
    DEBUG_EXPECT_FALSE(lv.is_hovered());
    DEBUG_EXPECT_EQ(-1, lv.hovered_index());

    // 滚轮与鼠标折键均滚动
    DEBUG_EXPECT_TRUE(lv.handle_mouse(mouse_event(terminal_mouse_event::kind::wheel, 2, 1, 0, -120), area));
    DEBUG_EXPECT_EQ(3, lv.get_scroll_offset());
    DEBUG_EXPECT_TRUE(lv.handle_key(terminal_ui_manager::kMouseWheelUpKey));
    DEBUG_EXPECT_EQ(0, lv.get_scroll_offset());
    DEBUG_EXPECT_TRUE(lv.handle_key(terminal_ui_manager::kMouseWheelDownKey));
    DEBUG_EXPECT_EQ(3, lv.get_scroll_offset());

    // 右键不触发选中；点击滚动条列不误选条目
    const int before = lv.get_highlight();
    DEBUG_EXPECT_FALSE(lv.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 2, 1, 2), area));
    DEBUG_EXPECT_FALSE(lv.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 19, 1), area));
    DEBUG_EXPECT_EQ(before, lv.get_highlight());
}

DEBUG_TEST(terminal_control_mouse, widgets_click_and_hover) {
    int clicked = 0;
    terminal_button btn(rect{0, 0, 8, 1});
    btn.set_on_click([&] { ++clicked; });
    DEBUG_EXPECT_TRUE(btn.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 1, 0), btn.get_bounds()));
    DEBUG_EXPECT_TRUE(btn.is_hovered());
    DEBUG_EXPECT_TRUE(btn.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 1, 0), btn.get_bounds()));
    DEBUG_EXPECT_EQ(1, clicked);
    DEBUG_EXPECT_FALSE(btn.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 50, 0), btn.get_bounds()));
    DEBUG_EXPECT_FALSE(btn.is_hovered());

    terminal_checkbox cb(rect{0, 0, 10, 1});
    DEBUG_EXPECT_TRUE(cb.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 1, 0), cb.get_bounds()));
    DEBUG_EXPECT_TRUE(cb.is_checked());

    terminal_slider slider(rect{0, 0, 10, 1});
    slider.set_range(0.0f, 100.0f, 1.0f);
    DEBUG_EXPECT_TRUE(slider.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 9, 0), slider.get_bounds()));
    DEBUG_EXPECT_TRUE(slider.value() > 80.0f);
    DEBUG_EXPECT_TRUE(slider.handle_key(terminal_ui_manager::kMouseWheelUpKey));

    terminal_dropdown dd(rect{0, 0, 10, 1});
    dd.set_options({"alpha", "beta", "gamma"});
    DEBUG_EXPECT_TRUE(dd.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 1, 0), dd.get_bounds()));
    DEBUG_EXPECT_TRUE(dd.is_open());
    DEBUG_EXPECT_TRUE(dd.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 1, 2), dd.get_bounds()));
    DEBUG_EXPECT_FALSE(dd.is_open());
    DEBUG_EXPECT_EQ(1, dd.selected_index());

    terminal_text_input box(rect{0, 0, 12, 1});
    box.set_value("abcdef");
    DEBUG_EXPECT_TRUE(box.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 4, 0), box.get_bounds()));
    DEBUG_EXPECT_FALSE(box.handle_key(terminal_ui_manager::kMouseWheelDownKey));
    DEBUG_EXPECT_TRUE(box.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 4, 0), box.get_bounds()));
    DEBUG_EXPECT_TRUE(box.is_hovered());

    terminal_list_view lv(rect{0, 0, 12, 4});
    lv.add_item(list_view_item(7, "seven"));
    DEBUG_EXPECT_TRUE(lv.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 1, 0), lv.get_bounds()));
    DEBUG_EXPECT_EQ(7, lv.selected_id());
}

DEBUG_TEST(terminal_control_mouse, markdown_and_scroll_containers_wheel) {
    std::string md = "# Title\n";
    for (int i = 0; i < 20; ++i) md += "line " + std::to_string(i) + "\n";
    terminal_markdown_renderer mr(rect{0, 0, 20, 3});
    mr.set_markdown(md);
    canvas cvs(20, 3);
    mr.render(cvs);
    DEBUG_EXPECT_TRUE(mr.handle_mouse(mouse_event(terminal_mouse_event::kind::wheel, 2, 1, 0, -120), mr.get_bounds()));
    DEBUG_EXPECT_TRUE(mr.handle_key(terminal_ui_manager::kMouseWheelDownKey));
    DEBUG_EXPECT_TRUE(mr.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 2, 1), mr.get_bounds()));
    DEBUG_EXPECT_TRUE(mr.is_hovered());
    mr.scroll_to_top();
    DEBUG_EXPECT_TRUE(mr.handle_mouse(mouse_event(terminal_mouse_event::kind::wheel, 2, 1, 0, 120),
                                      mr.get_bounds()));

    terminal_scroll_view sv(rect{0, 0, 10, 3});
    sv.set_content_height(30);
    DEBUG_EXPECT_TRUE(sv.handle_mouse(mouse_event(terminal_mouse_event::kind::wheel, 2, 1, 0, -120), sv.get_bounds()));
    DEBUG_EXPECT_EQ(3, sv.scroll_y());
    DEBUG_EXPECT_TRUE(sv.handle_key(terminal_ui_manager::kMouseWheelUpKey));
    DEBUG_EXPECT_EQ(0, sv.scroll_y());
    DEBUG_EXPECT_TRUE(sv.handle_mouse(9, 1, true));  // 旧签名仍可点击滚动条

    terminal_container ct(rect{0, 0, 10, 3});
    ct.set_content_height(30);
    DEBUG_EXPECT_TRUE(ct.handle_mouse(mouse_event(terminal_mouse_event::kind::wheel, 2, 1, 0, -120), ct.get_bounds()));
    DEBUG_EXPECT_EQ(3, ct.scroll_offset());
    DEBUG_EXPECT_TRUE(ct.handle_key(terminal_ui_manager::kMouseWheelUpKey));
    DEBUG_EXPECT_EQ(0, ct.scroll_offset());

    terminal_console_output co(rect{0, 0, 10, 3});
    for (int i = 0; i < 20; ++i) co.append("log " + std::to_string(i));
    co.handle_key(terminal_scroll_view::KEY_HOME);
    DEBUG_EXPECT_TRUE(co.handle_mouse(mouse_event(terminal_mouse_event::kind::wheel, 2, 1, 0, -120), co.get_bounds()));
    DEBUG_EXPECT_TRUE(co.handle_key(terminal_ui_manager::kMouseWheelDownKey));
    DEBUG_EXPECT_TRUE(co.handle_mouse(mouse_event(terminal_mouse_event::kind::move, 2, 1), co.get_bounds()));
    DEBUG_EXPECT_TRUE(co.is_hovered());
}

DEBUG_TEST(terminal_control_mouse, legacy_text_input_mouse_and_hover) {
    text_input ti(rect{0, 0, 20, 3});
    ti.set_text("hello");
    DEBUG_EXPECT_FALSE(ti.is_hovered());
    ti.set_hovered(true);
    DEBUG_EXPECT_TRUE(ti.is_hovered());
    canvas cvs(20, 3);
    ti.render(cvs);
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 0).foreground == colors::opencode::accent);

    // 旧签名：screen 坐标经 draw_x / draw_y 换算为局部内容区
    ti.handle_mouse(mouse_event(terminal_mouse_event::kind::press, 3, 1), 0, 0);
    DEBUG_EXPECT_EQ(2u, ti.get_cursor_position());
}

DEBUG_TEST(terminal_control_mouse, heterogeneous_parent_child_hit_dispatch) {
    terminal_panel panel(rect{0, 0, 40, 10});
    panel.set_show_border(false);

    int clicks = 0;
    auto btn = std::make_shared<terminal_button>(rect{2, 2, 8, 1});
    btn->set_on_click([&] { ++clicks; });
    auto cb = std::make_shared<terminal_checkbox>(rect{20, 2, 8, 1});
    auto sv = std::make_shared<terminal_scroll_view>(rect{2, 6, 12, 2});
    sv->set_content_height(30);
    auto nested = std::make_shared<terminal_panel>(rect{20, 5, 12, 4});
    nested->set_show_border(false);
    auto nested_cb = std::make_shared<terminal_checkbox>(rect{22, 6, 6, 1});
    nested->add_child(nested_cb);
    panel.add_child(btn);
    panel.add_child(cb);
    panel.add_child(sv);
    panel.add_child(nested);

    const rect parent_b = panel.get_bounds();
    using Kind = terminal_mouse_event::kind;

    // 点击 btn 自身矩形：只触发 btn，兄弟与嵌套子控件不受影响
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::press, 3, 2), parent_b));
    DEBUG_EXPECT_EQ(1, clicks);
    DEBUG_EXPECT_FALSE(cb->is_checked());
    DEBUG_EXPECT_FALSE(nested_cb->is_checked());
    DEBUG_EXPECT_EQ(0, sv->scroll_y());

    // 点击 cb 自身矩形：只触发 cb，btn 不重复触发
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::press, 21, 2), parent_b));
    DEBUG_EXPECT_EQ(1, clicks);
    DEBUG_EXPECT_TRUE(cb->is_checked());

    // 点击嵌套子控件：命中嵌套面板内的绝对矩形，不误触外层兄弟
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::press, 23, 6), parent_b));
    DEBUG_EXPECT_EQ(1, clicks);
    DEBUG_EXPECT_TRUE(nested_cb->is_checked());

    // 父矩形内空白处不命中任何子控件
    DEBUG_EXPECT_FALSE(panel.handle_mouse(mouse_event(Kind::press, 15, 4), parent_b));

    // hover 进出：仅当前命中的子控件保持悬浮态，切换与移出父区即清除
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::move, 3, 2), parent_b));
    DEBUG_EXPECT_TRUE(btn->is_hovered());
    DEBUG_EXPECT_FALSE(cb->is_hovered());
    DEBUG_EXPECT_FALSE(sv->is_hovered());
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::move, 21, 2), parent_b));
    DEBUG_EXPECT_FALSE(btn->is_hovered());
    DEBUG_EXPECT_TRUE(cb->is_hovered());
    DEBUG_EXPECT_FALSE(sv->is_hovered());
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::move, 3, 6), parent_b));
    DEBUG_EXPECT_FALSE(cb->is_hovered());
    DEBUG_EXPECT_TRUE(sv->is_hovered());
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::move, 23, 6), parent_b));
    DEBUG_EXPECT_FALSE(sv->is_hovered());
    DEBUG_EXPECT_TRUE(nested_cb->is_hovered());
    DEBUG_EXPECT_FALSE(panel.handle_mouse(mouse_event(Kind::move, 60, 2), parent_b));
    DEBUG_EXPECT_FALSE(btn->is_hovered());
    DEBUG_EXPECT_FALSE(cb->is_hovered());
    DEBUG_EXPECT_FALSE(sv->is_hovered());
    DEBUG_EXPECT_FALSE(nested_cb->is_hovered());

    // 滚轮只命中对应子控件：sv 内滚动，btn / cb / 空白处不滚动
    DEBUG_EXPECT_TRUE(panel.handle_mouse(mouse_event(Kind::wheel, 3, 6, 0, -120), parent_b));
    DEBUG_EXPECT_EQ(3, sv->scroll_y());
    DEBUG_EXPECT_FALSE(panel.handle_mouse(mouse_event(Kind::wheel, 3, 2, 0, -120), parent_b));
    DEBUG_EXPECT_FALSE(panel.handle_mouse(mouse_event(Kind::wheel, 21, 2, 0, -120), parent_b));
    DEBUG_EXPECT_FALSE(panel.handle_mouse(mouse_event(Kind::wheel, 15, 4, 0, -120), parent_b));
    DEBUG_EXPECT_EQ(3, sv->scroll_y());
}

DEBUG_TEST(terminal_control_mouse, overlapping_children_consume_stops_dispatch) {
    terminal_panel panel(rect{0, 0, 20, 4});
    panel.set_show_border(false);
    auto lower = std::make_shared<count_consuming_widget>(rect{2, 1, 10, 1});
    auto upper = std::make_shared<count_consuming_widget>(rect{2, 1, 10, 1});
    panel.add_child(lower);
    panel.add_child(upper);

    DEBUG_EXPECT_TRUE(panel.handle_mouse(
        mouse_event(terminal_mouse_event::kind::press, 3, 1), panel.get_bounds()));
    DEBUG_EXPECT_EQ(0, lower->calls);
    DEBUG_EXPECT_EQ(1, upper->calls);
}

DEBUG_TEST(terminal_control_mouse, popup_menu_wheel_and_move_require_inside) {
    terminal_popup_menu menu;
    int fired = 0;
    menu.add_item("alpha", [&] { ++fired; });
    menu.add_item("beta", [&] { ++fired; });
    menu.show(5, 2);

    using Kind = terminal_mouse_event::kind;
    // 菜单外滚轮不消费、不改选中；菜单外横移（同 y）不 hover
    DEBUG_EXPECT_FALSE(menu.handle_mouse(mouse_event(Kind::wheel, 0, 3, 0, -120), rect{}));
    DEBUG_EXPECT_EQ(0, menu.selected_index());
    DEBUG_EXPECT_FALSE(menu.handle_mouse(mouse_event(Kind::move, 0, 3), rect{}));
    DEBUG_EXPECT_FALSE(menu.is_hovered());
    DEBUG_EXPECT_EQ(0, menu.selected_index());

    // 菜单内滚轮与移动正常生效
    DEBUG_EXPECT_TRUE(menu.handle_mouse(mouse_event(Kind::wheel, 6, 3, 0, -120), rect{}));
    DEBUG_EXPECT_EQ(1, menu.selected_index());
    DEBUG_EXPECT_TRUE(menu.handle_mouse(mouse_event(Kind::move, 6, 3), rect{}));
    DEBUG_EXPECT_TRUE(menu.is_hovered());
    DEBUG_EXPECT_EQ(0, fired);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
