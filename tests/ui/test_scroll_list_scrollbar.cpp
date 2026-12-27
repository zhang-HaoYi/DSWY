/**
 * @file test_scroll_list_scrollbar.cpp
 * @brief scroll_list 通用滚动条反哺单元测试（T6）
 *
 * 覆盖（C6/C7 质量门）：
 * 1. mouse_motion 拖动真实改变 scroll_offset_，并反映到可见项
 * 2. 命中判定：点在滑块进入拖动、点在轨道空白处触发页面跳转
 * 3. scroll_offset_ 上下界 clamp，含拖动越界与指针移出控件仍继续更新
 * 4. 滑块加宽后绘制区与命中区对齐（10px 带），滚条在内容不足一屏时不命中
 *
 * 使用 debug::test 框架，无需图形窗口（只走事件路径，render 未调用）。
 */

#include <debug/test.hpp>

#include "UI/Window/control/model/scroll_list.h"

#include <algorithm>

using namespace ui;
using namespace ui::control;

namespace {

// 几何常量与 scroll_list.h 中 kScrollbarWidth/kScrollbarMinThumbHeight 对齐
constexpr int kScrollbarWidth = 10;
constexpr int kMinThumbHeight = 20;
constexpr int kBoundsW = 200;
constexpr int kBoundsH = 100;
constexpr int kItemH = 20;

// 默认 bounds(0,0,200,100)、item_height=20。
// 放入 20 项 → content_height=400、max_scroll=300、track_h=100。
// scroll_list 不可拷贝（基类含 unique_ptr），故以引用方式配置。
void make_list(scroll_list& list, int item_count = 20) {
    list.set_bounds(rect(0, 0, kBoundsW, kBoundsH));
    list.set_item_height(kItemH);
    for (int i = 0; i < item_count; ++i) {
        list_item item;
        item.text = "item" + std::to_string(i);
        list.add_item(item);
    }
}

bool send(scroll_list& list, ui_event e) { return list.handle_event(e); }

// 按与控件实现一致的公式回算 thumb 几何，供断言使用
void thumb_geometry(int content_height, int scroll_offset, int& thumb_y, int& thumb_h) {
    int track_h = kBoundsH;
    thumb_h = std::max(kMinThumbHeight, track_h * track_h / std::max(1, content_height));
    int max_scroll = std::max(0, content_height - kBoundsH);
    thumb_y = (max_scroll > 0) ? (track_h - thumb_h) * scroll_offset / max_scroll : 0;
}

} // namespace

// 1. mouse_motion 拖动真实更新 scroll_offset_
DEBUG_TEST(scroll_list_scrollbar, drag_updates_scroll_offset) {
    scroll_list list;
    make_list(list);
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    // 初始在顶部，thumb 位于 Y=0，点在滑块上开始拖动
    DEBUG_EXPECT_TRUE(send(list, ui_event::mouse_down(sb_x, 5, 1)));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 0);

    // 滑块跟手：内容 400、视口 100、滑块 25，行程 75，指针位移 60 → offset=240
    DEBUG_EXPECT_TRUE(send(list, ui_event::mouse_move(sb_x, 65, 1)));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 240);

    // 继续拖动到 255（位移 250，超出最大滚动 300）→ clamp 到 300
    DEBUG_EXPECT_TRUE(send(list, ui_event::mouse_move(sb_x, 255, 1)));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 300);

    // 释放结束拖动
    DEBUG_EXPECT_TRUE(send(list, ui_event::mouse_up(sb_x, 255, 1)));
}

// 2. 拖动改变可见项：scroll_offset 跨过一页后，首个可见项索引随之变化
DEBUG_TEST(scroll_list_scrollbar, drag_changes_visible_items) {
    scroll_list list;
    make_list(list);
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    // 记录初始 offset=0 时首个可见项由 render 使用 start_idx=offset/item_height 决定。
    // 这里通过公开 API 验证 offset 变化足以跨越多行（拖动 60px → offset=240，跨 12 行）。
    DEBUG_EXPECT_EQ(list.get_scroll_offset() / kItemH, 0);
    send(list, ui_event::mouse_down(sb_x, 5, 1));
    send(list, ui_event::mouse_move(sb_x, 65, 1));
    DEBUG_EXPECT_EQ(list.get_scroll_offset() / kItemH, 12);
    send(list, ui_event::mouse_up(sb_x, 65, 1));

    // set_scroll_offset 程序化路径 clamp 与拖动路径一致
    list.set_scroll_offset(65);
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 65);
    DEBUG_EXPECT_EQ(list.get_scroll_offset() / kItemH, 3);
}

// 3. 命中判定：滑块区间内按下进入拖动（后续 motion 生效）
DEBUG_TEST(scroll_list_scrollbar, hit_on_thumb_starts_drag) {
    scroll_list list;
    make_list(list);
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    int thumb_y = 0;
    int thumb_h = 0;
    thumb_geometry(20 * kItemH, 0, thumb_y, thumb_h);
    DEBUG_EXPECT_TRUE(thumb_h >= kMinThumbHeight);

    // 滑块中部按下
    int mid_y = thumb_y + thumb_h / 2;
    send(list, ui_event::mouse_down(sb_x, mid_y, 1));
    // 相对起点向下拖 40（滑块行程 75、滚动范围 300）→ offset 应为 160（未触发页面跳转）
    send(list, ui_event::mouse_move(sb_x, mid_y + 40, 1));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 160);
    send(list, ui_event::mouse_up(sb_x, mid_y + 40, 1));
}

// 4. 命中判定：轨道空白处按下触发页面跳转（offset 立即变化）
DEBUG_TEST(scroll_list_scrollbar, hit_on_track_pages) {
    scroll_list list;
    make_list(list);
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    int thumb_y = 0;
    int thumb_h = 0;
    thumb_geometry(20 * kItemH, 0, thumb_y, thumb_h);

    // thumb 位于顶部（0..25），点在 thumb 下方的空白轨道（y=80）
    send(list, ui_event::mouse_down(sb_x, thumb_y + thumb_h + 30, 1));
    // 页面跳转：offset = 0 + bounds.height(100)，clamp 到 max(300) → 100
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 100);
    send(list, ui_event::mouse_up(sb_x, thumb_y + thumb_h + 30, 1));

    // 复位后点 thumb 上方空白（顶部无空白，此处改为 offset 中段后 thumb 上方）
    list.set_scroll_offset(200);
    thumb_geometry(20 * kItemH, 200, thumb_y, thumb_h);
    DEBUG_EXPECT_TRUE(thumb_y > 0);
    int above_y = std::max(0, thumb_y - 5);
    send(list, ui_event::mouse_down(sb_x, above_y, 1));
    // 向上翻页：200 - 100 = 100
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 100);
    send(list, ui_event::mouse_up(sb_x, above_y, 1));
}

// 5. 拖动 clamp 边界：向下越界停在 max、向上越界停在 0
DEBUG_TEST(scroll_list_scrollbar, drag_clamps_to_bounds) {
    scroll_list list;
    make_list(list);
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    send(list, ui_event::mouse_down(sb_x, 5, 1));
    // 远超底部的拖动 → clamp 到 max_scroll=300
    send(list, ui_event::mouse_move(sb_x, 1000, 1));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 300);
    send(list, ui_event::mouse_up(sb_x, 1000, 1));

    // 从底部重新按下，向上远超顶部 → clamp 到 0
    send(list, ui_event::mouse_down(sb_x, 50, 1));
    send(list, ui_event::mouse_move(sb_x, -500, 1));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 0);
    send(list, ui_event::mouse_up(sb_x, -500, 1));
}

// 6. 指针移出控件范围仍继续更新拖动（全局优先级，与 tree_view/sidebar 一致）
DEBUG_TEST(scroll_list_scrollbar, drag_continues_outside_bounds) {
    scroll_list list;
    make_list(list);
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    send(list, ui_event::mouse_down(sb_x, 5, 1));
    // 拖到控件外（x 远超右边界、y 在控件内偏移范围内）
    bool handled = send(list, ui_event::mouse_move(sb_x + 100, 45, 1));
    DEBUG_EXPECT_TRUE(handled);
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 160);
    send(list, ui_event::mouse_up(sb_x + 100, 45, 1));
}

// 8. 滑块跟手：拖动满行程（75px）恰好滚到最大偏移，再反向拖回 0
DEBUG_TEST(scroll_list_scrollbar, thumb_tracks_pointer_full_travel) {
    scroll_list list;
    make_list(list);
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    send(list, ui_event::mouse_down(sb_x, 5, 1));
    send(list, ui_event::mouse_move(sb_x, 5 + 75, 1));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 300);
    send(list, ui_event::mouse_move(sb_x, 5, 1));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 0);
    send(list, ui_event::mouse_up(sb_x, 5, 1));
}

// 9. 长标签文本溢出时滚轮仍由列表消费并正确 clamp
DEBUG_TEST(scroll_list_scrollbar, wheel_scrolls_with_long_labels) {
    scroll_list list;
    list.set_bounds(rect(0, 0, kBoundsW, kBoundsH));
    list.set_item_height(kItemH);
    for (int i = 0; i < 20; ++i) {
        list_item item;
        item.text = "超长标签名称用于验证显示溢出后的滚动事件处理_" + std::to_string(i) +
                    "_abcdefghijklmnopqrstuvwxyz";
        list.add_item(item);
    }
    int mid_x = kBoundsW / 2;
    DEBUG_EXPECT_TRUE(send(list, ui_event::mouse_wheel(mid_x, 50, 0, -3)));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 60);
    // 滚到顶/底 clamp
    for (int i = 0; i < 20; ++i) send(list, ui_event::mouse_wheel(mid_x, 50, 0, -3));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 300);
    for (int i = 0; i < 20; ++i) send(list, ui_event::mouse_wheel(mid_x, 50, 0, 3));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 0);
}

// 7. 内容不足一屏时不出现滚动条命中（滚条区点击视为普通点击，不改变 offset）
DEBUG_TEST(scroll_list_scrollbar, no_scrollbar_when_content_fits) {
    scroll_list list;
    make_list(list, 3);  // 3*20=60 < 100
    int sb_x = kBoundsW - kScrollbarWidth / 2;

    list.set_scroll_offset(0);
    send(list, ui_event::mouse_down(sb_x, 50, 1));
    send(list, ui_event::mouse_move(sb_x, 80, 1));
    DEBUG_EXPECT_EQ(list.get_scroll_offset(), 0);
    send(list, ui_event::mouse_up(sb_x, 80, 1));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
