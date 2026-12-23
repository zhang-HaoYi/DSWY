/**
 * @file lingshu_tui_pages.h
 * @brief 灵枢终端 TUI 五页框架与键位路由（T4）
 *
 * 在 T3 的 tui_set_page_draw 注册点之上扩展为「当前页 + 页面切换」结构：
 * 五页枚举（对话 / 模型服务 / 模型库 / 模型搜索 / 设置）、页面注册表
 * （页标题、绘制回调、按键回调、可聚焦标志）、整屏绘制（顶部标题栏 +
 * 左导航右内容分栏 + 底部状态条）、导航与页内容区焦点管理，以及可单测的
 * 键位路由纯函数。T5-T7 只需新增页面实现文件并自注册，不改主循环。
 *
 * 约束 C1：本模块不被 LINGSHU_BUILD_UI 包裹；
 * 约束 C7：只 include UI/Terminal 头与本例自有头（ui/lingshu_tui.h）；
 * 约束 C10：只依赖控制台 VT 输出与原始输入。
 */

#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "UI/Terminal/canvas.h"
#include "ui/lingshu_tui.h"

namespace lingshu {

/// 五页枚举：顺序即导航顺序与数字键 1-5 的切页顺序
enum class TuiPageId {
    chat,           ///< 对话
    model_server,   ///< 模型服务
    library,        ///< 模型库
    model_search,   ///< 模型搜索
    settings        ///< 设置
};

/// 页面总数（导航项数，数字键 1-5 对应下标 0-4）
constexpr int kTuiPageCount = 5;

/// 默认导航栏占比（分栏比例；实际比例经 tui_clamp_nav_ratio 钳制到手册口径 [0.1, 0.9]）
constexpr float kTuiNavRatioDefault = 0.11f;
constexpr float kTuiNavRatioMin = 0.1f;
constexpr float kTuiNavRatioMax = 0.9f;

/// 整屏最小尺寸（宽 / 高）：更小的终端只画「终端过小」提示，等 resize
constexpr int kTuiMinFrameWidth = 24;
constexpr int kTuiMinFrameHeight = 8;

/// 探活状态文案（入口口径：role_tui 就绪链进入 TUI 前已完成探活）
constexpr std::string_view kTuiProbeEntryOk = "入口就绪";

/// 焦点区间：左侧导航栏 / 右侧页内容区
enum class TuiFocusArea { nav, page };

/// tui_handle_key 的返回口径
enum class TuiKeyResult {
    ignored,    ///< 未消费（不改变任何状态）
    consumed,   ///< 已消费（状态已按路由更新）
    quit        ///< 退出主循环
};

/// 键位路由动作（tui_route_key 的决策输出）
enum class TuiRouteAction {
    none,           ///< 不消费
    quit,           ///< 退出
    focus_page,     ///< 焦点进入页内容区
    focus_nav,      ///< 焦点回到导航栏
    switch_page,    ///< 切页（value_ 为目标页下标）
    nav_input       ///< 交导航列表消费（value_ 为原键码）
};

/// 路由决策结果
struct TuiRouteDecision {
    TuiRouteAction action_ = TuiRouteAction::none;
    int value_ = 0;  ///< switch_page 的目标页下标 / nav_input 的原键码
};

/**
 * @brief 纯函数：全局键路由决策（分发表，供单测直接钉住）
 *
 * 判定顺序：Ctrl+C 恒退出（安全键不被页消费） -> 页内已消费则不兜底 ->
 * Esc 焦点语义 -> Tab 焦点切换 -> 数字键 1-5 切页 -> Ctrl 语义键切页 ->
 * 焦点在导航时的方向 / 翻页 / 首末键交导航。键位全集避开 Ctrl+H/I/J/M
 * （POSIX 下这四个控制字节保留原语义，见 ui/Terminal/terminal_ui.md 3.4.1）。
 * @param key 键码（terminal_ui_manager 口径）
 * @param focus 当前焦点区间
 * @param page_consumed 页按键回调是否已消费该键
 * @param page_focusable 当前页是否有可聚焦控件
 * @param page_count 页面总数（切页键的合法性上界）
 * @return 路由决策（action_ + value_）
 */
TuiRouteDecision tui_route_key(int key, TuiFocusArea focus, bool page_consumed,
                               bool page_focusable, int page_count);

/// 纯函数：导航下标转页枚举（越界钳到 [0, kTuiPageCount-1]）
TuiPageId tui_page_from_nav_index(int index);

/// 纯函数：页枚举转导航下标（0-4）
int tui_nav_index_from_page(TuiPageId page);

/// 纯函数：分栏比例钳制到手册口径 [kTuiNavRatioMin, kTuiNavRatioMax]
float tui_clamp_nav_ratio(float ratio);

/// 左导航 / 右内容的分栏结果（不含中间 1 列分隔条，分隔条列在 nav_ 与 content_ 之间）
struct TuiSplitBounds {
    ui::terminal::rect nav_{};
    ui::terminal::rect content_{};
};

/**
 * @brief 纯函数：主区左右分栏（按比例重算，每次 resize 后随新尺寸生效）
 *
 * 宽度不足 3 列时 nav_ 与 content_ 都给零宽矩形（调用方自行判空跳过）；
 * 宽度 >= 3 时分界列钳到 [1, width-2]，保证两侧各至少 1 列。
 */
TuiSplitBounds tui_split_bounds(const ui::terminal::rect& main, float ratio);

/// 纯函数：底部状态条文本（当前页 / 焦点 / 后端地址与探活状态 / 键位提示）
std::string tui_build_status_text(const TuiContext& ctx, TuiPageId page,
                                  TuiFocusArea focus, std::string_view probe_state);

/// 页面按键接缝：焦点在页内容区时逐键调用；返回 true 表示页内消费
/// （页只改自身状态，画面由每帧 draw 回调统一重画）
using TuiPageKey = std::function<bool(int key, const TuiContext& ctx,
                                      const ui::terminal::rect& bounds, bool focused)>;

/// 页面绘制接缝：每帧调用一次，bounds 为页内容区内区（已扣边框）
using TuiPageDrawFn = std::function<void(ui::terminal::canvas& cvs, const TuiContext& ctx,
                                         const ui::terminal::rect& bounds, bool focused)>;

/// 页面定义（T5-T7 注册新页时填充）
struct TuiPageDef {
    TuiPageId id_ = TuiPageId::chat;
    std::string title_;        ///< 页名：标题栏、导航项与状态条共用
    TuiPageDrawFn draw_;       ///< 可空：画内置空骨架（页标题 + 占位说明 + 页内状态行）
    TuiPageKey on_key_;        ///< 可空：页内不消费按键
    bool focusable_ = false;   ///< 页内是否有可聚焦控件（空骨架恒 false，Tab 不进入页区）
};

/// 纯函数：取某页的内置占位定义（标题表 + 空回调 + 不可聚焦）
TuiPageDef tui_default_page_def(TuiPageId page);

/// 注册 / 覆盖页面定义（同 id 覆盖）；应在 lingshu_tui_run 之前调用
void tui_register_page(const TuiPageDef& def);

/// 读取页面定义（未注册的 id 回落内置占位定义；始终非空）
const TuiPageDef* tui_get_page(TuiPageId page);

/// 初始化五页注册表并复位外壳状态（导航项 / 当前页 / 焦点）；主循环前调用一次
void tui_setup_pages();

/// 整屏绘制：标题栏 + 左导航 | 右内容分栏 + 底部状态条（每帧一次）
void tui_draw_frame(ui::terminal::canvas& cvs, const TuiContext& ctx, int width, int height);

/// 键位路由入口：先给焦点区，再走 tui_route_key 兜底；返回是否退出
TuiKeyResult tui_handle_key(int key);

/// 查询：当前页（测试与状态展示用）
TuiPageId tui_current_page();

/// 查询：当前焦点区间
TuiFocusArea tui_focus_area();

/// 查询：导航高亮下标（与当前页同步）
int tui_nav_highlight();

/// 复位外壳状态（当前页 = 对话、焦点 = 导航、导航高亮 = 0），保留页面注册表
void tui_shell_reset();

} // namespace lingshu
