/// @file test_lingshu_tui_pages.cpp
/// @brief T4：五页框架纯逻辑（路由分发表 / 导航与页枚举映射 / 分栏比例钳制 /
///        分栏 bounds / 状态条文本 / 注册表 / 页面切换状态机）（debug::test 框架）
///
/// 覆盖质量门：
/// - 键位路由分发表 tui_route_key：Ctrl+C 恒退出、Esc 焦点语义、Tab 单向循环、
///   数字键 1-5 切页、Ctrl 语义键（T/B/L/G/O）切页、导航方向键作用域、
///   页消费后不兜底；绑定面不含 Ctrl+H/I/J/M（POSIX 保留字节）
/// - 导航下标与页枚举双向映射（含越界钳制）
/// - 分栏比例钳制 [0.1, 0.9] 与 tui_split_bounds 分栏计算（含退化宽度）
/// - 状态条文本含当前页 / 焦点 / 后端端口 / 探活状态
/// - 注册表：五页占位定义、tui_register_page 覆盖与还原
/// - 页面切换状态机：切页同步导航高亮、空页焦点归导航、焦点区往返
/// - 整屏绘制烟雾测试（内存画布，不接真实终端）
/// - T9 鼠标：命中测试纯逻辑（导航项 / 边框 / 分隔条 / 内容区 / 滚轮 / 滚动偏移）、
///   双击判定纯逻辑、tui_handle_mouse 状态更新（单击切页 / 双击激活 / 滚轮移高亮）、
///   分栏薄包装与库件 layout.h 的行为等价
///
/// 交互式控制台画面（五页切换视觉 / 焦点高亮 / resize / Esc 恢复 / 鼠标点击与滚轮）
/// 归人工验收。

#include <debug/test.hpp>

#include <cmath>
#include <cstddef>
#include <string>

#include "UI/Terminal/canvas.h"
#include "UI/Terminal/terminal_ui.h"
#include "ui/lingshu_tui_pages.h"

namespace {

namespace lsh = lingshu;
namespace uterm = ui::terminal;

using lsh::TuiFocusArea;
using lsh::TuiPageId;
using lsh::TuiRouteAction;
using lsh::TuiRouteDecision;

/// 特殊键页键码（terminal_ui_manager::translate_key 口径）
constexpr int kKeyUp = 0x0100;
constexpr int kKeyDown = 0x0101;
constexpr int kKeyHome = 0x0105;
constexpr int kKeyEnd = 0x0106;
constexpr int kKeyPageUp = 0x0107;
constexpr int kKeyPageDown = 0x0108;

constexpr int kEscapeKey = 27;
constexpr int kTabKey = 9;

int ctrl(char letter) {
    return uterm::terminal_ui_manager::ctrl_key(letter);
}

} // namespace

// Ctrl+C 恒退出：两个焦点区、页已消费时都不例外（安全键优先级最高）。
DEBUG_TEST(lingshu_tui_pages, route_ctrl_c_always_quits) {
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(ctrl('C'), TuiFocusArea::nav, false, false,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::quit);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(3, TuiFocusArea::page, false, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::quit);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(ctrl('C'), TuiFocusArea::page, true, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::quit);
}

// Esc 焦点语义：焦点在导航退出；焦点在页清焦点回导航；页已消费时不兜底。
DEBUG_TEST(lingshu_tui_pages, route_esc_semantics) {
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kEscapeKey, TuiFocusArea::nav, false, false,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::quit);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kEscapeKey, TuiFocusArea::page, false, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::focus_nav);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kEscapeKey, TuiFocusArea::page, true, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
}

// Tab 单向循环：页回导航；导航进页仅当页可聚焦；空页焦点留导航（none）。
DEBUG_TEST(lingshu_tui_pages, route_tab_semantics) {
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kTabKey, TuiFocusArea::page, false, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::focus_nav);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kTabKey, TuiFocusArea::nav, false, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::focus_page);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kTabKey, TuiFocusArea::nav, false, false,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
    // 页已消费的 Tab 不切焦点
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kTabKey, TuiFocusArea::nav, true, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
}

// 数字键 1-5 切页（两个焦点区都生效）；0 / 6 及超出 page_count 的键不切页。
DEBUG_TEST(lingshu_tui_pages, route_digit_switch) {
    for (int i = 0; i < lsh::kTuiPageCount; ++i) {
        const TuiRouteDecision d = lsh::tui_route_key(
            '1' + i, TuiFocusArea::nav, false, false, lsh::kTuiPageCount);
        DEBUG_EXPECT_TRUE(d.action_ == TuiRouteAction::switch_page);
        DEBUG_EXPECT_EQ(d.value_, i);
        const TuiRouteDecision d_page = lsh::tui_route_key(
            '1' + i, TuiFocusArea::page, false, true, lsh::kTuiPageCount);
        DEBUG_EXPECT_TRUE(d_page.action_ == TuiRouteAction::switch_page);
        DEBUG_EXPECT_EQ(d_page.value_, i);
    }
    DEBUG_EXPECT_TRUE(lsh::tui_route_key('0', TuiFocusArea::nav, false, false,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key('6', TuiFocusArea::nav, false, false,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
    // page_count 收紧时越界数字键不切页
    DEBUG_EXPECT_TRUE(
        lsh::tui_route_key('4', TuiFocusArea::nav, false, false, 3)
            .action_ == TuiRouteAction::none);
}

// Ctrl 语义键切页：T/B/L/G/O 对应 0-4；Ctrl+H/I/J/M 在绑定面外（返回 none）。
DEBUG_TEST(lingshu_tui_pages, route_ctrl_shortcuts_and_reserved_letters) {
    const char letters[] = {'T', 'B', 'L', 'G', 'O'};
    for (int i = 0; i < 5; ++i) {
        const TuiRouteDecision d = lsh::tui_route_key(
            ctrl(letters[i]), TuiFocusArea::nav, false, false, lsh::kTuiPageCount);
        DEBUG_EXPECT_TRUE(d.action_ == TuiRouteAction::switch_page);
        DEBUG_EXPECT_EQ(d.value_, i);
    }
    // 跨平台保留字母：POSIX 下 8/9/10/13 保留原语义，绑定面必须避开
    const char reserved[] = {'H', 'I', 'J', 'M'};
    for (char letter : reserved) {
        DEBUG_EXPECT_TRUE(lsh::tui_route_key(ctrl(letter), TuiFocusArea::nav, false,
                                             false, lsh::kTuiPageCount)
                              .action_ == TuiRouteAction::none);
    }
}

// 方向 / 翻页 / 首末键只在焦点于导航时交导航（nav_input，value_ = 原键码）；
// 焦点在页时不兜底；左右键不路由。
DEBUG_TEST(lingshu_tui_pages, route_nav_keys_scope) {
    const int nav_keys[] = {kKeyUp, kKeyDown, kKeyHome, kKeyEnd, kKeyPageUp,
                            kKeyPageDown};
    for (int key : nav_keys) {
        const TuiRouteDecision d = lsh::tui_route_key(
            key, TuiFocusArea::nav, false, false, lsh::kTuiPageCount);
        DEBUG_EXPECT_TRUE(d.action_ == TuiRouteAction::nav_input);
        DEBUG_EXPECT_EQ(d.value_, key);
        DEBUG_EXPECT_TRUE(lsh::tui_route_key(key, TuiFocusArea::page, false, true,
                                             lsh::kTuiPageCount)
                              .action_ == TuiRouteAction::none);
    }
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(0x0102, TuiFocusArea::nav, false, false,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(0x0103, TuiFocusArea::nav, false, false,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
}

// 页消费后不走全局兜底（除 Ctrl+C）。
DEBUG_TEST(lingshu_tui_pages, route_page_consumed_blocks_fallback) {
    DEBUG_EXPECT_TRUE(lsh::tui_route_key('3', TuiFocusArea::page, true, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(ctrl('G'), TuiFocusArea::page, true, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
    DEBUG_EXPECT_TRUE(lsh::tui_route_key(kTabKey, TuiFocusArea::page, true, true,
                                         lsh::kTuiPageCount)
                          .action_ == TuiRouteAction::none);
}

// 导航下标与页枚举双向映射；越界下标钳到首末页。
DEBUG_TEST(lingshu_tui_pages, nav_page_mapping) {
    const TuiPageId pages[] = {TuiPageId::chat, TuiPageId::model_server,
                               TuiPageId::library, TuiPageId::model_search,
                               TuiPageId::settings};
    for (int i = 0; i < lsh::kTuiPageCount; ++i) {
        DEBUG_EXPECT_EQ(lsh::tui_nav_index_from_page(pages[i]), i);
        DEBUG_EXPECT_TRUE(lsh::tui_page_from_nav_index(i) == pages[i]);
    }
    DEBUG_EXPECT_TRUE(lsh::tui_page_from_nav_index(-3) == TuiPageId::chat);
    DEBUG_EXPECT_TRUE(lsh::tui_page_from_nav_index(99) == TuiPageId::settings);
}

// 分栏比例钳制到手册口径 [0.1, 0.9]。
DEBUG_TEST(lingshu_tui_pages, ratio_clamp) {
    DEBUG_EXPECT_TRUE(std::fabs(lsh::tui_clamp_nav_ratio(-1.0f) - 0.1f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(lsh::tui_clamp_nav_ratio(0.0f) - 0.1f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(lsh::tui_clamp_nav_ratio(0.35f) - 0.35f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(lsh::tui_clamp_nav_ratio(5.0f) - 0.9f) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(lsh::tui_clamp_nav_ratio(lsh::kTuiNavRatioMin) -
                                lsh::kTuiNavRatioMin) < 1e-6f);
    DEBUG_EXPECT_TRUE(std::fabs(lsh::tui_clamp_nav_ratio(lsh::kTuiNavRatioMax) -
                                lsh::kTuiNavRatioMax) < 1e-6f);
}

// 分栏 bounds：nav + 1 列分隔条 + content 铺满主区；比例越界先钳制；
// 宽度不足 3 列给零宽退化结果。
DEBUG_TEST(lingshu_tui_pages, split_bounds) {
    const uterm::rect main{0, 1, 80, 20};

    lsh::TuiSplitBounds s = lsh::tui_split_bounds(main, lsh::kTuiNavRatioDefault);
    DEBUG_EXPECT_EQ(s.nav_.x, 0);
    DEBUG_EXPECT_EQ(s.nav_.y, 1);
    DEBUG_EXPECT_EQ(s.content_.x, s.nav_.x + s.nav_.width + 1);
    DEBUG_EXPECT_EQ(s.nav_.width + 1 + s.content_.width, 80);
    DEBUG_EXPECT_EQ(s.nav_.height, 20);
    DEBUG_EXPECT_EQ(s.content_.height, 20);
    DEBUG_EXPECT_TRUE(s.nav_.width >= 1);
    DEBUG_EXPECT_TRUE(s.content_.width >= 1);

    // 比例越界先钳到 [0.1, 0.9] 再算分界
    s = lsh::tui_split_bounds(main, -5.0f);
    DEBUG_EXPECT_EQ(s.nav_.width, 8);   // 80 * 0.1
    DEBUG_EXPECT_EQ(s.content_.width, 71);
    s = lsh::tui_split_bounds(main, 9.0f);
    DEBUG_EXPECT_EQ(s.nav_.width, 72);  // 80 * 0.9
    DEBUG_EXPECT_EQ(s.content_.width, 7);

    // 退化宽度：不足 3 列时两侧零宽
    const lsh::TuiSplitBounds deg = lsh::tui_split_bounds(uterm::rect{0, 0, 2, 5}, 0.5f);
    DEBUG_EXPECT_EQ(deg.nav_.width, 0);
    DEBUG_EXPECT_EQ(deg.content_.width, 0);
    const lsh::TuiSplitBounds zero = lsh::tui_split_bounds(uterm::rect{0, 0, 0, 0}, 0.5f);
    DEBUG_EXPECT_EQ(zero.nav_.width, 0);
}

// 状态条文本含当前页标题、焦点、后端端口与探活状态。
DEBUG_TEST(lingshu_tui_pages, status_text) {
    lsh::TuiContext ctx;
    ctx.exe_dir_ = "C:/somewhere";
    ctx.port_ = 9001;
    const std::string nav_text = lsh::tui_build_status_text(
        ctx, TuiPageId::model_search, TuiFocusArea::nav, lsh::kTuiProbeEntryOk);
    DEBUG_EXPECT_TRUE(nav_text.find("模型搜索") != std::string::npos);
    DEBUG_EXPECT_TRUE(nav_text.find("9001") != std::string::npos);
    DEBUG_EXPECT_TRUE(nav_text.find("焦点:导航") != std::string::npos);
    DEBUG_EXPECT_TRUE(nav_text.find(std::string(lsh::kTuiProbeEntryOk)) !=
                      std::string::npos);

    const std::string page_text = lsh::tui_build_status_text(
        ctx, TuiPageId::settings, TuiFocusArea::page, lsh::kTuiProbeEntryOk);
    DEBUG_EXPECT_TRUE(page_text.find("设置") != std::string::npos);
    DEBUG_EXPECT_TRUE(page_text.find("焦点:页内容") != std::string::npos);
}

// 注册表：五页占位定义齐备（标题非空、默认不可聚焦），覆盖后可还原。
DEBUG_TEST(lingshu_tui_pages, registry_defaults_and_override) {
    lsh::tui_setup_pages();
    const TuiPageId pages[] = {TuiPageId::chat, TuiPageId::model_server,
                               TuiPageId::library, TuiPageId::model_search,
                               TuiPageId::settings};
    for (TuiPageId id : pages) {
        const lsh::TuiPageDef* def = lsh::tui_get_page(id);
        DEBUG_EXPECT_TRUE(def != nullptr);
        if (def != nullptr) {
            DEBUG_EXPECT_FALSE(def->title_.empty());
            DEBUG_EXPECT_FALSE(def->focusable_);
            DEBUG_EXPECT_TRUE(def->id_ == id);
        }
    }

    lsh::TuiPageDef custom = lsh::tui_default_page_def(TuiPageId::chat);
    custom.title_ = "临时对话";
    lsh::tui_register_page(custom);
    const lsh::TuiPageDef* got = lsh::tui_get_page(TuiPageId::chat);
    DEBUG_EXPECT_TRUE(got != nullptr);
    if (got != nullptr) {
        DEBUG_EXPECT_TRUE(got->title_ == "临时对话");
    }

    // 还原占位定义，避免污染后续用例
    lsh::tui_register_page(lsh::tui_default_page_def(TuiPageId::chat));
    DEBUG_EXPECT_TRUE(lsh::tui_get_page(TuiPageId::chat)->title_ == "对话");
}

// 复位基线：当前页 = 对话、焦点 = 导航、导航高亮 = 0。
DEBUG_TEST(lingshu_tui_pages, shell_reset_baseline) {
    lsh::tui_setup_pages();
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::chat);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);
    DEBUG_EXPECT_EQ(lsh::tui_nav_highlight(), 0);
}

// 数字键切页状态机：当前页与导航高亮同步。
DEBUG_TEST(lingshu_tui_pages, digit_switch_syncs_nav) {
    lsh::tui_setup_pages();
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key('3') == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::library);
    DEBUG_EXPECT_EQ(lsh::tui_nav_highlight(), 2);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key('5') == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::settings);
    DEBUG_EXPECT_EQ(lsh::tui_nav_highlight(), 4);
    // 未绑定键忽略，不改状态
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key('q') == lsh::TuiKeyResult::ignored);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::settings);
    lsh::tui_setup_pages();  // 复位给后续用例
}

// Ctrl 语义键切页状态机。
DEBUG_TEST(lingshu_tui_pages, ctrl_shortcut_switch_state) {
    lsh::tui_setup_pages();
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(ctrl('G')) == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::model_search);
    DEBUG_EXPECT_EQ(lsh::tui_nav_highlight(), 3);
    lsh::tui_setup_pages();
}

// 方向键在导航焦点下移动高亮并让当前页即时跟随。
DEBUG_TEST(lingshu_tui_pages, nav_arrow_follows_page) {
    lsh::tui_setup_pages();
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kKeyDown) == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::model_server);
    DEBUG_EXPECT_EQ(lsh::tui_nav_highlight(), 1);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kKeyEnd) == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::settings);
    DEBUG_EXPECT_EQ(lsh::tui_nav_highlight(), 4);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kKeyUp) == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::model_search);
    lsh::tui_setup_pages();
}

// 焦点状态机：空页 Tab 焦点留导航；可聚焦页 Tab 进页、页回调消费、
// 切到空页时焦点归导航、Esc 回导航后再 Esc 退出。
DEBUG_TEST(lingshu_tui_pages, focus_gating_and_snap) {
    lsh::tui_setup_pages();

    // 空骨架页（默认对话页）：Tab 不进页
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kTabKey) == lsh::TuiKeyResult::ignored);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);

    // 注册可聚焦对话页（on_key 只消费 x）
    lsh::TuiPageDef focusable = lsh::tui_default_page_def(TuiPageId::chat);
    focusable.focusable_ = true;
    focusable.on_key_ = [](int key, const lsh::TuiContext&, const uterm::rect&,
                           bool) { return key == 'x'; };
    lsh::tui_register_page(focusable);

    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kTabKey) == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::page);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key('x') == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key('x') == lsh::TuiKeyResult::consumed);
    // 未被页消费的键仍走兜底（数字键切页）
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key('2') == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::model_server);
    // 模型服务页为空骨架：切页后焦点归导航
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);

    // 回到可聚焦对话页：Esc 从页焦点回导航，再 Esc 退出
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key('1') == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kTabKey) == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::page);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kEscapeKey) == lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_key(kEscapeKey) == lsh::TuiKeyResult::quit);

    // 还原占位定义并复位，避免污染后续用例
    lsh::tui_register_page(lsh::tui_default_page_def(TuiPageId::chat));
    lsh::tui_setup_pages();
}

// 整屏绘制烟雾测试：内存画布上画整屏与过小终端提示，不接真实终端、不 render。
DEBUG_TEST(lingshu_tui_pages, draw_frame_smoke) {
    lsh::tui_setup_pages();
    lsh::TuiContext ctx;
    ctx.exe_dir_ = "C:/somewhere";
    ctx.port_ = 8765;

    uterm::canvas cvs(80, 24, uterm::colors::opencode::bg);
    lsh::tui_draw_frame(cvs, ctx, 80, 24);
    // 绘制不改路由状态
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::chat);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);

    uterm::canvas tiny(10, 3, uterm::colors::opencode::bg);
    lsh::tui_draw_frame(tiny, ctx, 10, 3);  // 过小：只画提示，不崩
    lsh::tui_setup_pages();
}

// ============================================================
// T9 鼠标：命中测试纯逻辑（导航面板 / 列表内区 / 内容区）
// ============================================================
namespace {

// 80x24 整屏下 tui_draw_frame 的分栏几何：导航 {0,1,8,22}、
// 列表内区 {1,2,6,20}、内容区 {9,1,71,22}（比例 0.11，80 * 0.11 = 8）
const uterm::rect kNavBounds{0, 1, 8, 22};
const uterm::rect kContentBounds{9, 1, 71, 22};

lsh::TuiNavGeometry make_nav(int scroll_offset = 0, int item_height = 1,
                             int item_count = 5) {
    lsh::TuiNavGeometry nav;
    nav.list_bounds_ = uterm::rect{1, 2, 6, 20};
    nav.scroll_offset_ = scroll_offset;
    nav.item_height_ = item_height;
    nav.item_count_ = item_count;
    return nav;
}

uterm::terminal_mouse_event make_mouse(
    uterm::terminal_mouse_event::kind type, int x, int y, int button = 1,
    int wheel_delta = 0) {
    uterm::terminal_mouse_event mouse;
    mouse.type = type;
    mouse.x = x;
    mouse.y = y;
    mouse.button = static_cast<std::uint8_t>(button);
    mouse.wheel_delta = wheel_delta;
    return mouse;
}

}  // namespace

DEBUG_TEST(lingshu_tui_pages, mouse_hit_test) {
    const lsh::TuiNavGeometry nav = make_nav();

    // 单击导航项：行号换算下标
    lsh::TuiMouseHit hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 4), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_select);
    DEBUG_EXPECT_EQ(2, hit.value_);

    // 双击同一项升级为激活
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 4), kNavBounds,
        nav, kContentBounds, true);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_activate);
    DEBUG_EXPECT_EQ(2, hit.value_);

    // 平台直接给的双击事件同样激活
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::double_click, 3, 4),
        kNavBounds, nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_activate);

    // 点在导航边框、分隔条、标题栏、状态条都不命中
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 0, 1), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 8, 5), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 10, 0), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 10, 23), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);

    // 内容区单击 = 聚焦页
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 20, 5), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::content_click);

    // 只认左键：右键与中键不参与
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 4, 2), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 4, 4), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);

    // 移动事件：导航列表内区给悬浮项下标（hover 高亮），导航边框与项外为 none
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::move, 3, 4), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_hover);
    DEBUG_EXPECT_EQ(2, hit.value_);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::move, 0, 1), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::move, 20, 5), kNavBounds,
        nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::content_mouse);

    // 滚轮：导航区给方向，内容区交页面（页面未消费再交回外壳）
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::wheel, 3, 4, 0, 120),
        kNavBounds, nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_wheel);
    DEBUG_EXPECT_EQ(1, hit.value_);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::wheel, 3, 4, 0, -120),
        kNavBounds, nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_wheel);
    DEBUG_EXPECT_EQ(-1, hit.value_);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::wheel, 20, 5, 0, 120),
        kNavBounds, nav, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::content_mouse);

    // 滚动偏移参与下标换算，项外区域不命中
    const lsh::TuiNavGeometry scrolled = make_nav(3);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 2), kNavBounds,
        scrolled, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_select);
    DEBUG_EXPECT_EQ(3, hit.value_);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 21), kNavBounds,
        scrolled, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);

    // 行高 2：同一项占两格，第二格仍归同一项
    const lsh::TuiNavGeometry tall = make_nav(0, 2);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 3), kNavBounds,
        tall, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::nav_select);
    DEBUG_EXPECT_EQ(0, hit.value_);

    // 空列表不命中
    const lsh::TuiNavGeometry empty = make_nav(0, 1, 0);
    hit = lsh::tui_hit_test(
        make_mouse(uterm::terminal_mouse_event::kind::press, 3, 4), kNavBounds,
        empty, kContentBounds, false);
    DEBUG_EXPECT_TRUE(hit.action_ == lsh::TuiMouseAction::none);
}

// 双击判定纯逻辑：时间戳注入，窗口 400ms、位置容差 1 格。
DEBUG_TEST(lingshu_tui_pages, double_click_guard) {
    lsh::TuiDoubleClickGuard guard;
    DEBUG_EXPECT_FALSE(guard.observe(3, 4, 1000));
    DEBUG_EXPECT_TRUE(guard.observe(3, 4, 1300));    // 300ms 内同格
    DEBUG_EXPECT_FALSE(guard.observe(3, 4, 1800));   // 间隔 500ms 超窗
    DEBUG_EXPECT_FALSE(guard.observe(10, 4, 1900));  // 位置相隔 7 格
    DEBUG_EXPECT_TRUE(guard.observe(11, 5, 1950));   // 相邻 1 格容差内
    DEBUG_EXPECT_FALSE(guard.observe(11, 5, 900));   // 时间回退不算双击
    guard.reset();
    DEBUG_EXPECT_FALSE(guard.observe(11, 5, 10000));
}

// tui_handle_mouse 状态更新：单击切页、双击激活、滚轮移高亮、内容区聚焦。
DEBUG_TEST(lingshu_tui_pages, mouse_handle_state) {
    lsh::tui_setup_pages();
    lsh::TuiContext ctx;
    ctx.exe_dir_ = "C:/somewhere";
    ctx.port_ = 8765;
    uterm::canvas cvs(80, 24, uterm::colors::opencode::bg);
    lsh::tui_draw_frame(cvs, ctx, 80, 24);

    // 单击导航第 3 项：切到模型库并同步高亮，焦点落导航
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::press, 3, 4)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::library);
    DEBUG_EXPECT_EQ(2, lsh::tui_nav_highlight());
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);

    // 紧接着再点同格：双击守卫判为激活；页不可聚焦时焦点仍留导航
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::press, 3, 4)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::library);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);

    // 空骨架页点内容区：不改状态
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::press, 20, 5)) ==
                      lsh::TuiKeyResult::ignored);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::library);

    // 滚轮下移高亮并同步切页，滚轮上移回来
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::wheel, 3, 4, 0, -120)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_EQ(3, lsh::tui_nav_highlight());
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::model_search);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::wheel, 3, 4, 0, 120)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_EQ(2, lsh::tui_nav_highlight());

    // 标题栏滚轮不消费
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::wheel, 10, 0, 0, 120)) ==
                      lsh::TuiKeyResult::ignored);

    // 注册可聚焦页后，双击激活把焦点送进页内容区
    lsh::TuiPageDef focusable = lsh::tui_default_page_def(TuiPageId::chat);
    focusable.focusable_ = true;
    lsh::tui_register_page(focusable);
    lsh::tui_draw_frame(cvs, ctx, 80, 24);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::press, 3, 2)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::chat);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::press, 3, 2)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::page);
    // 内容区单击同样进页焦点
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::press, 20, 5)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::page);

    // 还原占位定义并复位，避免污染后续用例
    lsh::tui_register_page(lsh::tui_default_page_def(TuiPageId::chat));
    lsh::tui_setup_pages();
}

// 分栏薄包装与库件 layout.h 的行为等价（T9 反哺验收）。
DEBUG_TEST(lingshu_tui_pages, split_bounds_delegates_to_library) {
    // 比例上下限与库件同源
    DEBUG_EXPECT_TRUE(lsh::kTuiNavRatioMin == uterm::kSplitRatioMin);
    DEBUG_EXPECT_TRUE(lsh::kTuiNavRatioMax == uterm::kSplitRatioMax);
    DEBUG_EXPECT_TRUE(lsh::tui_clamp_nav_ratio(-5.0f) ==
                      uterm::clamp_split_ratio(-5.0f));
    DEBUG_EXPECT_TRUE(lsh::tui_clamp_nav_ratio(9.0f) ==
                      uterm::clamp_split_ratio(9.0f));

    const float ratios[] = {-5.0f, 0.05f, 0.11f, 0.33f, 0.5f, 0.9f, 9.0f};
    const uterm::rect areas[] = {uterm::rect{0, 0, 1, 5}, uterm::rect{0, 0, 2, 5},
                                 uterm::rect{0, 1, 80, 20},
                                 uterm::rect{10, 3, 40, 12},
                                 uterm::rect{0, 0, 0, 0}};
    for (const uterm::rect& area : areas) {
        for (float ratio : ratios) {
            const lsh::TuiSplitBounds mine = lsh::tui_split_bounds(area, ratio);
            const uterm::SplitBounds lib = uterm::split_bounds(
                area, ratio, uterm::split_axis::left_right);
            DEBUG_EXPECT_TRUE(mine.nav_ == lib.first_);
            DEBUG_EXPECT_TRUE(mine.content_ == lib.second_);
        }
    }
}

// 页面鼠标接缝：内容区 move/press/wheel 带 bounds 交当前页，页消费即同步焦点态
DEBUG_TEST(lingshu_tui_pages, mouse_page_seam_and_nav_hover) {
    lsh::tui_setup_pages();
    lsh::TuiContext ctx;
    ctx.exe_dir_ = "C:/somewhere";
    ctx.port_ = 8765;
    uterm::canvas cvs(80, 24, uterm::colors::opencode::bg);
    lsh::tui_draw_frame(cvs, ctx, 80, 24);

    // 导航 hover：消费但不切页，不改焦点
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::move, 3, 4)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_current_page() == TuiPageId::chat);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::nav);

    lsh::TuiPageDef page = lsh::tui_default_page_def(TuiPageId::chat);
    page.focusable_ = true;
    int mouse_calls = 0;
    uterm::rect seen_bounds{};
    int seen_wheel = 0;
    page.on_mouse_ = [&](const uterm::terminal_mouse_event& mouse,
                         const lsh::TuiContext&, const uterm::rect& bounds,
                         bool focused) {
        ++mouse_calls;
        seen_bounds = bounds;
        if (focused && mouse.type == uterm::terminal_mouse_event::kind::wheel) {
            seen_wheel = mouse.wheel_delta;
            return true;
        }
        return mouse.type == uterm::terminal_mouse_event::kind::move;
    };
    lsh::tui_register_page(page);
    lsh::tui_draw_frame(cvs, ctx, 80, 24);

    // 内容区滚轮：页消费，不改导航高亮；焦点同步进入页内容区
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::wheel, 25, 5, 0, -120)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_EQ(1, mouse_calls);
    DEBUG_EXPECT_EQ(-120, seen_wheel);
    DEBUG_EXPECT_TRUE(!seen_bounds.is_empty());
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::page);
    DEBUG_EXPECT_EQ(0, lsh::tui_nav_highlight());

    // 内容区 move：页消费 hover，焦点同步入页
    lsh::tui_setup_pages();
    lsh::tui_register_page(page);
    lsh::tui_draw_frame(cvs, ctx, 80, 24);
    DEBUG_EXPECT_TRUE(lsh::tui_handle_mouse(make_mouse(
                          uterm::terminal_mouse_event::kind::move, 25, 5)) ==
                      lsh::TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lsh::tui_focus_area() == TuiFocusArea::page);

    lsh::tui_register_page(lsh::tui_default_page_def(TuiPageId::chat));
    lsh::tui_setup_pages();
}

// 下载覆盖层背景填充：面板内空白格与边框格均为面板背景色，面板外为底屏色
// （人工验收第 3 项：Ctrl+D 显示时背景不再透出底层五页画面）
DEBUG_TEST(lingshu_tui_pages, overlay_draw_fills_panel_background) {
    namespace uterm = ui::terminal;
    namespace oc = uterm::colors::opencode;
    const auto under_bg = uterm::terminal_color::from_rgb(90, 30, 30);

    lsh::tui_shell_reset();
    uterm::canvas cvs(80, 24, under_bg);
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 80; ++x) {
            cvs.set_cell(x, y, uterm::cell{U'X', oc::fg, under_bg});
        }
    }

    DEBUG_EXPECT_TRUE(lsh::tui_overlay_handle_key(
                          uterm::terminal_ui_manager::ctrl_key('D')) ==
                      lsh::TuiKeyResult::consumed);
    lsh::tui_overlay_draw(cvs, 80, 24);

    const int panel_w = 76;
    const int panel_h = 20;
    const int px = (80 - panel_w) / 2;
    const int py = (24 - panel_h) / 2;
    // 面板外压暗为底屏色
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 0).background == oc::bg);
    DEBUG_EXPECT_TRUE(cvs.get_cell(79, 23).background == oc::bg);
    // 面板边框与内部每一格（含空白行与短行右侧）都填为面板背景色
    for (int y = py; y < py + panel_h; ++y) {
        for (int x = px; x < px + panel_w; ++x) {
            DEBUG_EXPECT_TRUE(cvs.get_cell(x, y).background == oc::input_bg);
        }
    }
    DEBUG_EXPECT_TRUE(cvs.get_cell(px + panel_w - 2, py + panel_h - 2).character == U' ');
    DEBUG_EXPECT_TRUE(cvs.get_cell(px + panel_w - 2, py + panel_h - 2).background ==
                      oc::input_bg);

    lsh::tui_shell_reset();
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}