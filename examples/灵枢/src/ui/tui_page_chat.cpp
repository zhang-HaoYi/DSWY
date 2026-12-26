/**
 * @file tui_page_chat.cpp
 * @brief 对话页实现（Chat，T7）：v1 真对话、流式渲染与输入框
 *
 * 页面结构（tui.md 第 8 章自注册）：1 行页头（模型与状态）+ 消息流（折行
 * 分级渲染 + 滚动）+ 3 行输入框（库件 text_input）。焦点在页时按键先经
 * tui_chat_key_action 分派，ignore 的键交 tui_route_key 全局兜底。
 *
 * 协议面（v1_api.md）：POST /lingshu/v1/chat/completions、stream:true、
 * 逐 data 事件分类与增量抽取、事件边界收口（不等 EOF）、后端错误按
 * [本轮失败] 分级报出；请求在分离工作线程里跑，画面每帧照常刷新，
 * 流式增量随到随画。后端未启动时先走 probe_health，把人读原因写进消息流。
 *
 * 模型清单走既有转发通路（POST /api/command cmd=list），不新增端点；
 * v1_auth=1 时请求附 lingshu.ctl 的 Bearer 令牌（C11：与任务 token 分离）。
 *
 * 约束 C1：不被 LINGSHU_BUILD_UI 包裹；约束 C7：不引 Window 分支与
 * declarative 构型；约束 C10：只依赖控制台 VT 输出与原始输入。
 */

#include "ui/tui_page_chat.h"

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/primitives.h"
#include "UI/Terminal/terminal_ui.h"
#include "UI/Terminal/text_utils.h"
#include "commands/runtime_params.h"
#include "communication/llama/llama_stream_transport.hpp"
#include "config/path_text.h"
#include "parser/json/json_value.h"
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"
#include "ui/lingshu_tui_pages.h"
#include "ui/tui_page_common.h"

namespace lingshu {
namespace {

namespace oc = ui::terminal::colors::opencode;
using TuiRect = ui::terminal::rect;

/// v1 聊天端点（唯一出口，v1_api.md 第 1 章）
constexpr const char* kChatPath = "/lingshu/v1/chat/completions";
/// 流式请求总超时（与 --run 同口径：长 SSE 10 分钟）
constexpr int kStreamTimeoutMs = 120000;
/// 发送前探活超时（毫秒；本地后端正常为毫秒级）
constexpr int kProbeTimeoutMs = 600;
/// 连续失败提示阈值（与 roles/run_chat.cpp 同口径）
constexpr int kErrorHintThreshold = 3;
/// 消息流单次翻页行数
constexpr int kScrollStepRows = 3;
/// 消息流逻辑行上限（发送时裁剪，防长会话撑爆内存）
constexpr int kMaxTranscriptLines = 2000;
/// 输入框最长字符数
constexpr std::size_t kMaxDraftLength = 4096;

/// 特殊键页键码（terminal_ui_manager::translate_key 口径）
constexpr int kKeyUp = 0x0100;
constexpr int kKeyDown = 0x0101;
constexpr int kKeyLeft = 0x0102;
constexpr int kKeyRight = 0x0103;
constexpr int kKeyDelete = 0x0104;
constexpr int kKeyHome = 0x0105;
constexpr int kKeyEnd = 0x0106;
constexpr int kKeyPageUp = 0x0107;
constexpr int kKeyPageDown = 0x0108;

/// 回车（POSIX 下 Ctrl+M 同字节；Ctrl+J 的 10 不绑定，见 tui.md 第 6 章）
constexpr int kEnterKey = '\r';
/// 退格（POSIX 下 Ctrl+H 同字节，沿用库件 text_input 的退格语义）
constexpr int kBackspaceKey = '\b';

/// 页面状态：消息流、历史、模型清单、输入框与在途标志
///
/// 状态对象只分配不释放（new 出来的裸指针作函数内静态）：对话请求跑在
/// 分离工作线程上，进程退出时它可能仍在写状态，若让静态对象在退出期析构
/// 会与在途写入竞争；泄漏一处进程级状态换来退出路径无竞态。
struct TuiChatState {
    std::mutex mutex_;
    std::vector<TuiChatLine> lines_;
    std::vector<std::pair<std::string, std::string>> history_;
    std::vector<std::string> models_;
    int model_index_ = 0;
    std::string model_note_;
    bool busy_ = false;
    bool refreshing_ = false;
    bool initialized_ = false;
    int scroll_ = 0;
    int consecutive_errors_ = 0;
    std::unique_ptr<ui::terminal::text_input> input_;
    TuiRect input_rect_{};
    bool focus_input_ = true;    ///< 页内焦点子窗格（输入 / 消息流），点击同步更新
    TuiContext last_ctx_{};   ///< 仅主线程读写：输入框回车回调取发送上下文
};

TuiChatState& chat_state() {
    static TuiChatState* state = new TuiChatState();
    return *state;
}

/// 去掉首尾 ASCII 空白（只用于判定与发送，不动正文语义）
std::string trim_ascii(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    const auto is_space = [](char ch) {
        return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
    };
    while (begin < end && is_space(text[begin])) {
        ++begin;
    }
    while (end > begin && is_space(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

/// 行前缀（首行用；续行留空按左对齐）
std::string line_prefix(TuiChatLineLevel level) {
    switch (level) {
        case TuiChatLineLevel::user: return "你: ";
        case TuiChatLineLevel::assistant: return "助手: ";
        case TuiChatLineLevel::error: return "[错误] ";
        case TuiChatLineLevel::info:
        default: return "[提示] ";
    }
}

/// 行配色（分级渲染）
const ui::terminal::terminal_color& line_color(TuiChatLineLevel level) {
    switch (level) {
        case TuiChatLineLevel::user: return oc::accent;
        case TuiChatLineLevel::assistant: return oc::fg;
        case TuiChatLineLevel::error: return oc::error;
        case TuiChatLineLevel::info:
        default: return oc::dim;
    }
}

/// 前置声明：输入框回车回调（on_complete）先于实现可见
void send_draft_public(const std::string& raw, const TuiContext& ctx);

/// 输入框摆放：区域变化（首帧与 resize）时重建控件并保留文本与光标
void ensure_input(TuiChatState& st, const TuiRect& area) {
    if (st.input_ && st.input_rect_ == area) {
        return;
    }
    std::string text;
    std::size_t cursor = 0;
    if (st.input_) {
        text = st.input_->get_text();
        cursor = st.input_->get_cursor_position();
    }

    ui::terminal::text_input_config config;
    config.max_length = kMaxDraftLength;
    config.placeholder = "输入消息，Enter 发送（Ctrl+V 粘贴）";
    config.show_border = true;
    config.border = ui::terminal::border_style::single;
    config.border_fg = oc::border;
    config.background = oc::bg;
    config.foreground = oc::fg;
    config.on_complete = [](const std::string& value) {
        send_draft_public(value, chat_state().last_ctx_);
    };

    st.input_ = std::make_unique<ui::terminal::text_input>(area, config);
    if (!text.empty()) {
        st.input_->set_text(text);
        st.input_->set_cursor_position(cursor);
    }
    st.input_rect_ = area;
}

/// 追加一条消息流逻辑行（加锁）
int push_line(TuiChatState& st, const std::string& text, TuiChatLineLevel level) {
    std::lock_guard<std::mutex> lock(st.mutex_);
    st.lines_.push_back(TuiChatLine{text, level});
    return static_cast<int>(st.lines_.size()) - 1;
}

/// 往指定行追加流式增量（加锁；行号失效时丢弃该增量）
void append_to_line(TuiChatState& st, int index, const std::string& text) {
    std::lock_guard<std::mutex> lock(st.mutex_);
    if (index < 0 || index >= static_cast<int>(st.lines_.size())) {
        return;
    }
    st.lines_[static_cast<std::size_t>(index)].text += text;
}

/// 收口一轮失败：占位行为空则改写为错误行，否则另起错误行；连续失败给提示
void finish_error(TuiChatState& st, int index, const std::string& reason) {
    std::lock_guard<std::mutex> lock(st.mutex_);
    const std::string text = "[本轮失败] " + reason;
    if (index >= 0 && index < static_cast<int>(st.lines_.size()) &&
        st.lines_[static_cast<std::size_t>(index)].text.empty()) {
        st.lines_[static_cast<std::size_t>(index)].text = text;
        st.lines_[static_cast<std::size_t>(index)].level = TuiChatLineLevel::error;
    } else {
        st.lines_.push_back(TuiChatLine{text, TuiChatLineLevel::error});
    }
    ++st.consecutive_errors_;
    if (st.consecutive_errors_ >= kErrorHintThreshold) {
        st.lines_.push_back(TuiChatLine{
            "[提示] 已连续 " + std::to_string(st.consecutive_errors_) +
                " 轮失败；可继续输入重试，或先在模型服务页确认后端状态",
            TuiChatLineLevel::info});
    }
    st.busy_ = false;
}

/// 收口一轮成功（或空回复）：写历史、裁剪、复位连续失败计数
void finish_success(TuiChatState& st, int index, const std::string& user_text,
                    const std::string& reply, std::size_t max_turns,
                    std::size_t budget_chars) {
    std::lock_guard<std::mutex> lock(st.mutex_);
    if (reply.empty()) {
        if (index >= 0 && index < static_cast<int>(st.lines_.size())) {
            TuiChatLine& line = st.lines_[static_cast<std::size_t>(index)];
            if (line.text.empty()) {
                line.text = "（本轮无正文回复）";
                line.level = TuiChatLineLevel::info;
            }
        }
    } else {
        st.history_.push_back(std::make_pair(user_text, reply));
        tui_chat_trim_history(st.history_, max_turns, budget_chars);
    }
    st.consecutive_errors_ = 0;
    st.busy_ = false;
}

/**
 * @brief 跑一轮完整请求（分离工作线程体）
 *
 * 探活 -> 读模型运行参数（T1 模块，推 max_tokens 与历史预算）-> 组装 messages
 * -> 读 SSE 流式增量 -> 事件边界收口。全程不碰画面，状态写入一律加锁。
 */
void run_chat_request(const TuiContext& ctx, const std::string& user_text,
                      const std::string& model,
                      std::vector<std::pair<std::string, std::string>> history) {
    TuiChatState& st = chat_state();

    // 后端未启动：按既有探活口径给成人读原因（probe_health 的 detail）
    const health_probe_report probe = probe_health(ctx.port_, kProbeTimeoutMs);
    if (probe.result != health_probe_result::healthy) {
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.lines_.push_back(
            TuiChatLine{"后端不可达：" + probe.detail, TuiChatLineLevel::error});
        st.busy_ = false;
        return;
    }

    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        load_runtime_params(path_from_utf8(ctx.exe_dir_), model, warnings);
    const int max_tokens = tui_chat_max_tokens(params);
    const std::size_t max_turns = max_history_turns_from_params(params);
    const std::size_t budget_chars =
        history_char_budget(effective_context_tokens(params, 0));

    std::vector<TuiChatMessage> messages;
    messages.reserve(history.size() * 2 + 1);
    for (const std::pair<std::string, std::string>& turn : history) {
        messages.push_back(TuiChatMessage{"user", turn.first});
        messages.push_back(TuiChatMessage{"assistant", turn.second});
    }
    messages.push_back(TuiChatMessage{"user", user_text});

    // ctl 令牌：v1_auth=1 时 v1 端点要求 Bearer；读不到就不附，按后端配置裁决
    CtlInfo ctl;
    std::string ctl_error;
    std::string token;
    if (ctl_usable(path_from_utf8(ctx.exe_dir_), ctx.port_, ctl, ctl_error)) {
        token = ctl.token;
    }

    comm::llama::HttpRequest request;
    request.host = "127.0.0.1";
    request.port = ctx.port_;
    request.method = "POST";
    request.path = kChatPath;
    request.body = tui_chat_build_body(model, messages, max_tokens);
    request.content_type = "application/json";
    request.timeout_ms = kStreamTimeoutMs;
    if (!token.empty()) {
        request.headers.emplace_back("Authorization", "Bearer " + token);
    }

    const int reply_index = push_line(st, "", TuiChatLineLevel::assistant);

    std::shared_ptr<comm::llama::StreamTransport> transport =
        comm::llama::make_stream_socket_transport();
    bool stream_error = false;
    std::string error_text;
    std::string reply;

    const auto sent = transport->send_stream(
        request, [&](const comm::llama::StreamEvent& event) {
            switch (event.type) {
                case comm::llama::StreamEvent::Type::data: {
                    std::string payload_error;
                    const TuiChatPayloadKind kind =
                        tui_chat_classify_payload(event.data, payload_error);
                    if (kind == TuiChatPayloadKind::error) {
                        stream_error = true;
                        error_text = payload_error;
                        break;
                    }
                    if (kind == TuiChatPayloadKind::ignore) {
                        break;
                    }
                    const TuiChatDelta delta = tui_chat_extract_delta(event.data);
                    if (!delta.content.empty()) {
                        append_to_line(st, reply_index, delta.content);
                        reply += delta.content;
                    }
                    break;
                }
                case comm::llama::StreamEvent::Type::done:
                    break;
                case comm::llama::StreamEvent::Type::error:
                    stream_error = true;
                    error_text = event.data;
                    break;
                default:
                    break;
            }
        });

    if (!sent.ok() && !stream_error) {
        stream_error = true;
        error_text = sent.error_string();
    }
    if (stream_error) {
        finish_error(st, reply_index,
                     error_text.empty() ? std::string("流式请求失败") : error_text);
        return;
    }
    finish_success(st, reply_index, user_text, reply, max_turns, budget_chars);
}

/// 读模型清单（同步；调用方决定是否放进工作线程）
void refresh_models_blocking(const TuiContext& ctx) {
    TuiChatState& st = chat_state();
    if (ctx.port_ == 0) {
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.model_note_ = "未连接后端（port=0）";
        return;
    }
    CtlInfo ctl;
    std::string ctl_error;
    if (!ctl_usable(path_from_utf8(ctx.exe_dir_), ctx.port_, ctl, ctl_error)) {
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.model_note_ = "模型清单未取：ctl 不可用（" + ctl_error + "）";
        return;
    }
    command_reply reply;
    int http_status = 0;
    std::string error;
    if (!forward_command(ctx.port_, ctl.token, "list", {}, reply, http_status, error)) {
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.model_note_ = "模型清单未取：" + error;
        return;
    }
    if (reply.code != 0) {
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.model_note_ = "模型清单未取：code=" + std::to_string(reply.code) + " " +
                         reply.error;
        return;
    }
    std::vector<std::string> names = tui_page_parse_model_names(reply.data);
    std::lock_guard<std::mutex> lock(st.mutex_);
    st.models_ = names;
    if (st.model_index_ >= static_cast<int>(st.models_.size())) {
        st.model_index_ = 0;
    }
    st.model_note_ = "模型清单 " + std::to_string(st.models_.size()) + " 个";
}

/// 拉模型清单（异步；port=0 时同步写说明不起线程，测试环境零网络）
void refresh_models_async(const TuiContext& ctx) {
    TuiChatState& st = chat_state();
    {
        std::lock_guard<std::mutex> lock(st.mutex_);
        if (st.refreshing_) {
            return;
        }
        if (ctx.port_ == 0) {
            st.model_note_ = "未连接后端（port=0）";
            return;
        }
        st.refreshing_ = true;
    }
    std::thread([ctx]() {
        refresh_models_blocking(ctx);
        TuiChatState& worker_state = chat_state();
        std::lock_guard<std::mutex> lock(worker_state.mutex_);
        worker_state.refreshing_ = false;
    }).detach();
}

/// 发送草稿（主线程：入消息流 + 起分离工作线程）
void send_draft_public(const std::string& raw, const TuiContext& ctx) {
    TuiChatState& st = chat_state();
    const std::string text = trim_ascii(raw);
    std::string model;
    std::vector<std::pair<std::string, std::string>> history;
    {
        std::lock_guard<std::mutex> lock(st.mutex_);
        if (st.busy_ || text.empty()) {
            return;
        }
        st.lines_.push_back(TuiChatLine{text, TuiChatLineLevel::user});
        while (static_cast<int>(st.lines_.size()) > kMaxTranscriptLines) {
            st.lines_.erase(st.lines_.begin());
        }
        st.scroll_ = 0;
        st.busy_ = true;
        model = (st.model_index_ >= 0 &&
                 st.model_index_ < static_cast<int>(st.models_.size()))
                    ? st.models_[static_cast<std::size_t>(st.model_index_)]
                    : std::string();
        history = st.history_;
    }
    if (st.input_) {
        st.input_->clear();
    }
    if (ctx.port_ == 0) {
        std::lock_guard<std::mutex> lock(st.mutex_);
        st.lines_.push_back(TuiChatLine{
            "后端端口未就绪（TuiContext.port_ = 0），消息未发送",
            TuiChatLineLevel::error});
        st.busy_ = false;
        return;
    }
    std::thread([ctx, text, model, history]() {
        run_chat_request(ctx, text, model, history);
    }).detach();
}

/// 首帧初始化：端口为 0 只写说明，否则异步拉一次模型清单
void ensure_initialized(const TuiContext& ctx) {
    TuiChatState& st = chat_state();
    {
        std::lock_guard<std::mutex> lock(st.mutex_);
        if (st.initialized_) {
            return;
        }
        st.initialized_ = true;
        if (ctx.port_ == 0) {
            st.model_note_ = "未连接后端（port=0）";
            return;
        }
    }
    refresh_models_async(ctx);
}

/// 页头：模型、忙闲与清单状态、键位提示
void draw_header(ui::terminal::canvas& cvs, const TuiChatState& st,
                 const TuiRect& area, bool focused) {
    if (area.is_empty()) {
        return;
    }
    const ui::terminal::terminal_color& name_color =
        focused ? oc::accent : oc::dim;
    std::string name;
    if (st.models_.empty()) {
        name = "（无可用模型）";
    } else {
        const std::size_t index = static_cast<std::size_t>(st.model_index_);
        name = st.models_[index] + " (" + std::to_string(index + 1) + "/" +
               std::to_string(st.models_.size()) + ")";
    }
    const std::string head = "模型: " + name;
    cvs.draw_text_bounded(area.x, area.y, area.width, head, name_color, oc::bg);

    const int head_width = ui::terminal::text_utils::string_width(head);
    if (head_width >= area.width) {
        return;
    }
    std::string tail = st.busy_ ? "   生成中..." : "   空闲";
    if (!st.model_note_.empty()) {
        tail += "   " + st.model_note_;
    }
    tail += "   Ctrl+P/N 切模型  Ctrl+R 刷新  Enter 发送";
    cvs.draw_text_bounded(area.x + head_width, area.y, area.width - head_width, tail,
                          st.busy_ ? oc::warning : (focused ? oc::fg : oc::dim),
                          oc::bg);
}

/// 消息流：折行后按滚动窗口绘制，右侧画滚动条
void draw_transcript(ui::terminal::canvas& cvs, TuiChatState& st,
                     const TuiRect& area) {
    if (area.is_empty()) {
        return;
    }
    const int scrollbar = 1;
    const int text_width = std::max(1, area.width - scrollbar);

    struct Row {
        std::string text;
        TuiChatLineLevel level;
    };
    std::vector<Row> rows;
    rows.reserve(st.lines_.size());
    for (const TuiChatLine& line : st.lines_) {
        const std::string prefix = line_prefix(line.level);
        const int prefix_width = ui::terminal::text_utils::string_width(prefix);
        const int content_width = std::max(1, text_width - prefix_width);
        const std::vector<std::string> segments =
            tui_page_wrap(line.text, content_width);
        for (std::size_t i = 0; i < segments.size(); ++i) {
            rows.push_back(Row{(i == 0 ? prefix : std::string()) + segments[i],
                               line.level});
        }
    }

    const int total = static_cast<int>(rows.size());
    const int max_scroll = std::max(0, total - area.height);
    if (st.scroll_ > max_scroll) {
        st.scroll_ = max_scroll;
    }
    if (st.scroll_ < 0) {
        st.scroll_ = 0;
    }
    const int start = tui_page_window_start(total, area.height, st.scroll_);
    for (int i = 0; i < area.height && start + i < total; ++i) {
        const Row& row = rows[static_cast<std::size_t>(start + i)];
        cvs.draw_text_bounded(area.x, area.y + i, text_width, row.text,
                              line_color(row.level), oc::bg);
    }

    // 滚动条：内容超出视口才画（拇指按可见比例定位）
    if (total > area.height && area.width > 0) {
        const int track = area.height;
        const int thumb = std::max(1, track * track / total);
        const int max_offset = track - thumb;
        const int offset =
            max_offset > 0 ? (max_offset * start) / std::max(1, total - area.height)
                           : 0;
        const int bar_x = area.x + area.width - 1;
        for (int i = 0; i < track; ++i) {
            const bool on_thumb = i >= offset && i < offset + thumb;
            cvs.set_cell(bar_x, area.y + i,
                         ui::terminal::cell{on_thumb ? U'\u2588' : U'\u2502',
                                            on_thumb ? oc::accent : oc::dim,
                                            oc::bg});
        }
    }
}

/// 模型导航栏绘制（对话界面ui构型第二列：模型1 / 模型2 / 模型3 …）
void draw_model_nav(ui::terminal::canvas& cvs, const TuiChatState& st,
                    const TuiRect& box, bool focused) {
    if (box.width < 5 || box.height < 4) {
        return;
    }
    ui::terminal::primitives::draw_titled_border(
        cvs, box, "模型导航栏", ui::terminal::border_style::single, oc::border, oc::bg,
        focused ? oc::accent : oc::title, oc::bg);
    const TuiRect inner{box.x + 1, box.y + 1, box.width - 2, box.height - 2};
    if (st.models_.empty()) {
        cvs.draw_text_bounded(inner.x, inner.y, inner.width, "（无模型）", oc::dim, oc::bg);
        return;
    }
    for (int i = 0; i < inner.height && i < static_cast<int>(st.models_.size()); ++i) {
        const bool selected = i == st.model_index_;
        const ui::terminal::terminal_color fg = selected ? oc::bg : oc::fg;
        const ui::terminal::terminal_color bg = selected ? (focused ? oc::accent : oc::input_bg)
                                                         : oc::bg;
        cvs.draw_rect(inner.x, inner.y + i, inner.width, 1, U' ', fg, bg,
                      ui::terminal::fill_mode::filled);
        const std::string line = "模型" + std::to_string(i + 1) + " " +
                                 st.models_[static_cast<std::size_t>(i)];
        cvs.draw_text_bounded(inner.x, inner.y + i, inner.width, line, fg, bg);
    }
}

/// 页绘制回调（每帧一次，bounds 为页内容区内区）
void draw_chat_page(ui::terminal::canvas& cvs, const TuiContext& ctx,
                    const TuiRect& bounds, bool focused) {
    if (bounds.is_empty()) {
        return;
    }
    TuiChatState& st = chat_state();
    ensure_initialized(ctx);
    st.last_ctx_ = ctx;   // 仅主线程：输入框回车回调据此发送

    const TuiChatLayout layout = tui_chat_layout(bounds);
    std::lock_guard<std::mutex> lock(st.mutex_);

    if (!layout.model_nav_.is_empty()) {
        draw_model_nav(cvs, st, layout.model_nav_, focused);
    }
    if (!layout.model_info_.is_empty()) {
        ui::terminal::primitives::draw_titled_border(
            cvs, layout.model_info_, "模型具体信息", ui::terminal::border_style::single,
            oc::border, oc::bg, oc::title, oc::bg);
    }
    draw_header(cvs, st, layout.header_, focused);
    if (!layout.dialog_.is_empty()) {
        ui::terminal::primitives::draw_titled_border(
            cvs, layout.dialog_, "对话框", ui::terminal::border_style::single,
            oc::border, oc::bg, focused ? oc::accent : oc::title, oc::bg);
    }
    if (!layout.transcript_.is_empty()) {
        draw_transcript(cvs, st, layout.transcript_);
    }
    if (!layout.input_.is_empty()) {
        ensure_input(st, layout.input_);
        st.input_->render(cvs);
        const std::string title = "输入框（Enter 发送 · Ctrl+V 粘贴）";
        const int max_title = std::max(0, layout.input_.width - 4);
        cvs.draw_text(layout.input_.x + 2, layout.input_.y,
                      ui::terminal::text_utils::truncate_utf8(title, max_title),
                      oc::accent, oc::bg);
    }
}

/// 页鼠标：点击输入框定位光标、消息流滚轮直滚、move 驱动悬浮态
bool chat_page_mouse(const ui::terminal::terminal_mouse_event& mouse,
                     const TuiContext& /*ctx*/, const TuiRect& bounds, bool focused) {
    if (!focused || bounds.is_empty()) return false;
    TuiChatState& st = chat_state();
    const TuiChatLayout layout = tui_chat_layout(bounds);
    const bool press = (mouse.type == ui::terminal::terminal_mouse_event::kind::press ||
                        mouse.type == ui::terminal::terminal_mouse_event::kind::double_click);
    const bool move = (mouse.type == ui::terminal::terminal_mouse_event::kind::move);
    const bool wheel = (mouse.type == ui::terminal::terminal_mouse_event::kind::wheel);

    // 模型导航栏：点击/双击选中模型，滚轮上下切换
    if (!layout.model_nav_.is_empty() &&
        layout.model_nav_.contains(mouse.x, mouse.y)) {
        std::lock_guard<std::mutex> lock(st.mutex_);
        const int count = static_cast<int>(st.models_.size());
        if (count > 0) {
            if (wheel) {
                const int step = mouse.wheel_delta >= 0 ? -1 : 1;
                st.model_index_ = (st.model_index_ + step + count) % count;
            } else if (press && mouse.button == 1) {
                const int row = mouse.y - (layout.model_nav_.y + 1);
                if (row >= 0 && row < count) {
                    st.model_index_ = row;
                }
            }
        }
        return true;
    }

    if (!layout.input_.is_empty() && layout.input_.contains(mouse.x, mouse.y)) {
        if (press && mouse.button == 1) {
            st.focus_input_ = true;
            std::lock_guard<std::mutex> lock(st.mutex_);
            ensure_input(st, layout.input_);
            st.input_->handle_mouse(mouse, 0, 0);
        }
        return true;
    }
    if (!layout.transcript_.is_empty() &&
        layout.transcript_.contains(mouse.x, mouse.y)) {
        if (wheel) {
            std::lock_guard<std::mutex> lock(st.mutex_);
            st.scroll_ = std::max(0, st.scroll_ +
                (mouse.wheel_delta >= 0 ? kScrollStepRows : -kScrollStepRows));
        } else if (press && mouse.button == 1) {
            st.focus_input_ = false;
        }
        return true;
    }
    if (layout.header_.contains(mouse.x, mouse.y)) {
        return press || move;
    }
    return false;
}

/// 页按键回调：焦点在页时逐键调用；true = 页内消费
bool chat_page_key(int key, const TuiContext& ctx, const TuiRect& bounds,
                   bool focused) {
    (void)bounds;
    (void)focused;
    TuiChatState& st = chat_state();
    if (key == 9) {  // Tab 在输入与消息流之间循环
        st.focus_input_ = !st.focus_input_;
        return true;
    }
    switch (tui_chat_key_action(key)) {
        case TuiChatKeyAction::scroll_up: {
            std::lock_guard<std::mutex> lock(st.mutex_);
            st.scroll_ += kScrollStepRows;
            return true;
        }
        case TuiChatKeyAction::scroll_down: {
            std::lock_guard<std::mutex> lock(st.mutex_);
            st.scroll_ = std::max(0, st.scroll_ - kScrollStepRows);
            return true;
        }
        case TuiChatKeyAction::model_prev:
        case TuiChatKeyAction::model_next: {
            const int step =
                (tui_chat_key_action(key) == TuiChatKeyAction::model_prev) ? -1 : 1;
            std::lock_guard<std::mutex> lock(st.mutex_);
            const int count = static_cast<int>(st.models_.size());
            if (count > 0) {
                st.model_index_ = (st.model_index_ + step + count) % count;
            }
            return true;
        }
        case TuiChatKeyAction::model_refresh:
            refresh_models_async(ctx);
            return true;
        case TuiChatKeyAction::edit:
        case TuiChatKeyAction::send: {
            // 回车经输入框 on_complete 回调落到 send_draft；其余键直接交控件
            ensure_input(st, st.input_rect_);
            st.input_->handle_key(key);
            return true;
        }
        case TuiChatKeyAction::ignore:
        default:
            return false;
    }
}

} // namespace

// ===== 协议纯函数（可直接单测，不含网络与状态） =====

std::string tui_chat_build_body(const std::string& model,
                                const std::vector<TuiChatMessage>& messages,
                                int max_tokens) {
    using parser::json::json_value;
    json_value body;
    body["model"] = json_value(model);

    json_value::array_type message_array;
    message_array.reserve(messages.size());
    for (const TuiChatMessage& message : messages) {
        json_value item;
        item["role"] = json_value(message.role);
        item["content"] = json_value(message.content);
        message_array.push_back(std::move(item));
    }
    body["messages"] = json_value(std::move(message_array));
    body["stream"] = json_value(true);
    body["max_tokens"] = json_value(max_tokens);

    // llama.cpp 的 chat template 支持 enable_thinking=false 关闭思考；
    // 模板不识别该字段时思考仍可能占用生成预算（与 --run 同口径）
    json_value kwargs;
    kwargs["enable_thinking"] = json_value(false);
    body["chat_template_kwargs"] = std::move(kwargs);
    return body.serialize();
}

TuiChatPayloadKind tui_chat_classify_payload(const std::string& raw,
                                             std::string& error_text) {
    error_text.clear();
    const std::string text = trim_ascii(raw);
    if (text.empty() || text == "[DONE]") {
        return TuiChatPayloadKind::ignore;
    }
    try {
        const parser::json::json_value value = parser::json::json_value::parse(text);
        if (value.is_null()) {
            error_text = text;
            return TuiChatPayloadKind::error;
        }
        if (value.is_string()) {
            error_text = value.as_string();
            return TuiChatPayloadKind::error;
        }
        if (value.is_object()) {
            const parser::json::json_value& error = value["error"];
            if (error.is_string()) {
                error_text = error.as_string();
                return TuiChatPayloadKind::error;
            }
            const parser::json::json_value& choices = value["choices"];
            if (choices.is_array()) {
                return TuiChatPayloadKind::delta;
            }
            return TuiChatPayloadKind::ignore;
        }
        return TuiChatPayloadKind::ignore;
    } catch (...) {
        error_text = text;
        return TuiChatPayloadKind::error;
    }
}

TuiChatDelta tui_chat_extract_delta(const std::string& raw) {
    TuiChatDelta delta;
    try {
        const parser::json::json_value value = parser::json::json_value::parse(raw);
        if (!value.is_object()) {
            return delta;
        }
        const parser::json::json_value& choices = value["choices"];
        if (!choices.is_array() || choices.size() == 0) {
            return delta;
        }
        const parser::json::json_value& choice = choices[static_cast<std::size_t>(0)];
        if (!choice.is_object()) {
            return delta;
        }
        const parser::json::json_value& stream_delta = choice["delta"];
        if (!stream_delta.is_object()) {
            return delta;
        }
        const parser::json::json_value& content = stream_delta["content"];
        if (content.is_string()) {
            delta.content = content.as_string();
        }
        const parser::json::json_value& reasoning = stream_delta["reasoning_content"];
        if (reasoning.is_string()) {
            delta.reasoning = reasoning.as_string();
        }
        const parser::json::json_value& finish = choice["finish_reason"];
        delta.stop = finish.is_string() && !finish.as_string().empty();
    } catch (...) {
        // 结构不符一律回空值，不抛出
    }
    return delta;
}

void tui_chat_trim_history(std::vector<std::pair<std::string, std::string>>& history,
                           std::size_t max_turns, std::size_t budget_chars) {
    while (history.size() > max_turns) {
        history.erase(history.begin());
    }
    const auto total_chars = [](const std::vector<std::pair<std::string, std::string>>& h) {
        std::size_t total = 0;
        for (const std::pair<std::string, std::string>& turn : h) {
            total += turn.first.size() + turn.second.size();
        }
        return total;
    };
    while (!history.empty() && total_chars(history) > budget_chars) {
        history.erase(history.begin());
    }
}

int tui_chat_max_tokens(const std::map<std::string, std::string>& params) {
    int context_length = kDefaultContextTokens;
    const auto it = params.find("context_length");
    if (it != params.end()) {
        try {
            const int parsed = std::stoi(it->second);
            if (parsed >= 512) {
                context_length = parsed;
            }
        } catch (...) {
            // 非法值回落内置缺省
        }
    }
    int value = context_length / 2;
    if (value > 1024) {
        value = 1024;
    }
    if (value < 256) {
        value = 256;
    }
    return value;
}

TuiChatLayout tui_chat_layout(const TuiRect& bounds) {
    TuiChatLayout layout;
    if (bounds.is_empty() || bounds.width < 8 || bounds.height < 5) {
        return layout;
    }
    // 三栏：左模型导航栏 | 右区（上 模型具体信息 / 中 对话框 / 下 输入框）
    const ui::terminal::SplitBounds split =
        ui::terminal::split_bounds(bounds, 0.22f, ui::terminal::split_axis::left_right);
    layout.model_nav_ = split.first_;
    const TuiRect& right = split.second_;
    if (right.width < 6 || right.height < 3) {
        return layout;
    }
    int info_height = 3;   // 边框 + 1 行模型具体信息 + 边框
    int input_height = (right.height >= 11) ? 5 : ((right.height >= 7) ? 4 : 0);
    int dialog_height = right.height - info_height - input_height;
    if (dialog_height < 3) {
        info_height = (right.height >= 6) ? 3 : 0;
        input_height = (right.height - info_height >= 7) ? 4 : 0;
        dialog_height = right.height - info_height - input_height;
    }
    int y = right.y;
    if (info_height > 0) {
        layout.model_info_ = TuiRect{right.x, y, right.width, info_height};
        layout.header_ = TuiRect{right.x + 1, y + 1,
                                 std::max(0, right.width - 2), info_height - 2};
        y += info_height;
    }
    if (dialog_height > 0) {
        layout.dialog_ = TuiRect{right.x, y, right.width, dialog_height};
        layout.transcript_ = TuiRect{right.x + 1, y + 1,
                                     std::max(0, right.width - 2), dialog_height - 2};
        y += dialog_height;
    }
    if (input_height > 0) {
        layout.input_ = TuiRect{right.x, y, right.width, input_height};
    }
    return layout;
}

void tui_chat_select_model(const std::string& model) {
    if (model.empty()) {
        return;
    }
    TuiChatState& st = chat_state();
    std::lock_guard<std::mutex> lock(st.mutex_);
    for (std::size_t i = 0; i < st.models_.size(); ++i) {
        if (st.models_[i] == model) {
            st.model_index_ = static_cast<int>(i);
            return;
        }
    }
    st.models_.insert(st.models_.begin(), model);
    st.model_index_ = 0;
}

TuiChatKeyAction tui_chat_key_action(int key) {
    if (key == kEnterKey) {
        return TuiChatKeyAction::send;
    }
    if (key == kBackspaceKey || key == kKeyDelete || key == kKeyLeft ||
        key == kKeyRight || key == kKeyHome || key == kKeyEnd ||
        key == ui::terminal::terminal_ui_manager::kPasteKey) {
        return TuiChatKeyAction::edit;
    }
    if (key == kKeyPageUp || key == kKeyUp) {
        return TuiChatKeyAction::scroll_up;
    }
    if (key == kKeyPageDown || key == kKeyDown) {
        return TuiChatKeyAction::scroll_down;
    }
    // 页内 Ctrl 快捷键只占 P / N / R：其余 Ctrl 组合（含 Ctrl+C 与全局切页键
    // Ctrl+T/B/L/G/O/D）与鼠标折键一律不消费，交全局兜底（tui.md 第 6 章）
    if (key == ui::terminal::terminal_ui_manager::ctrl_key('P')) {
        return TuiChatKeyAction::model_prev;
    }
    if (key == ui::terminal::terminal_ui_manager::ctrl_key('N')) {
        return TuiChatKeyAction::model_next;
    }
    if (key == ui::terminal::terminal_ui_manager::ctrl_key('R')) {
        return TuiChatKeyAction::model_refresh;
    }
    if (ui::terminal::terminal_ui_manager::is_non_text_key(key)) {
        return TuiChatKeyAction::ignore;
    }
    if (key >= 0x0100 && key <= 0x0108) {
        return TuiChatKeyAction::ignore;   // 未接管的特殊键
    }
    if (key >= 32) {
        return TuiChatKeyAction::edit;     // ASCII 与 Unicode 字符
    }
    return TuiChatKeyAction::ignore;       // Tab / ESC 等控制字节
}

TuiChatViewState tui_chat_view() {
    TuiChatState& st = chat_state();
    std::lock_guard<std::mutex> lock(st.mutex_);
    TuiChatViewState view;
    view.busy_ = st.busy_;
    view.model_index_ = st.model_index_;
    view.model_count_ = static_cast<int>(st.models_.size());
    view.model_ = (st.model_index_ >= 0 &&
                   st.model_index_ < static_cast<int>(st.models_.size()))
                      ? st.models_[static_cast<std::size_t>(st.model_index_)]
                      : std::string();
    view.line_count_ = static_cast<int>(st.lines_.size());
    view.scroll_ = st.scroll_;
    view.model_note_ = st.model_note_;
    if (st.input_) {
        view.draft_ = st.input_->get_text();
    }
    return view;
}

std::vector<TuiChatLine> tui_chat_lines() {
    TuiChatState& st = chat_state();
    std::lock_guard<std::mutex> lock(st.mutex_);
    return st.lines_;
}

void tui_chat_reset() {
    TuiChatState& st = chat_state();
    std::lock_guard<std::mutex> lock(st.mutex_);
    st.lines_.clear();
    st.history_.clear();
    st.models_.clear();
    st.model_index_ = 0;
    st.model_note_.clear();
    st.busy_ = false;
    st.refreshing_ = false;
    st.initialized_ = false;
    st.scroll_ = 0;
    st.consecutive_errors_ = 0;
    st.input_.reset();
    st.input_rect_ = TuiRect{};
    st.last_ctx_ = TuiContext{};
}

namespace {

/**
 * @brief 对话页静态自注册（tui.md 第 8 章）
 *
 * 静态初始化期完成注册，主循环零改动；focusable_ 置 true 让 Tab 与内容区
 * 单击能把焦点送进页内（页内 Tab 语义由本页解释为不消费）。
 */
struct ChatPageRegistrar {
    ChatPageRegistrar() {
        TuiPageDef def = tui_default_page_def(TuiPageId::chat);
        def.title_ = "对话";
        def.draw_ = draw_chat_page;
        def.on_key_ = chat_page_key;
        def.on_mouse_ = chat_page_mouse;
        def.focusable_ = true;
        tui_register_page(def);
    }
} g_chat_page_registrar;

} // namespace
} // namespace lingshu