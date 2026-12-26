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
#include <vector>

#include "UI/Terminal/canvas.h"
#include "UI/Terminal/layout.h"
#include "UI/Terminal/terminal_ui.h"
#include "roles/frontend_protocol.h"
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
/// 分栏比例上下限：T9 反哺后与库件 layout.h 同源取值，不再本地各写一份
constexpr float kTuiNavRatioMin = ui::terminal::kSplitRatioMin;
constexpr float kTuiNavRatioMax = ui::terminal::kSplitRatioMax;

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
 * T9 起为库件 ui::terminal::split_bounds 的薄包装（比例钳制 + 矩形二分已按
 * STANDARDS 第 8 章反哺进 include/UI/Terminal/layout.h），行为与反哺前完全一致：
 * 比例钳到 [kTuiNavRatioMin, kTuiNavRatioMax]，分界列钳到 [1, width-2]，
 * 宽度不足 3 列时 nav_ 与 content_ 都给零宽矩形（调用方自行判空跳过），
 * 两块之间留 1 列分隔条。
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

/// 页面鼠标接缝：内容区鼠标事件（含 move/hover、press/double_click、wheel）
/// bounds 为内容区矩形（含边框），各页按自身子矩形命中；返回 true 表示页内消费
using TuiPageMouse = std::function<bool(const ui::terminal::terminal_mouse_event& mouse,
                                        const TuiContext& ctx,
                                        const ui::terminal::rect& bounds, bool focused)>;

/// 页面定义（T5-T7 注册新页时填充）
struct TuiPageDef {
    TuiPageId id_ = TuiPageId::chat;
    std::string title_;        ///< 页名：标题栏、导航项与状态条共用
    TuiPageDrawFn draw_;       ///< 可空：画内置空骨架（页标题 + 占位说明 + 页内状态行）
    TuiPageKey on_key_;        ///< 可空：页内不消费按键
    TuiPageMouse on_mouse_;    ///< 可空：页内不消费鼠标（交回外壳语义）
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

// ---- 鼠标交互（T9：VT 鼠标跟踪 + 自写命中测试） ----

/// 双击判定窗口（毫秒）与位置容差（字符格）
constexpr long long kTuiDoubleClickMs = 400;
constexpr int kTuiDoubleClickSlop = 1;

/// 鼠标命中动作（tui_hit_test 的决策输出）
enum class TuiMouseAction {
    none,           ///< 未命中可交互区域，或事件类型不参与
    nav_select,     ///< 单击导航项：选中（高亮）并切页，value_ 为导航下标
    nav_activate,   ///< 双击导航项：切页并把焦点送进页内容区，value_ 为导航下标
    nav_wheel,      ///< 滚轮在导航区：导航高亮上下移动，value_ 为 +1 上滚 / -1 下滚
    nav_hover,      ///< 鼠标悬浮导航项：高亮反馈但不切页，value_ 为项下标
    content_click,  ///< 单击页内容区：页未消费时焦点进页内容区
    content_mouse   ///< 页内容区的滚轮 / 移动：页未消费时交回外壳（忽略）
};

/// 鼠标命中结果
struct TuiMouseHit {
    TuiMouseAction action_ = TuiMouseAction::none;
    int value_ = 0;
};

/// 导航列表几何（导航面板内区 + 滚动状态）：命中测试输入
struct TuiNavGeometry {
    ui::terminal::rect list_bounds_{}; ///< 列表内区（导航面板边框内）
    int scroll_offset_ = 0;            ///< list_view 当前滚动偏移
    int item_height_ = 1;              ///< 每项行高
    int item_count_ = 0;               ///< 项数
};

/// 双击判定（纯逻辑：时间戳由调用方注入，可直接单测）
class TuiDoubleClickGuard {
public:
    /// 观察一次按下，返回本次是否构成双击（同格容差内且间隔不超过 kTuiDoubleClickMs）
    bool observe(int x, int y, long long now_ms);
    /// 清空历史（换区点击或复位外壳时调用）
    void reset();

private:
    bool has_last_ = false;
    int last_x_ = 0;
    int last_y_ = 0;
    long long last_ms_ = 0;
};

/**
 * @brief 纯函数：鼠标命中测试（导航面板 / 导航列表内区 / 页内容区）
 *
 * 命中口径：滚轮在导航区产生 nav_wheel（内容区给 content_mouse）；
 * move 在导航列表内区产生 nav_hover（内容区给 content_mouse）；
 * 按下只认左键（button == 1），点在内容区给 content_click，点在导航面板内区的
 * 某一项上给 nav_select（double_click 为真或事件本身是平台双击事件时升级为
 * nav_activate），点在导航边框、分隔条、标题栏、状态条或列表项之外一律 none。
 * @param mouse 鼠标事件（坐标为 0 起字符格）
 * @param nav_bounds 导航面板矩形（含边框）
 * @param nav 导航列表几何（内区 + 滚动状态）
 * @param content_bounds 页内容区矩形（含边框）
 * @param double_click 本次按下是否判定为双击（TuiDoubleClickGuard 或平台双击事件）
 * @return 命中结果（action_ + value_）
 */
TuiMouseHit tui_hit_test(const ui::terminal::terminal_mouse_event& mouse,
                         const ui::terminal::rect& nav_bounds,
                         const TuiNavGeometry& nav,
                         const ui::terminal::rect& content_bounds,
                         bool double_click);

/// 鼠标事件入口：内容区事件先给当前页 on_mouse_ 接缝（含 move/hover、
/// press/double_click、wheel），未消费再走外壳命中测试（导航单击切页 /
/// 双击激活 / 滚轮移高亮 / 悬浮高亮 / 内容区聚焦）；返回是否消费。
/// 鼠标事件不产生退出（退出仍归 Ctrl+C / Esc）
TuiKeyResult tui_handle_mouse(const ui::terminal::terminal_mouse_event& mouse);

// ---- 下载信息覆盖层（T5：用户 2026-12-23 裁定「专门的下载信息界面，
// 点开的时候前端轮询 task 并解析渲染」；搜索页只发下载指令不轮询） ----

/// 覆盖层打开期间的轮询间隔（GET /api/task 的 10s 节流口径，task.md 第 5 章）
constexpr long long kTuiOverlayPollMs = 10000;

/// 覆盖层键位动作（tui_overlay_route_key 的输出）
enum class TuiOverlayAction {
    ignore,            ///< 未打开且非 Ctrl+D：交回主循环
    open,              ///< Ctrl+D 打开
    close,             ///< Esc 或 Ctrl+D 关闭（关闭即停轮询）
    scroll_up,         ///< 上滚一行
    scroll_down,       ///< 下滚一行
    scroll_page_up,    ///< 上翻一页
    scroll_page_down,  ///< 下翻一页
    to_top,            ///< Home 到顶
    to_bottom,         ///< End 到底
    consume            ///< 打开期间其余键：消费但不改状态
};

/// 覆盖层运行态（打开开关 / 滚动 / 最近任务快照与轮询时间）
struct TuiOverlayState {
    bool open_ = false;
    int scroll_ = 0;              ///< 行滚动偏移（绘制时按行数钳制）
    int line_count_ = 0;          ///< 上次绘制的展示行数（滚动钳制用）
    long long last_poll_ms_ = -1; ///< 上次轮询时间戳（-1 = 尚未轮询）
    task_reply reply_{};          ///< 最近一次 GET /api/task 快照
    std::string status_;          ///< 轮询状态行（刷新时间或失败原因）
};

/// 覆盖层状态入口（函数内静态单例：主循环写轮询结果，测试读写状态）
TuiOverlayState& tui_overlay_state();

/**
 * @brief 纯函数：覆盖层键位分发
 * @param key 键码
 * @param open 当前是否打开
 * @return 动作；未打开且非 Ctrl+D 返回 ignore（Ctrl+C 恒由主循环先判退出）
 */
TuiOverlayAction tui_overlay_route_key(int key, bool open);

/**
 * @brief 纯函数：轮询节流判定
 *
 * 仅打开且距上次轮询超过 kTuiOverlayPollMs 才轮询；last_poll_ms_ 为 -1
 * 视为从未轮询（打开时即置为「已过期」，下一帧立即轮询一次）。
 */
bool tui_overlay_should_poll(bool open, long long now_ms, long long last_poll_ms);

/**
 * @brief 纯函数：任务快照 -> 覆盖层展示行
 *
 * 段落顺序：运行中模型（model/state/port/idle）-> 任务（state/kind/target 与
 * download 的 phase/percent/files、build 的 phase/step/percent）-> 失败错误
 * -> 状态行。每行按 width 做 UTF-8 安全截断，行数与绘制无关可直接单测。
 */
std::vector<std::string> tui_overlay_lines(const task_reply& reply, int width,
                                            const std::string& status);

/**
 * @brief 覆盖层按键入口（Ctrl+C 之外的键先于五页框架判定）
 * @return consumed = 覆盖层已消费（打开期间除 Ctrl+C 外全部消费）；
 *         ignored = 未打开且非 Ctrl+D（交回五页框架）
 */
TuiKeyResult tui_overlay_handle_key(int key);

/// 覆盖层绘制（居中面板叠在整屏之上；打开才画，顺带钳制滚动并刷新行数）
void tui_overlay_draw(ui::terminal::canvas& cvs, int width, int height);

/// 模型库双击弹窗的确认动作（none = 尚未确认）
enum class TuiModelActionChoice { none, load, apply_to_chat, back };

/// 模型库双击模型后的三选一弹窗状态
struct TuiModelActionPopup {
    bool open_ = false;
    std::string model_;
    int selected_ = 0;                                  ///< 0=加载 1=应用于对话 2=返回
    TuiModelActionChoice confirmed_ = TuiModelActionChoice::none;
};

/// 弹窗状态入口（函数内静态单例，供主循环与测试读写）
TuiModelActionPopup& tui_model_action_popup();

/// 打开模型操作弹窗（选项1：加载 / 选项2：应用于对话 / 选项3：返回）
void tui_model_action_open(const std::string& model);

/// 关闭弹窗（不清 model_）
void tui_model_action_close();

/// 弹窗按键入口（打开时消费全部按键；Ctrl+C 恒由主循环先判退出）
TuiKeyResult tui_model_action_handle_key(int key);

/// 弹窗鼠标入口（点击选项确认，点击面板外返回；返回是否消费）
bool tui_model_action_handle_mouse(const ui::terminal::terminal_mouse_event& mouse,
                                   int width, int height);

/// 取走并清空一次确认动作（供主循环执行加载/切页）
TuiModelActionChoice tui_model_action_take_confirm();

/// 弹窗绘制（居中面板叠在整屏之上；仅打开时画）
void tui_model_action_draw(ui::terminal::canvas& cvs, int width, int height);

/// 切页并同步导航高亮与焦点（供模型库「应用于对话」跳转）
void tui_switch_page(TuiPageId page);

/// 查询：当前页（测试与状态展示用）
TuiPageId tui_current_page();

/// 查询：当前焦点区间
TuiFocusArea tui_focus_area();

/// 查询：导航高亮下标（与当前页同步）
int tui_nav_highlight();

/// 复位外壳状态（当前页 = 对话、焦点 = 导航、导航高亮 = 0、下载覆盖层关闭），
/// 保留页面注册表
void tui_shell_reset();

} // namespace lingshu