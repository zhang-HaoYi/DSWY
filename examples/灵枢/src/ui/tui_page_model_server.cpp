/**
 * @file tui_page_model_server.cpp
 * @brief 模型服务页实现（Server，T7）：状态、端点表、启停与 Server Logs
 *
 * 页面结构（tui.md 第 8 章自注册）：2 行状态块（探活与 ctl 状态行 + 键位
 * 按钮行）+ 端点表块（draw_table）+ Server Logs 块。焦点在页时按键先经
 * tui_server_action 分派，none 的键交 tui_route_key 全局兜底。
 *
 * 协议面（server.md 第 1 章 + frontend.md 第 3 章）：状态回读走 probe_health
 * 与 ctl 读取；启动走 spawn_self_server + wait_until_ready（重入自身 --server）；
 * 停止走 request_shutdown（POST /admin/shutdown）；命令通道自检走 forward_command。
 * 全部操作在分离工作线程里执行，画面每帧照常刷新，结果按时间戳写进本页日志。
 *
 * Server Logs 降级口径：后端没有日志读取端点（server.md 第 1 章端点面），
 * 故本块降级为本页只读操作记录，不读文件、不轮询；tasks 与 running_models
 * 的轮询展示归 T5 的全局下载覆盖层（Ctrl+D），本页不调 GET /api/task。
 *
 * 约束 C1：不被 LINGSHU_BUILD_UI 包裹；约束 C7：不引 Window 分支与
 * declarative 构型；约束 C10：只依赖控制台 VT 输出与原始输入。
 */

#include "ui/tui_page_model_server.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "UI/Terminal/primitives.h"
#include "UI/Terminal/terminal_ui.h"
#include "UI/Terminal/text_utils.h"
#include "config/path_text.h"
#include "server/ctl_file.h"
#include "ui/lingshu_tui_pages.h"
#include "ui/tui_page_common.h"

namespace lingshu {
namespace {

namespace oc = ui::terminal::colors::opencode;
using TuiRect = ui::terminal::rect;
using TuiPoint = ui::terminal::point;

/// 状态回读探活超时（毫秒；本地后端正常为毫秒级）
constexpr int kProbeTimeoutMs = 600;
/// 停机后等待后端收口的时长（后端延迟 200ms 置退出位）
constexpr int kStopSettleMs = 500;
/// 拉起后端的就绪轮询（50 x 100ms，与 role_tui 同口径）
constexpr int kReadyAttempts = 50;
constexpr int kReadyIntervalMs = 100;
/// 日志单次翻页行数
constexpr int kScrollStepRows = 3;
/// 日志行上限（超出从最旧开始丢）
constexpr std::size_t kMaxLogLines = 500;

/// 特殊键页键码（terminal_ui_manager::translate_key 口径）
constexpr int kKeyUp = 0x0100;
constexpr int kKeyDown = 0x0101;
constexpr int kKeyPageUp = 0x0107;
constexpr int kKeyPageDown = 0x0108;

/// 页面状态：探活与 ctl 快照、日志与在途标志
///
/// 状态对象只分配不释放（new 出来的裸指针作函数内静态）：启停与命令转发跑在
/// 分离工作线程上，进程退出时它们可能仍在写状态，静态析构会与在途写入竞争。
struct TuiServerState {
    std::mutex mutex_;
    health_probe_report probe_{};
    bool ctl_ok_ = false;
    std::string ctl_detail_;
    bool initialized_ = false;
    bool busy_ = false;
    std::vector<std::string> logs_;
    int log_scroll_ = 0;
    std::string last_hint_;
    int hover_button_ = -1;             ///< 鼠标悬浮的按钮下标（-1 = 无）
};

TuiServerState& server_state() {
    static TuiServerState* state = new TuiServerState();
    return *state;
}

/// 本地时钟 HH:MM:SS（日志时间戳）
std::string now_hms() {
    const std::time_t now = std::time(nullptr);
    std::tm local_time{};
#ifdef _WIN32
    localtime_s(&local_time, &now);
#else
    localtime_r(&now, &local_time);
#endif
    char buffer[16] = {0};
    std::strftime(buffer, sizeof(buffer), "%H:%M:%S", &local_time);
    return std::string(buffer);
}

/// 追加一条日志（带时间戳；同时刷新最近操作提示并把滚动贴回底部）
void append_log(TuiServerState& st, const std::string& text) {
    std::lock_guard<std::mutex> lock(st.mutex_);
    st.logs_.push_back("[" + now_hms() + "] " + text);
    while (st.logs_.size() > kMaxLogLines) {
        st.logs_.erase(st.logs_.begin());
    }
    st.log_scroll_ = 0;
    st.last_hint_ = text;
}

/// 读 ctl（exe 旁 lingshu.ctl，读取侧校验 PID 存活与端口匹配）
bool read_ctl_token(const TuiContext& ctx, CtlInfo& ctl, std::string& error) {
    return ctl_usable(path_from_utf8(ctx.exe_dir_), ctx.port_, ctl, error);
}

/// 一次性状态回读：探活 + ctl 读取（不做轮询）
void do_refresh(const TuiContext& ctx) {
    TuiServerState& st = server_state();
    CtlInfo ctl;
    std::string ctl_error;
    const bool ctl_ok = read_ctl_token(ctx, ctl, ctl_error);
    const health_probe_report probe = probe_health(ctx.port_, kProbeTimeoutMs);

    std::string ctl_detail;
    if (ctl_ok) {
        ctl_detail = "pid=" + std::to_string(ctl.pid) +
                     " port=" + std::to_string(ctl.port);
    } else {
        ctl_detail = ctl_error;
    }
    {
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.probe_ = probe;
        st.ctl_ok_ = ctl_ok;
        st.ctl_detail_ = ctl_detail;
    }
    append_log(st,
               "刷新：探活" + tui_server_probe_label(probe.result) + "（" +
                   probe.detail + "），" +
                   (ctl_ok ? "ctl 就绪 " + ctl_detail
                           : "ctl 不可用（" + ctl_detail + "）"));
}

/// 启动后端：未运行才重入自身 --server，就绪后回读状态
void do_start(const TuiContext& ctx) {
    const health_probe_report probe = probe_health(ctx.port_, kProbeTimeoutMs);
    if (probe.result == health_probe_result::healthy) {
        append_log(server_state(),
                   "启动跳过：后端已在运行（127.0.0.1:" +
                       std::to_string(ctx.port_) + "）");
        return;
    }
    std::string error;
    if (!spawn_self_server(ctx.port_, error)) {
        append_log(server_state(), "启动失败：" + error);
        return;
    }
    append_log(server_state(),
               "已重入自身 --server --port " + std::to_string(ctx.port_) +
                   "，等待就绪");
    std::string detail;
    if (!wait_until_ready(ctx.port_, kReadyAttempts, kReadyIntervalMs, detail)) {
        append_log(server_state(), "启动失败：就绪等待超时（" + detail + "）");
        return;
    }
    append_log(server_state(), "启动成功：" + detail);
    do_refresh(ctx);
}

/// 停止后端：POST /admin/shutdown（Bearer ctl 令牌），随后回读确认
void do_stop(const TuiContext& ctx) {
    TuiServerState& st = server_state();
    CtlInfo ctl;
    std::string ctl_error;
    if (!read_ctl_token(ctx, ctl, ctl_error)) {
        append_log(st, "停止失败：ctl 不可用（" + ctl_error + "）");
        return;
    }
    int http_status = 0;
    std::string error;
    if (!request_shutdown(ctx.port_, ctl.token, http_status, error)) {
        append_log(st, "停止失败：" + error);
        return;
    }
    append_log(st, "停机请求已受理（HTTP " + std::to_string(http_status) +
                       "），等待后端收口");
    std::this_thread::sleep_for(std::chrono::milliseconds(kStopSettleMs));
    do_refresh(ctx);
}

/// 命令通道自检：forward_command 转发 cmd=list，回显业务码与模型清单条数
void do_command(const TuiContext& ctx) {
    TuiServerState& st = server_state();
    CtlInfo ctl;
    std::string ctl_error;
    if (!read_ctl_token(ctx, ctl, ctl_error)) {
        append_log(st, "命令通道不可用：ctl 不可用（" + ctl_error + "）");
        return;
    }
    command_reply reply;
    int http_status = 0;
    std::string error;
    if (!forward_command(ctx.port_, ctl.token, "list", {}, reply, http_status,
                         error)) {
        append_log(st, "命令转发失败：" + error);
        return;
    }
    if (reply.code != 0) {
        append_log(st, "命令返回 code=" + std::to_string(reply.code) + " " +
                           reply.error);
        return;
    }
    const std::vector<std::string> names = tui_page_parse_model_names(reply.data);
    append_log(st, "命令通道 OK：cmd=list code=0，已安装模型 " +
                       std::to_string(names.size()) + " 个");
}

/// 操作分发（工作线程体）
void run_action(const TuiContext& ctx, TuiServerAction action) {
    switch (action) {
        case TuiServerAction::refresh:
            do_refresh(ctx);
            break;
        case TuiServerAction::start:
            do_start(ctx);
            break;
        case TuiServerAction::stop:
            do_stop(ctx);
            break;
        case TuiServerAction::command:
            do_command(ctx);
            break;
        default:
            break;
    }
}

/// 提交操作（主线程）：port=0 同步写日志不起线程，其余进分离工作线程
void submit_action(const TuiContext& ctx, TuiServerAction action) {
    TuiServerState& st = server_state();
    if (ctx.port_ == 0) {
        append_log(st, "后端端口未就绪（TuiContext.port_ = 0），操作未执行");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(st.mutex_);
        if (st.busy_) {
            return;
        }
        st.busy_ = true;
    }
    std::thread([ctx, action]() {
        run_action(ctx, action);
        std::lock_guard<std::mutex> lock(server_state().mutex_);
        server_state().busy_ = false;
    }).detach();
}

/// 首帧初始化：端口为 0 只记一条日志，否则异步回读一次状态
void ensure_initialized(const TuiContext& ctx) {
    TuiServerState& st = server_state();
    bool need_refresh = false;
    {
        std::lock_guard<std::mutex> lock(st.mutex_);
        if (st.initialized_) {
            return;
        }
        st.initialized_ = true;
        need_refresh = (ctx.port_ != 0);
    }
    if (!need_refresh) {
        append_log(st, "未连接后端（TuiContext.port_ = 0），仅展示离线状态");
        return;
    }
    submit_action(ctx, TuiServerAction::refresh);
}

/// 键位按钮：pressed=true 走无立体边路径，不越界写相邻行；放不下返回原位
int draw_action_button(ui::terminal::canvas& cvs, int x, int y, int right,
                       const std::string& text,
                       const ui::terminal::terminal_color& fg,
                       const ui::terminal::terminal_color& bg) {
    const int width = ui::terminal::text_utils::string_width(text) + 2;
    if (width <= 0 || x + width > right) {
        return x;
    }
    ui::terminal::primitives::draw_button(cvs, TuiRect{x, y, width, 1}, text, fg,
                                          bg, true);
    return x + width + 1;
}

/// 状态块：探活与 ctl 状态行 + 键位按钮行
void draw_status(ui::terminal::canvas& cvs, const TuiServerState& st,
                 const TuiContext& ctx, const TuiRect& area, bool focused) {
    if (area.is_empty()) {
        return;
    }
    health_probe_report probe = st.probe_;
    const std::string status =
        tui_server_status_line(ctx.port_, probe, st.ctl_ok_, st.ctl_detail_);
    ui::terminal::terminal_color color = oc::error;
    if (probe.result == health_probe_result::healthy) {
        color = oc::success;
    } else if (probe.result == health_probe_result::wrong) {
        color = oc::warning;
    }
    cvs.draw_text_bounded(area.x, area.y, area.width, status,
                          focused ? color : oc::dim, oc::bg);
    if (area.height < 2) {
        return;
    }

    const bool healthy = st.probe_.result == health_probe_result::healthy;
    const int right = area.x + area.width;
    const int y = area.y + 1;
    int x = area.x;
    const std::vector<TuiServerButton> buttons = tui_server_buttons(area);
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        ui::terminal::terminal_color fg = oc::fg;
        ui::terminal::terminal_color bg = oc::border;
        if (buttons[i].action_ == TuiServerAction::start) {
            fg = healthy ? oc::dim : oc::bg;
            bg = healthy ? oc::input_bg : oc::success;
        } else if (buttons[i].action_ == TuiServerAction::stop) {
            fg = healthy ? oc::bg : oc::dim;
            bg = healthy ? oc::error : oc::input_bg;
        }
        if (static_cast<int>(i) == st.hover_button_) {
            bg = oc::accent;
            fg = oc::bg;
        }
        x = draw_action_button(cvs, x, y, right, buttons[i].label_, fg, bg);
    }
    if (x < right && !st.last_hint_.empty()) {
        cvs.draw_text_bounded(x + 1, y, right - (x + 1),
                              "上次: " + st.last_hint_, oc::dim, oc::bg);
    }
}

/// 端点表一格：按列宽补空格盖住行分隔线（末列留一格给右端 ┤）
void draw_table_cell(ui::terminal::canvas& cvs, int x, int y, int column_width,
                     bool last_column, const std::string& text,
                     const ui::terminal::terminal_color& color) {
    const int usable = last_column ? std::max(1, column_width - 1) : column_width;
    std::string cell = ui::terminal::text_utils::truncate_utf8(text, usable);
    const int pad = usable - ui::terminal::text_utils::string_width(cell);
    if (pad > 0) {
        cell.append(static_cast<std::size_t>(pad), ' ');
    }
    cvs.draw_text(x, y, cell, color, oc::bg);
}

/// 端点表块：标题 + 表头 + 端点行（draw_table 先画线，内容后画盖住线体）
void draw_endpoints(ui::terminal::canvas& cvs, const TuiRect& area) {
    if (area.height < 4 || area.width < kMinServerTableWidth) {
        return;
    }
    const std::vector<TuiServerEndpointRow>& rows = tui_server_endpoint_rows();
    const int data_rows = std::min(tui_server_table_rows(area.height),
                                   static_cast<int>(rows.size()));
    if (data_rows <= 0) {
        return;
    }
    const int first_width = 4;
    const int last_width = 7;
    const int path_width = area.width - (first_width + last_width + 4);
    if (path_width < 10) {
        return;
    }
    const std::vector<int> widths{first_width, path_width, last_width};
    const int column_x[3] = {area.x + 1, area.x + first_width + 2,
                             area.x + first_width + path_width + 3};

    ui::terminal::primitives::draw_table(
        cvs, TuiPoint{area.x, area.y}, widths, area.height - 1, oc::border,
        oc::bg, ui::terminal::border_style::single);
    cvs.draw_text(area.x + 2, area.y, "端点（server.md 1）", oc::accent, oc::bg);

    draw_table_cell(cvs, column_x[0], area.y + 1, widths[0], false, "方法",
                    oc::title);
    draw_table_cell(cvs, column_x[1], area.y + 1, widths[1], false, "路径",
                    oc::title);
    draw_table_cell(cvs, column_x[2], area.y + 1, widths[2], true, "鉴权",
                    oc::title);
    for (int i = 0; i < data_rows; ++i) {
        const TuiServerEndpointRow& row = rows[static_cast<std::size_t>(i)];
        const int y = area.y + 2 + i;
        draw_table_cell(cvs, column_x[0], y, widths[0], false, row.method_,
                        oc::fg);
        draw_table_cell(cvs, column_x[1], y, widths[1], false, row.path_,
                        oc::fg);
        draw_table_cell(cvs, column_x[2], y, widths[2], true, row.auth_,
                        oc::info);
    }
}

/// Server Logs 块：折行后按滚动窗口绘制，右侧画滚动条
void draw_logs(ui::terminal::canvas& cvs, TuiServerState& st,
               const TuiRect& area) {
    if (area.height < 2) {
        return;
    }
    ui::terminal::primitives::draw_titled_border(
        cvs, area, "Server Logs（降级：后端无日志端点）",
        ui::terminal::border_style::single, oc::border, oc::bg, oc::accent,
        oc::bg);
    if (area.height < 3 || area.width < 4) {
        return;
    }
    const TuiRect inner{area.x + 1, area.y + 1, area.width - 2, area.height - 2};
    const int text_width = std::max(1, inner.width - 1);

    std::vector<std::string> rows;
    rows.reserve(st.logs_.size());
    for (const std::string& log : st.logs_) {
        const std::vector<std::string> segments = tui_page_wrap(log, text_width);
        rows.insert(rows.end(), segments.begin(), segments.end());
    }

    const int total = static_cast<int>(rows.size());
    const int max_scroll = std::max(0, total - inner.height);
    if (st.log_scroll_ > max_scroll) {
        st.log_scroll_ = max_scroll;
    }
    if (st.log_scroll_ < 0) {
        st.log_scroll_ = 0;
    }
    const int start =
        tui_page_window_start(total, inner.height, st.log_scroll_);
    for (int i = 0; i < inner.height && start + i < total; ++i) {
        cvs.draw_text_bounded(inner.x, inner.y + i, text_width,
                              rows[static_cast<std::size_t>(start + i)], oc::fg,
                              oc::bg);
    }
    if (total > inner.height) {
        const int track = inner.height;
        const int thumb = std::max(1, track * track / total);
        const int max_offset = track - thumb;
        const int offset =
            max_offset > 0
                ? (max_offset * start) / std::max(1, total - inner.height)
                : 0;
        const int bar_x = inner.x + inner.width - 1;
        for (int i = 0; i < track; ++i) {
            const bool on_thumb = i >= offset && i < offset + thumb;
            cvs.set_cell(bar_x, inner.y + i,
                         ui::terminal::cell{on_thumb ? U'\u2588' : U'\u2502',
                                            on_thumb ? oc::accent : oc::dim,
                                            oc::bg});
        }
    }
}

/// 页绘制回调（每帧一次，bounds 为页内容区内区）
void draw_server_page(ui::terminal::canvas& cvs, const TuiContext& ctx,
                      const TuiRect& bounds, bool focused) {
    if (bounds.is_empty()) {
        return;
    }
    TuiServerState& st = server_state();
    ensure_initialized(ctx);
    const TuiServerLayout layout = tui_server_layout(bounds);

    std::lock_guard<std::mutex> lock(st.mutex_);
    draw_status(cvs, st, ctx, layout.status_, focused);
    if (!layout.endpoints_.is_empty()) {
        draw_endpoints(cvs, layout.endpoints_);
    }
    if (!layout.logs_.is_empty()) {
        draw_logs(cvs, st, layout.logs_);
    }
}

/// 页鼠标：按钮点击启停/刷新/命令、日志滚轮直滚、move 悬浮高亮
bool server_page_mouse(const ui::terminal::terminal_mouse_event& mouse,
                       const TuiContext& ctx, const TuiRect& bounds, bool focused) {
    if (!focused || bounds.is_empty()) return false;
    TuiServerState& st = server_state();
    const TuiServerLayout layout = tui_server_layout(bounds);
    const bool press = (mouse.type == ui::terminal::terminal_mouse_event::kind::press ||
                        mouse.type == ui::terminal::terminal_mouse_event::kind::double_click);
    const bool move = (mouse.type == ui::terminal::terminal_mouse_event::kind::move);
    const bool wheel = (mouse.type == ui::terminal::terminal_mouse_event::kind::wheel);

    if (!layout.status_.is_empty()) {
        const std::vector<TuiServerButton> buttons = tui_server_buttons(layout.status_);
        int hover = -1;
        for (std::size_t i = 0; i < buttons.size(); ++i) {
            if (buttons[i].rect_.contains(mouse.x, mouse.y)) {
                hover = static_cast<int>(i);
                if (press && mouse.button == 1) {
                    submit_action(ctx, buttons[i].action_);
                    return true;
                }
            }
        }
        if (layout.status_.contains(mouse.x, mouse.y)) {
            std::lock_guard<std::mutex> lock(st.mutex_);
            st.hover_button_ = hover;
            return press || move;
        }
    }
    if (!layout.logs_.is_empty() && layout.logs_.contains(mouse.x, mouse.y)) {
        if (wheel) {
            std::lock_guard<std::mutex> lock(st.mutex_);
            st.log_scroll_ = std::max(0, st.log_scroll_ +
                (mouse.wheel_delta >= 0 ? kScrollStepRows : -kScrollStepRows));
        }
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.hover_button_ = -1;
        return true;
    }
    if (!layout.endpoints_.is_empty() && layout.endpoints_.contains(mouse.x, mouse.y)) {
        return press || move || wheel;
    }
    return false;
}

/// 页按键回调：焦点在页时逐键调用；true = 页内消费
bool server_page_key(int key, const TuiContext& ctx, const TuiRect& bounds,
                     bool focused) {
    (void)bounds;
    (void)focused;
    TuiServerState& st = server_state();
    const TuiServerAction action = tui_server_action(key);
    switch (action) {
        case TuiServerAction::scroll_up: {
            std::lock_guard<std::mutex> lock(st.mutex_);
            st.log_scroll_ += kScrollStepRows;
            return true;
        }
        case TuiServerAction::scroll_down: {
            std::lock_guard<std::mutex> lock(st.mutex_);
            st.log_scroll_ = std::max(0, st.log_scroll_ - kScrollStepRows);
            return true;
        }
        case TuiServerAction::refresh:
        case TuiServerAction::start:
        case TuiServerAction::stop:
        case TuiServerAction::command:
            submit_action(ctx, action);
            return true;
        case TuiServerAction::none:
        default:
            return false;
    }
}

} // namespace

// ===== 纯函数（可直接单测，不含网络与状态） =====

const std::vector<TuiServerEndpointRow>& tui_server_endpoint_rows() {
    static const std::vector<TuiServerEndpointRow> kRows = {
        {"GET", "/health", "无"},
        {"POST", "/api/command", "ctl"},
        {"GET", "/api/task", "ctl"},
        {"POST", "/admin/shutdown", "ctl"},
        {"GET", "/lingshu/v1/models", "v1_auth"},
        {"POST", "/lingshu/v1/chat/completions", "v1_auth"},
    };
    return kRows;
}

int tui_server_table_rows(int block_height) {
    const int rows = block_height - 3;
    return rows > 0 ? rows : 0;
}

TuiServerAction tui_server_action(int key) {
    if (key == 'r' || key == 'R') {
        return TuiServerAction::refresh;
    }
    if (key == 's' || key == 'S') {
        return TuiServerAction::start;
    }
    if (key == 'x' || key == 'X') {
        return TuiServerAction::stop;
    }
    if (key == 'c' || key == 'C') {
        return TuiServerAction::command;
    }
    if (key == kKeyUp || key == kKeyPageUp) {
        return TuiServerAction::scroll_up;
    }
    if (key == kKeyDown || key == kKeyPageDown) {
        return TuiServerAction::scroll_down;
    }
    return TuiServerAction::none;
}

std::vector<TuiServerButton> tui_server_buttons(const TuiRect& status_area) {
    std::vector<TuiServerButton> buttons;
    if (status_area.height < 2 || status_area.width <= 0) return buttons;
    const int y = status_area.y + 1;
    const int right = status_area.x + status_area.width;
    int x = status_area.x;
    const struct {
        const char* label_;
        TuiServerAction action_;
    } defs[] = {
        {"刷新 R", TuiServerAction::refresh},
        {"启动 S", TuiServerAction::start},
        {"停止 X", TuiServerAction::stop},
        {"命令 C", TuiServerAction::command},
    };
    for (const auto& def : defs) {
        const int width = ui::terminal::text_utils::string_width(def.label_) + 2;
        if (width <= 0 || x + width > right) break;
        buttons.push_back({TuiRect{x, y, width, 1}, def.action_, def.label_});
        x += width + 1;
    }
    return buttons;
}

TuiServerLayout tui_server_layout(const TuiRect& bounds) {
    TuiServerLayout layout;
    if (bounds.is_empty()) {
        return layout;
    }
    const int status_height = std::min(2, bounds.height);
    layout.status_ = TuiRect{bounds.x, bounds.y, bounds.width, status_height};
    int rest = bounds.height - status_height;
    if (rest <= 0) {
        return layout;
    }
    int y = bounds.y + status_height;

    int endpoint_height = 0;
    if (bounds.width >= kMinServerTableWidth) {
        endpoint_height = std::min(kMaxServerTableHeight, rest - 3);
        if (tui_server_table_rows(endpoint_height) <= 0) {
            endpoint_height = 0;
        }
    }
    if (endpoint_height > 0) {
        layout.endpoints_ =
            TuiRect{bounds.x, y, bounds.width, endpoint_height};
        y += endpoint_height;
        rest -= endpoint_height;
    }
    if (rest > 0) {
        layout.logs_ = TuiRect{bounds.x, y, bounds.width, rest};
    }
    return layout;
}

std::string tui_server_probe_label(health_probe_result result) {
    switch (result) {
        case health_probe_result::healthy:
            return "健康";
        case health_probe_result::wrong:
            return "契约不符";
        case health_probe_result::unreachable:
        default:
            return "不可达";
    }
}

std::string tui_server_status_line(std::uint16_t port,
                                   const health_probe_report& probe, bool ctl_ok,
                                   const std::string& ctl_detail) {
    std::string text = "后端 127.0.0.1:" + std::to_string(port) + "  探活:" +
                       tui_server_probe_label(probe.result);
    if (!probe.detail.empty()) {
        text += "（" + probe.detail + "）";
    }
    if (ctl_ok) {
        text += "  ctl:就绪";
        if (!ctl_detail.empty()) {
            text += " " + ctl_detail;
        }
    } else {
        text += "  ctl:不可用";
        if (!ctl_detail.empty()) {
            text += "（" + ctl_detail + "）";
        }
    }
    return text;
}

TuiServerViewState tui_server_view() {
    TuiServerState& st = server_state();
    std::lock_guard<std::mutex> lock(st.mutex_);
    TuiServerViewState view;
    view.busy_ = st.busy_;
    view.initialized_ = st.initialized_;
    view.probe_ = st.probe_.result;
    view.probe_detail_ = st.probe_.detail;
    view.ctl_ok_ = st.ctl_ok_;
    view.ctl_detail_ = st.ctl_detail_;
    view.log_count_ = static_cast<int>(st.logs_.size());
    view.log_scroll_ = st.log_scroll_;
    view.last_hint_ = st.last_hint_;
    return view;
}

std::vector<std::string> tui_server_logs() {
    TuiServerState& st = server_state();
    std::lock_guard<std::mutex> lock(st.mutex_);
    return st.logs_;
}

void tui_server_reset() {
    TuiServerState& st = server_state();
    std::lock_guard<std::mutex> lock(st.mutex_);
    st.probe_ = health_probe_report{};
    st.ctl_ok_ = false;
    st.ctl_detail_.clear();
    st.initialized_ = false;
    st.busy_ = false;
    st.logs_.clear();
    st.log_scroll_ = 0;
    st.last_hint_.clear();
}

namespace {

/**
 * @brief 模型服务页静态自注册（tui.md 第 8 章）
 *
 * 静态初始化期完成注册，主循环零改动；focusable_ 置 true 让 Tab 与内容区
 * 单击能把焦点送进页内（R/S/X/C 与日志翻页都在页焦点下生效）。
 */
struct ServerPageRegistrar {
    ServerPageRegistrar() {
        TuiPageDef def = tui_default_page_def(TuiPageId::model_server);
        def.title_ = "模型服务";
        def.draw_ = draw_server_page;
        def.on_key_ = server_page_key;
        def.on_mouse_ = server_page_mouse;
        def.focusable_ = true;
        tui_register_page(def);
    }
} g_server_page_registrar;

} // namespace
} // namespace lingshu