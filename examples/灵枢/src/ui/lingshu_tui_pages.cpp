/**
 * @file lingshu_tui_pages.cpp
 * @brief 灵枢终端 TUI 五页框架实现（T4）
 *
 * 状态与注册表都是函数内静态（Meyers 单例）：注册表惰性装入五页占位定义，
 * 外壳状态由 tui_setup_pages 复位。绘制走「标题栏 / 分栏主区 / 状态条」三段，
 * 分栏用 tui_split_bounds 纯函数按当帧尺寸重算（T9 起它是库件
 * include/UI/Terminal/layout.h 的薄包装；仍不依赖 split_panel：导航是
 * list_view 独立类不是控件树成员、本框架不做分割条拖拽，选型理由见
 * docs/开发手册/examples/灵枢/tui.md 第 5 章）。键位决策全部经 tui_route_key
 * 纯函数，状态更新集中在 tui_handle_key，便于单测钉住。
 *
 * T9 起补鼠标交互：鼠标事件经自写命中测试 tui_hit_test 分派到导航与内容两区
 * （单击切页、双击激活、滚轮移高亮、内容区聚焦），双击判定走
 * TuiDoubleClickGuard 纯逻辑，两者都可直接单测。
 *
 * 约束 C1：不被 LINGSHU_BUILD_UI 包裹；约束 C7：只 include UI/Terminal 头
 * 与本例自有头；约束 C10：只依赖控制台 VT 输出与原始输入。
 */

#include "ui/lingshu_tui_pages.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>

#include "UI/Terminal/control/list_view.h"
#include "UI/Terminal/layout.h"
#include "UI/Terminal/primitives.h"
#include "UI/Terminal/terminal_ui.h"
#include "UI/Terminal/text_utils.h"

namespace lingshu {
namespace {

namespace oc = ui::terminal::colors::opencode;
namespace ut = ui::terminal::utils;

using TuiRect = ui::terminal::rect;
using TuiMouseEvent = ui::terminal::terminal_mouse_event;

/// 五页标题表（下标即导航下标，顺序与 TuiPageId 一致）
constexpr std::array<std::string_view, kTuiPageCount> kPageTitles = {
    "对话", "模型服务", "模型库", "模型搜索", "设置"};

/// Esc（ASCII ESC）
constexpr int kEscapeKey = 27;

/// Tab（ASCII HT；POSIX raw 下 Ctrl+I 同字节，语义按 Tab 处理）
constexpr int kTabKey = 9;

/// 原始模式下 Ctrl+C 的控制字节
constexpr int kCtrlCByte = 3;

/// 特殊键页键码（terminal_ui_manager::translate_key 口径）
constexpr int kKeyUp = 0x0100;
constexpr int kKeyDown = 0x0101;
constexpr int kKeyHome = 0x0105;
constexpr int kKeyEnd = 0x0106;
constexpr int kKeyPageUp = 0x0107;
constexpr int kKeyPageDown = 0x0108;
constexpr int kEnterKey = '\r';

/// 外壳状态：导航列表、当前页、焦点区间、上一帧布局与上下文缓存（页按键接缝用）
struct TuiShellState {
    ui::terminal::list_view nav_;
    TuiPageId page_ = TuiPageId::chat;
    TuiFocusArea focus_ = TuiFocusArea::nav;
    TuiRect nav_bounds_{};
    TuiRect content_bounds_{};
    TuiContext ctx_{};
    TuiDoubleClickGuard double_click_;  ///< 鼠标双击判定（T9）
    bool nav_hover_ = false;            ///< 鼠标悬浮导航区（标题配色反馈）
};

/// 当前时间戳（毫秒）：双击判定的时间源
long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// 导航列表几何：与 draw_nav_panel 的 render 内区口径一致（面板边框内缩 1 列）
TuiNavGeometry make_nav_geometry(const TuiShellState& s) {
    TuiNavGeometry nav;
    nav.list_bounds_ = TuiRect{s.nav_bounds_.x + 1, s.nav_bounds_.y + 1,
                              s.nav_bounds_.width - 2, s.nav_bounds_.height - 2};
    nav.scroll_offset_ = s.nav_.get_scroll_offset();
    nav.item_height_ = s.nav_.get_config().item_height;
    nav.item_count_ = static_cast<int>(s.nav_.item_count());
    return nav;
}

/// 页面注册表（五页定长数组，惰性装入占位定义）
struct TuiRegistry {
    std::array<TuiPageDef, kTuiPageCount> pages_;
};

TuiShellState& shell() {
    static TuiShellState state;
    return state;
}

/// 装入五页占位定义（首次访问注册表时执行一次）
TuiRegistry make_default_registry() {
    TuiRegistry reg;
    for (int i = 0; i < kTuiPageCount; ++i) {
        reg.pages_[static_cast<std::size_t>(i)] =
            tui_default_page_def(static_cast<TuiPageId>(i));
    }
    return reg;
}

TuiRegistry& registry() {
    static TuiRegistry reg = make_default_registry();
    return reg;
}

/// 按注册表重建导航项（项文本 = 数字键提示 + 页标题）
void rebuild_nav_items() {
    TuiShellState& s = shell();
    s.nav_.clear_items();
    for (int i = 0; i < kTuiPageCount; ++i) {
        const TuiPageDef& def =
            registry().pages_[static_cast<std::size_t>(i)];
        s.nav_.add_item(
            ui::terminal::list_view_item(i, std::to_string(i + 1) + " " + def.title_));
    }
    s.nav_.set_highlight(0);
}

/// 当前页定义（下标经 nav 映射，恒有效）
const TuiPageDef& current_page_def() {
    const TuiShellState& s = shell();
    return registry().pages_[static_cast<std::size_t>(tui_nav_index_from_page(s.page_))];
}

/// 空骨架页绘制：页标题（边框标题）之外的占位说明 + 页内状态行
void draw_default_page(ui::terminal::canvas& cvs, const TuiContext& ctx,
                       const TuiRect& inner, const TuiPageDef& def,
                       bool focused, TuiFocusArea focus) {
    (void)ctx;
    if (inner.is_empty()) {
        return;
    }

    // 居中占位说明（真实内容由 T5-T7 页面文件填充）
    ui::terminal::primitives::draw_aligned_text(
        cvs, inner, "「" + def.title_ + "」页骨架（占位：真实内容由 T5-T7 填充）",
        ui::terminal::horizontal_align::center,
        ui::terminal::vertical_align::center, oc::accent, oc::bg,
        ui::terminal::cell_flags::bold);

    // 页内状态行（内区最后一行）
    std::string status_line;
    if (!def.focusable_) {
        status_line = "页内状态：无可聚焦控件（焦点常驻导航，Tab 不进入页区）";
    } else if (focus == TuiFocusArea::page) {
        status_line = "页内状态：可聚焦 · 焦点在页（Esc / Tab 回导航）";
    } else {
        status_line = "页内状态：可聚焦 · 焦点在导航（Tab 进入页区）";
    }
    ui::terminal::primitives::draw_aligned_text(
        cvs, TuiRect{inner.x, inner.y + inner.height - 1, inner.width, 1},
        status_line, ui::terminal::horizontal_align::center,
        ui::terminal::vertical_align::top, focused ? oc::fg : oc::dim, oc::bg);
}

/// 导航区绘制：边框标题（焦点时 accent）+ list_view（焦点配色随焦点区切换）
void draw_nav_panel(ui::terminal::canvas& cvs, const TuiRect& nav, bool focused) {
    if (nav.width < 5 || nav.height < 4) {
        return;
    }
    const bool nav_highlight = focused || shell().nav_hover_;
    ui::terminal::primitives::draw_titled_border(
        cvs, nav, "导航", ui::terminal::border_style::single, oc::border, oc::bg,
        nav_highlight ? oc::accent : oc::dim, oc::bg);

    ui::terminal::list_view_config& cfg = shell().nav_.get_config();
    if (focused) {
        cfg.selected_fg = oc::bg;
        cfg.selected_bg = oc::accent;
    } else {
        cfg.selected_fg = oc::fg;
        cfg.selected_bg = oc::dim;
    }
    // 悬浮高亮：区别于键盘焦点选中，move 事件即可点亮鼠标所在项
    cfg.hover_fg = oc::bg;
    cfg.hover_bg = nav_highlight ? oc::accent : oc::dim;
    shell().nav_.render(
        cvs, TuiRect{nav.x + 1, nav.y + 1, nav.width - 2, nav.height - 2});
}

/// 内容区绘制：边框标题（焦点时 accent）+ 页回调或空骨架
void draw_content_panel(ui::terminal::canvas& cvs, const TuiContext& ctx,
                        const TuiRect& content, const TuiPageDef& def, bool focused) {
    if (content.width < 6 || content.height < 4) {
        return;
    }
    ui::terminal::primitives::draw_titled_border(
        cvs, content, def.title_, ui::terminal::border_style::single, oc::border,
        oc::bg, focused ? oc::accent : oc::title, oc::bg);

    const TuiRect inner{content.x + 1, content.y + 1, content.width - 2,
                        content.height - 2};
    if (def.draw_) {
        def.draw_(cvs, ctx, inner, focused);
    } else {
        draw_default_page(cvs, ctx, inner, def, focused, shell().focus_);
    }
}

/// 两区之间画 1 列竖分隔条
void draw_splitter(ui::terminal::canvas& cvs, const TuiRect& nav, const TuiRect& main) {
    if (nav.width <= 0 || nav.height <= 0) {
        return;
    }
    const int x = nav.x + nav.width;
    for (int y = main.y; y < main.y + main.height; ++y) {
        cvs.draw_text({x, y}, "│", oc::border, oc::bg);
    }
}

/// 是否为导航区消费的方向 / 翻页 / 首末键
bool is_nav_key(int key) {
    return key == kKeyUp || key == kKeyDown || key == kKeyHome ||
           key == kKeyEnd || key == kKeyPageUp || key == kKeyPageDown;
}

} // namespace

TuiRouteDecision tui_route_key(int key, TuiFocusArea focus, bool page_consumed,
                               bool page_focusable, int page_count) {
    TuiRouteDecision decision;

    // Ctrl+C 恒退出：安全键优先级最高，不被页按键回调消费
    if (key == kCtrlCByte ||
        key == ui::terminal::terminal_ui_manager::ctrl_key('C')) {
        decision.action_ = TuiRouteAction::quit;
        return decision;
    }

    // 页内已消费：不再走全局兜底
    if (page_consumed) {
        return decision;
    }

    // Esc：焦点在页则清焦点回导航；焦点在导航则退出
    if (key == kEscapeKey) {
        decision.action_ = (focus == TuiFocusArea::page)
                               ? TuiRouteAction::focus_nav
                               : TuiRouteAction::quit;
        return decision;
    }

    // Tab 单向循环（Shift+Tab 无独立键码）：页回导航；导航进页仅在页可聚焦时
    if (key == kTabKey) {
        if (focus == TuiFocusArea::page) {
            decision.action_ = TuiRouteAction::focus_nav;
        } else if (page_focusable) {
            decision.action_ = TuiRouteAction::focus_page;
        }
        return decision;
    }

    // 数字键 1-5 直接切页（无修饰，两个焦点区都生效）
    if (key >= '1' && key < '1' + page_count) {
        decision.action_ = TuiRouteAction::switch_page;
        decision.value_ = key - '1';
        return decision;
    }

    // Ctrl 语义键切页（T=对话 B=模型服务 L=模型库 G=模型搜索 O=设置；
    // 避开 Ctrl+H/I/J/M 与 Ctrl+V 粘贴键）
    struct CtrlShortcut {
        int key_;
        int page_;
    };
    constexpr CtrlShortcut kShortcuts[] = {
        {ui::terminal::terminal_ui_manager::ctrl_key('T'), 0},
        {ui::terminal::terminal_ui_manager::ctrl_key('B'), 1},
        {ui::terminal::terminal_ui_manager::ctrl_key('L'), 2},
        {ui::terminal::terminal_ui_manager::ctrl_key('G'), 3},
        {ui::terminal::terminal_ui_manager::ctrl_key('O'), 4},
    };
    for (const CtrlShortcut& shortcut : kShortcuts) {
        if (key == shortcut.key_ && shortcut.page_ < page_count) {
            decision.action_ = TuiRouteAction::switch_page;
            decision.value_ = shortcut.page_;
            return decision;
        }
    }

    // 方向 / 翻页 / 首末键：只在焦点于导航时交导航列表（焦点在页时先给页回调，
    // 未消费也不兜底，留给后续任务的页内控件）
    if (focus == TuiFocusArea::nav && is_nav_key(key)) {
        decision.action_ = TuiRouteAction::nav_input;
        decision.value_ = key;
    }
    return decision;
}

TuiPageId tui_page_from_nav_index(int index) {
    const int clamped = (index < 0)
                            ? 0
                            : ((index >= kTuiPageCount) ? kTuiPageCount - 1 : index);
    return static_cast<TuiPageId>(clamped);
}

int tui_nav_index_from_page(TuiPageId page) {
    int index = static_cast<int>(page);
    if (index < 0) {
        index = 0;
    }
    if (index >= kTuiPageCount) {
        index = kTuiPageCount - 1;
    }
    return index;
}

float tui_clamp_nav_ratio(float ratio) {
    // T9 反哺：比例钳制已泛化进库件 layout.h，这里只做薄包装维持项目口径
    return ui::terminal::clamp_split_ratio(ratio, kTuiNavRatioMin, kTuiNavRatioMax);
}

TuiSplitBounds tui_split_bounds(const TuiRect& main, float ratio) {
    // T9 反哺：矩形二分已进库件 layout.h，包装保持 nav_ / content_ 的项目命名，
    // 分栏轴向固定左右，行为与反哺前逐项一致
    const ui::terminal::SplitBounds split = ui::terminal::split_bounds(
        main, ratio, ui::terminal::split_axis::left_right);
    TuiSplitBounds bounds;
    bounds.nav_ = split.first_;
    bounds.content_ = split.second_;
    return bounds;
}

std::string tui_build_status_text(const TuiContext& ctx, TuiPageId page,
                                  TuiFocusArea focus, std::string_view probe_state) {
    std::string text = tui_default_page_def(page).title_;
    text += "  焦点:";
    text += (focus == TuiFocusArea::nav) ? "导航" : "页内容";
    text += "  后端 127.0.0.1:";
    text += std::to_string(ctx.port_);
    text += "  探活:";
    text += probe_state;
    text += "  | 1-5 切页 Tab 切焦点 方向键导航 Esc 退出";
    return text;
}

TuiPageDef tui_default_page_def(TuiPageId page) {
    const int index = tui_nav_index_from_page(page);
    TuiPageDef def;
    def.id_ = page;
    def.title_ = std::string(kPageTitles[static_cast<std::size_t>(index)]);
    def.focusable_ = false;
    return def;
}

void tui_register_page(const TuiPageDef& def) {
    const int index = static_cast<int>(def.id_);
    if (index < 0 || index >= kTuiPageCount) {
        return;
    }
    registry().pages_[static_cast<std::size_t>(index)] = def;
}

const TuiPageDef* tui_get_page(TuiPageId page) {
    const int index = static_cast<int>(page);
    if (index < 0 || index >= kTuiPageCount) {
        return nullptr;
    }
    return &registry().pages_[static_cast<std::size_t>(index)];
}

void tui_setup_pages() {
    // 先触达注册表（装入占位定义或 T5-T7 自注册的覆盖项），再重建导航与复位外壳
    (void)registry();
    rebuild_nav_items();
    tui_shell_reset();
}

void tui_draw_frame(ui::terminal::canvas& cvs, const TuiContext& ctx, int width,
                    int height) {
    cvs.clear(oc::bg);
    if (width < kTuiMinFrameWidth || height < kTuiMinFrameHeight) {
        ui::terminal::primitives::draw_aligned_text(
            cvs, TuiRect{0, 0, width, height},
            "终端过小（最小 24x8），请调整窗口",
            ui::terminal::horizontal_align::center,
            ui::terminal::vertical_align::center, oc::dim, oc::bg);
        return;
    }

    TuiShellState& s = shell();
    s.ctx_ = ctx;

    // 顶部标题栏：居中「灵枢 TUI · 当前页名」
    ut::draw_title(cvs, 0, width,
                   "灵枢 TUI · " + current_page_def().title_, oc::title, oc::bg);

    // 主区分栏（每次 resize 后按新尺寸重算，比例经 tui_clamp_nav_ratio 钳制）
    const TuiRect main{0, 1, width, height - 2};
    const TuiSplitBounds split = tui_split_bounds(main, kTuiNavRatioDefault);
    s.nav_bounds_ = split.nav_;
    s.content_bounds_ = split.content_;
    draw_splitter(cvs, split.nav_, main);
    draw_nav_panel(cvs, split.nav_, s.focus_ == TuiFocusArea::nav);
    draw_content_panel(cvs, ctx, split.content_, current_page_def(),
                       s.focus_ == TuiFocusArea::page);

    // 底部状态条：当前页 / 焦点 / 后端地址与探活状态 / 键位提示
    ut::draw_status_bar(cvs, height - 1, width,
                        tui_build_status_text(ctx, s.page_, s.focus_, kTuiProbeEntryOk));
}

TuiKeyResult tui_handle_key(int key) {
    TuiShellState& s = shell();
    const TuiPageDef& page = current_page_def();

    // 焦点在页内容区时先给页按键回调（只改页状态，画面下帧统一重画）
    bool page_consumed = false;
    if (s.focus_ == TuiFocusArea::page && page.on_key_) {
        page_consumed = page.on_key_(key, s.ctx_, s.content_bounds_, true);
    }

    const TuiRouteDecision decision = tui_route_key(
        key, s.focus_, page_consumed, page.focusable_, kTuiPageCount);
    if (decision.action_ == TuiRouteAction::quit) {
        return TuiKeyResult::quit;
    }
    if (page_consumed) {
        return TuiKeyResult::consumed;
    }

    switch (decision.action_) {
        case TuiRouteAction::focus_page:
            s.focus_ = TuiFocusArea::page;
            break;
        case TuiRouteAction::focus_nav:
            s.focus_ = TuiFocusArea::nav;
            break;
        case TuiRouteAction::switch_page:
            s.page_ = tui_page_from_nav_index(decision.value_);
            s.nav_.set_highlight(decision.value_);
            // 空页（不可聚焦）拿不到焦点时归导航
            if (!registry().pages_[static_cast<std::size_t>(decision.value_)].focusable_) {
                s.focus_ = TuiFocusArea::nav;
            }
            break;
        case TuiRouteAction::nav_input:
            s.nav_.handle_key(decision.value_);
            s.page_ = tui_page_from_nav_index(s.nav_.get_highlight());
            break;
        case TuiRouteAction::none:
        default:
            return TuiKeyResult::ignored;
    }
    return TuiKeyResult::consumed;
}

bool TuiDoubleClickGuard::observe(int x, int y, long long timestamp_ms) {
    bool double_click = false;
    if (has_last_) {
        const long long gap = timestamp_ms - last_ms_;
        double_click = gap >= 0 && gap <= kTuiDoubleClickMs &&
                       std::abs(x - last_x_) <= kTuiDoubleClickSlop &&
                       std::abs(y - last_y_) <= kTuiDoubleClickSlop;
    }
    has_last_ = true;
    last_x_ = x;
    last_y_ = y;
    last_ms_ = timestamp_ms;
    return double_click;
}

void TuiDoubleClickGuard::reset() {
    has_last_ = false;
    last_x_ = 0;
    last_y_ = 0;
    last_ms_ = 0;
}

TuiMouseHit tui_hit_test(const TuiMouseEvent& mouse, const TuiRect& nav_bounds,
                         const TuiNavGeometry& nav, const TuiRect& content_bounds,
                         bool double_click) {
    TuiMouseHit hit;

    // 滚轮：导航区上下移高亮；内容区交页面（未消费则外壳忽略）
    if (mouse.type == TuiMouseEvent::kind::wheel) {
        if (nav_bounds.contains(mouse.x, mouse.y)) {
            hit.action_ = TuiMouseAction::nav_wheel;
            hit.value_ = (mouse.wheel_delta >= 0) ? 1 : -1;
        } else if (content_bounds.contains(mouse.x, mouse.y)) {
            hit.action_ = TuiMouseAction::content_mouse;
        }
        return hit;
    }

    // 移动：导航列表内区产生悬浮高亮；内容区交页面（未消费则忽略）
    if (mouse.type == TuiMouseEvent::kind::move) {
        if (content_bounds.contains(mouse.x, mouse.y)) {
            hit.action_ = TuiMouseAction::content_mouse;
            return hit;
        }
        if (nav.item_height_ <= 0 || nav.item_count_ <= 0) {
            return hit;
        }
        const TuiRect& list = nav.list_bounds_;
        if (mouse.x < list.x || mouse.x >= list.x + list.width ||
            mouse.y < list.y || mouse.y >= list.y + list.height) {
            return hit;
        }
        const int row = (mouse.y - list.y) / nav.item_height_;
        const int index = nav.scroll_offset_ + row;
        if (index >= 0 && index < nav.item_count_) {
            hit.action_ = TuiMouseAction::nav_hover;
            hit.value_ = index;
        }
        return hit;
    }

    // 按下（含平台直接给的双击事件）：只认左键，右键与中键不参与
    const bool press = (mouse.type == TuiMouseEvent::kind::press ||
                        mouse.type == TuiMouseEvent::kind::double_click);
    if (!press || mouse.button != 1) {
        return hit;
    }

    if (content_bounds.contains(mouse.x, mouse.y)) {
        hit.action_ = TuiMouseAction::content_click;
        return hit;
    }
    if (!nav_bounds.contains(mouse.x, mouse.y)) {
        return hit;
    }

    // 导航列表内区：行号换算项下标（含滚动偏移）；边框与项外区域不命中
    const TuiRect& list = nav.list_bounds_;
    if (nav.item_height_ <= 0 || nav.item_count_ <= 0) {
        return hit;
    }
    if (mouse.x < list.x || mouse.x >= list.x + list.width ||
        mouse.y < list.y || mouse.y >= list.y + list.height) {
        return hit;
    }
    const int row = (mouse.y - list.y) / nav.item_height_;
    const int index = nav.scroll_offset_ + row;
    if (index < 0 || index >= nav.item_count_) {
        return hit;
    }
    // 平台直接给的双击事件与调用方传入的双击判定等价
    const bool activate = double_click ||
                          mouse.type == TuiMouseEvent::kind::double_click;
    hit.action_ = activate ? TuiMouseAction::nav_activate
                           : TuiMouseAction::nav_select;
    hit.value_ = index;
    return hit;
}

TuiKeyResult tui_handle_mouse(const TuiMouseEvent& mouse) {
    TuiShellState& s = shell();

    // 1. 内容区鼠标优先交当前页：move/hover、press/double_click、wheel 均带内容区 bounds
    //    页内消费即完成对应动作并同步焦点态，无需先切换焦点或按方向键
    const TuiPageDef& page = current_page_def();
    if (page.on_mouse_ && s.content_bounds_.contains(mouse.x, mouse.y)) {
        const bool consumed = page.on_mouse_(mouse, s.ctx_, s.content_bounds_, true);
        if (consumed) {
            s.nav_hover_ = false;
            s.nav_.set_hovered(false);
            if (page.focusable_) {
                s.focus_ = TuiFocusArea::page;
            }
            return TuiKeyResult::consumed;
        }
    }

    const bool press = (mouse.type == TuiMouseEvent::kind::press ||
                        mouse.type == TuiMouseEvent::kind::double_click);
    bool double_click = false;
    if (press) {
        // 平台双击事件直接认，否则由双击守卫按时间与位置判定
        double_click = s.double_click_.observe(mouse.x, mouse.y, now_ms()) ||
                       mouse.type == TuiMouseEvent::kind::double_click;
    }

    const TuiNavGeometry nav = make_nav_geometry(s);
    const TuiMouseHit hit =
        tui_hit_test(mouse, s.nav_bounds_, nav, s.content_bounds_, double_click);
    const TuiRect list = s.nav_.get_config().show_scrollbar
                             ? TuiRect{nav.list_bounds_.x, nav.list_bounds_.y,
                                       nav.list_bounds_.width - 1,
                                       nav.list_bounds_.height}
                             : nav.list_bounds_;

    switch (hit.action_) {
        case TuiMouseAction::nav_hover: {
            s.nav_hover_ = true;
            s.nav_.handle_mouse(mouse, list);
            return TuiKeyResult::consumed;
        }
        case TuiMouseAction::nav_select:
        case TuiMouseAction::nav_activate: {
            s.nav_hover_ = true;
            s.nav_.set_hovered(true);
            s.page_ = tui_page_from_nav_index(hit.value_);
            s.nav_.set_highlight(hit.value_);
            s.focus_ = TuiFocusArea::nav;
            // 双击激活：页可聚焦才把焦点送进页内容区，空骨架页保持导航焦点
            if (hit.action_ == TuiMouseAction::nav_activate &&
                current_page_def().focusable_) {
                s.focus_ = TuiFocusArea::page;
            }
            return TuiKeyResult::consumed;
        }
        case TuiMouseAction::nav_wheel: {
            // 滚轮折成鼠标键码页的语义键定方向，高亮移动与方向键同语义
            const int wheel_key =
                ui::terminal::terminal_ui_manager::mouse_key(mouse);
            const int nav_key =
                (wheel_key == ui::terminal::terminal_ui_manager::kMouseWheelUpKey)
                    ? ui::terminal::list_view::KEY_UP
                    : ui::terminal::list_view::KEY_DOWN;
            s.nav_.handle_key(nav_key);
            s.page_ = tui_page_from_nav_index(s.nav_.get_highlight());
            s.focus_ = TuiFocusArea::nav;
            return TuiKeyResult::consumed;
        }
        case TuiMouseAction::content_click:
            // 页不可聚焦（空骨架）时点内容区不改任何状态
            s.nav_hover_ = false;
            s.nav_.set_hovered(false);
            if (!current_page_def().focusable_) {
                return TuiKeyResult::ignored;
            }
            s.focus_ = TuiFocusArea::page;
            return TuiKeyResult::consumed;
        case TuiMouseAction::content_mouse:
        case TuiMouseAction::none:
        default:
            if (mouse.type == TuiMouseEvent::kind::move) {
                s.nav_hover_ = false;
                s.nav_.set_hovered(false);
            }
            return TuiKeyResult::ignored;
    }
}

// ==================== 下载信息覆盖层（T5） ====================

TuiOverlayState& tui_overlay_state() {
    static TuiOverlayState state;
    return state;
}

TuiOverlayAction tui_overlay_route_key(int key, bool open) {
    // Ctrl+C 恒退出，永远不进覆盖层（主循环也先判退出再分发）
    if (key == kCtrlCByte ||
        key == ui::terminal::terminal_ui_manager::ctrl_key('C')) {
        return TuiOverlayAction::ignore;
    }
    // Ctrl+D 是唯一开合键（覆盖层与页键位互不抢占：打开期间其余键全部消费）
    if (key == ui::terminal::terminal_ui_manager::ctrl_key('D')) {
        return open ? TuiOverlayAction::close : TuiOverlayAction::open;
    }
    if (!open) {
        return TuiOverlayAction::ignore;
    }
    if (key == kEscapeKey) {
        return TuiOverlayAction::close;
    }
    switch (key) {
        case kKeyUp:
            return TuiOverlayAction::scroll_up;
        case kKeyDown:
            return TuiOverlayAction::scroll_down;
        case kKeyPageUp:
            return TuiOverlayAction::scroll_page_up;
        case kKeyPageDown:
            return TuiOverlayAction::scroll_page_down;
        case kKeyHome:
            return TuiOverlayAction::to_top;
        case kKeyEnd:
            return TuiOverlayAction::to_bottom;
        default:
            return TuiOverlayAction::consume;
    }
}

bool tui_overlay_should_poll(bool open, long long now, long long last_poll_ms) {
    if (!open) {
        return false;
    }
    if (last_poll_ms < 0) {
        return true;
    }
    return now - last_poll_ms >= kTuiOverlayPollMs;
}

std::vector<std::string> tui_overlay_lines(const task_reply& reply, int width,
                                            const std::string& status) {
    std::vector<std::string> lines;
    const int clip = (width > 0) ? width : 0;
    auto push = [&lines, clip](const std::string& text) {
        lines.push_back(ui::terminal::text_utils::truncate_utf8(text, clip));
    };

    // 运行中模型（task.md 第 2 章 LiveModelView）
    push("运行中模型 " + std::to_string(reply.running_models.size()));
    for (const live_model_view& model : reply.running_models) {
        std::string line = "  " + (model.model.empty() ? std::string("?") : model.model);
        line += "  " + (model.state.empty() ? std::string("-") : model.state);
        if (model.port > 0) {
            line += "  port " + std::to_string(model.port);
        }
        if (model.idle_seconds >= 0) {
            line += "  idle " +
                    std::to_string(static_cast<long long>(model.idle_seconds)) + "s";
        }
        push(line);
    }

    // 任务（state/kind/target + download 与 build 进度）
    push("任务 " + std::to_string(reply.tasks.size()));
    for (const task_view& view : reply.tasks) {
        std::string line = "  [" + (view.state.empty() ? std::string("-") : view.state) +
                           "] " +
                           (view.kind.empty() ? std::string("?") : view.kind) + " " +
                           view.target;
        if (view.download.present) {
            line += "  · " +
                    (view.download.phase.empty() ? std::string("download")
                                                 : view.download.phase);
            const long long percent = download_percent(view.download);
            if (percent >= 0) {
                line += " " + std::to_string(percent) + "%";
            }
            if (view.download.files_total > 0) {
                line += "  " + std::to_string(view.download.files_done) + "/" +
                        std::to_string(view.download.files_total) + " files";
            }
            if (!view.download.current_file.empty()) {
                line += "  " + view.download.current_file;
            }
        }
        if (view.build.present) {
            line += "  · build " +
                    (view.build.phase.empty() ? std::string("-") : view.build.phase);
            if (view.build.percent >= 0) {
                line += " " + std::to_string(view.build.percent) + "%";
            }
            if (view.build.step_total > 0) {
                line += "  " + std::to_string(view.build.step) + "/" +
                        std::to_string(view.build.step_total);
            }
        }
        push(line);
        if ((view.state == "failed" || view.state == "canceled") && !view.error.empty()) {
            push("    错误：" + view.error);
        }
    }
    if (reply.tasks.empty()) {
        push("  （暂无任务）");
    }
    if (!status.empty()) {
        push("");
        push("状态：" + status);
    }
    return lines;
}

TuiKeyResult tui_overlay_handle_key(int key) {
    TuiOverlayState& state = tui_overlay_state();
    switch (tui_overlay_route_key(key, state.open_)) {
        case TuiOverlayAction::ignore:
            return TuiKeyResult::ignored;
        case TuiOverlayAction::open:
            state.open_ = true;
            state.scroll_ = 0;
            state.line_count_ = 0;
            // 打开即把上次轮询置为过期：下一帧立即轮询一次，此后按 10s 节流
            state.last_poll_ms_ = now_ms() - kTuiOverlayPollMs;
            state.status_.clear();
            return TuiKeyResult::consumed;
        case TuiOverlayAction::close:
            state.open_ = false;  // 关闭即停轮询（should_poll 只在打开时放行）
            return TuiKeyResult::consumed;
        case TuiOverlayAction::scroll_up:
            state.scroll_ -= 1;
            break;
        case TuiOverlayAction::scroll_down:
            state.scroll_ += 1;
            break;
        case TuiOverlayAction::scroll_page_up:
            state.scroll_ -= 10;
            break;
        case TuiOverlayAction::scroll_page_down:
            state.scroll_ += 10;
            break;
        case TuiOverlayAction::to_top:
            state.scroll_ = 0;
            return TuiKeyResult::consumed;
        case TuiOverlayAction::to_bottom:
            state.scroll_ = state.line_count_;
            return TuiKeyResult::consumed;
        case TuiOverlayAction::consume:
        default:
            return TuiKeyResult::consumed;
    }
    // 行数未知（尚未绘制）时先按 0 上界钳，绘制时再按可视行数收紧
    if (state.scroll_ < 0) {
        state.scroll_ = 0;
    }
    if (state.line_count_ > 0 && state.scroll_ > state.line_count_) {
        state.scroll_ = state.line_count_;
    }
    return TuiKeyResult::consumed;
}

void tui_overlay_draw(ui::terminal::canvas& cvs, int width, int height) {
    TuiOverlayState& state = tui_overlay_state();
    if (!state.open_) {
        return;
    }
    if (width < 20 || height < 8) {
        return;  // 过小终端不叠画（外壳的「终端过小」提示仍在）
    }
    const int panel_w = (std::min)(width - 4, 90);
    const int panel_h = (std::min)(height - 4, 24);
    const int x = (width - panel_w) / 2;
    const int y = (height - panel_h) / 2;
    const TuiRect panel{x, y, panel_w, panel_h};
    // 覆盖层先以底屏色压暗整屏，再以面板背景色填实居中面板（含边框内整块）：
    // 空白行与短行右侧不再透出底层五页画面（人工验收第 3 项）
    cvs.draw_rect(0, 0, width, height, U' ', oc::fg, oc::bg,
                  ui::terminal::fill_mode::filled);
    cvs.draw_rect(panel, U' ', oc::fg, oc::input_bg,
                  ui::terminal::fill_mode::filled);
    ui::terminal::primitives::draw_titled_border(
        cvs, panel, "下载信息（Ctrl+D / Esc 关闭 · 每 10s 轮询）",
        ui::terminal::border_style::single, oc::border, oc::input_bg, oc::accent,
        oc::input_bg);

    const std::vector<std::string> lines =
        tui_overlay_lines(state.reply_, panel_w - 2, state.status_);
    state.line_count_ = static_cast<int>(lines.size());

    const int visible = panel_h - 2;
    const int max_scroll = (std::max)(0, state.line_count_ - visible);
    if (state.scroll_ > max_scroll) {
        state.scroll_ = max_scroll;
    }
    if (state.scroll_ < 0) {
        state.scroll_ = 0;
    }
    const int inner_x = x + 1;
    const int inner_y = y + 1;
    const int inner_w = panel_w - 2;
    for (int row = 0; row < visible; ++row) {
        const int index = state.scroll_ + row;
        if (index >= state.line_count_) {
            break;
        }
        cvs.draw_text_bounded(inner_x, inner_y + row, inner_w, lines[index], oc::fg,
                              oc::input_bg);
    }
}

// ==================== 模型库双击操作弹窗 ====================

TuiModelActionPopup& tui_model_action_popup() {
    static TuiModelActionPopup state;
    return state;
}

void tui_model_action_open(const std::string& model) {
    TuiModelActionPopup& p = tui_model_action_popup();
    p.open_ = true;
    p.model_ = model;
    p.selected_ = 0;
    p.confirmed_ = TuiModelActionChoice::none;
}

void tui_model_action_close() {
    TuiModelActionPopup& p = tui_model_action_popup();
    p.open_ = false;
    p.confirmed_ = TuiModelActionChoice::none;
}

TuiModelActionChoice tui_model_action_take_confirm() {
    TuiModelActionPopup& p = tui_model_action_popup();
    const TuiModelActionChoice choice = p.confirmed_;
    p.confirmed_ = TuiModelActionChoice::none;
    return choice;
}

TuiModelActionChoice model_action_from_index(int index) {
    switch (index) {
        case 0: return TuiModelActionChoice::load;
        case 1: return TuiModelActionChoice::apply_to_chat;
        case 2: return TuiModelActionChoice::back;
        default: return TuiModelActionChoice::back;
    }
}

/// 弹窗面板几何（绘制与鼠标命中共用）
TuiRect model_action_panel(int width, int height) {
    const int panel_w = (std::min)(width - 4, 64);
    const int panel_h = 9;
    return TuiRect{(width - panel_w) / 2, (height - panel_h) / 2, panel_w, panel_h};
}

TuiKeyResult tui_model_action_handle_key(int key) {
    TuiModelActionPopup& p = tui_model_action_popup();
    if (!p.open_) {
        return TuiKeyResult::ignored;
    }
    if (key >= '1' && key <= '3') {
        p.selected_ = key - '1';
        p.confirmed_ = model_action_from_index(p.selected_);
        p.open_ = false;
        return TuiKeyResult::consumed;
    }
    if (key == kEscapeKey) {
        p.confirmed_ = TuiModelActionChoice::back;
        p.open_ = false;
        return TuiKeyResult::consumed;
    }
    if (key == kKeyUp) {
        p.selected_ = (p.selected_ + 2) % 3;
        return TuiKeyResult::consumed;
    }
    if (key == kKeyDown) {
        p.selected_ = (p.selected_ + 1) % 3;
        return TuiKeyResult::consumed;
    }
    if (key == kEnterKey || key == '\n') {
        p.confirmed_ = model_action_from_index(p.selected_);
        p.open_ = false;
        return TuiKeyResult::consumed;
    }
    return TuiKeyResult::consumed;
}

bool tui_model_action_handle_mouse(const ui::terminal::terminal_mouse_event& mouse,
                                   int width, int height) {
    TuiModelActionPopup& p = tui_model_action_popup();
    if (!p.open_) {
        return false;
    }
    if (mouse.type != ui::terminal::terminal_mouse_event::kind::press &&
        mouse.type != ui::terminal::terminal_mouse_event::kind::double_click) {
        return true;
    }
    if (mouse.button != 1) {
        return true;
    }
    const TuiRect panel = model_action_panel(width, height);
    if (!panel.contains(mouse.x, mouse.y)) {
        p.confirmed_ = TuiModelActionChoice::back;
        p.open_ = false;
        return true;
    }
    // 面板内：y = panel.y+3 起三行选项
    const int row = mouse.y - (panel.y + 3);
    if (row >= 0 && row < 3) {
        p.selected_ = row;
        p.confirmed_ = model_action_from_index(row);
        p.open_ = false;
    }
    return true;
}

void tui_model_action_draw(ui::terminal::canvas& cvs, int width, int height) {
    TuiModelActionPopup& p = tui_model_action_popup();
    if (!p.open_ || width < 20 || height < 10) {
        return;
    }
    const TuiRect panel = model_action_panel(width, height);
    cvs.draw_rect(0, 0, width, height, U' ', oc::fg, oc::bg,
                  ui::terminal::fill_mode::filled);
    cvs.draw_rect(panel, U' ', oc::fg, oc::input_bg,
                  ui::terminal::fill_mode::filled);
    ui::terminal::primitives::draw_titled_border(
        cvs, panel, "模型操作 · " + p.model_, ui::terminal::border_style::single,
        oc::border, oc::input_bg, oc::accent, oc::input_bg);
    static const std::array<std::string, 3> options = {
        "1  加载",
        "2  应用于对话（加载并跳转至对话窗口）",
        "3  返回（返回模型库）",
    };
    for (int i = 0; i < 3; ++i) {
        const bool selected = i == p.selected_;
        const ui::terminal::terminal_color fg = selected ? oc::bg : oc::fg;
        const ui::terminal::terminal_color bg = selected ? oc::accent : oc::input_bg;
        cvs.draw_rect(panel.x + 1, panel.y + 3 + i, panel.width - 2, 1, U' ', fg, bg,
                      ui::terminal::fill_mode::filled);
        cvs.draw_text_bounded(panel.x + 2, panel.y + 3 + i, panel.width - 4,
                              options[static_cast<std::size_t>(i)], fg, bg);
    }
    cvs.draw_text_bounded(panel.x + 2, panel.y + panel.height - 2, panel.width - 4,
                          "↑↓ 选择  Enter/1/2/3 确认  Esc 返回", oc::dim, oc::input_bg);
}

void tui_switch_page(TuiPageId page) {
    TuiShellState& s = shell();
    const int index = tui_nav_index_from_page(page);
    s.page_ = tui_page_from_nav_index(index);
    s.nav_.set_highlight(index);
    s.focus_ = registry().pages_[static_cast<std::size_t>(index)].focusable_
                   ? TuiFocusArea::page
                   : TuiFocusArea::nav;
}

TuiPageId tui_current_page() {
    return shell().page_;
}

TuiFocusArea tui_focus_area() {
    return shell().focus_;
}

int tui_nav_highlight() {
    return shell().nav_.get_highlight();
}

void tui_shell_reset() {
    TuiShellState& s = shell();
    s.page_ = TuiPageId::chat;
    s.focus_ = TuiFocusArea::nav;
    s.nav_bounds_ = TuiRect{};
    s.content_bounds_ = TuiRect{};
    s.ctx_ = TuiContext{};
    s.double_click_.reset();
    tui_model_action_close();
    // 下载覆盖层一并复位：关闭即停轮询，快照与滚动清空
    TuiOverlayState& overlay_state = tui_overlay_state();
    overlay_state.open_ = false;
    overlay_state.scroll_ = 0;
    overlay_state.line_count_ = 0;
    overlay_state.last_poll_ms_ = -1;
    overlay_state.reply_ = task_reply{};
    overlay_state.status_.clear();
    if (s.nav_.item_count() != static_cast<std::size_t>(kTuiPageCount)) {
        rebuild_nav_items();
    }
    s.nav_.set_highlight(0);
    s.nav_.deselect_all();
}

} // namespace lingshu