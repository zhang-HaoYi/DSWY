/**
 * @file tui_page_library.cpp
 * @brief T6 模型库页实现：扫描列表 + Model Information 详情 + 加载动作
 *
 * 结构：页状态为进程级单例（new 出来永不析构，后台加载/回读线程与主循环
 * 并发访问安全）；左侧模型列表（list_view）+ 右侧详情（键值行），中间 1 列
 * 分隔条经库件 layout.h 的 split_bounds 二分。加载与运行状态回读都在后台
 * detached 线程执行，主循环每帧加锁读快照，不阻塞画面。
 *
 * 约束 C1：不被 LINGSHU_BUILD_UI 包裹；约束 C7：只 include UI/Terminal 头
 * 与本例自有头；约束 C10：只依赖控制台 VT 输出与原始输入。
 * 键位绑定避开 Ctrl+H/I/J/M/V；Ctrl+D 归下载信息覆盖层（T5），本页不消费。
 */

#include "ui/tui_page_library.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <thread>

#include "UI/Terminal/control/list_view.h"
#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/layout.h"
#include "UI/Terminal/primitives.h"
#include "UI/Terminal/terminal_ui.h"
#include "communication/llama/llama_stream_transport.hpp"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"
#include "ui/lingshu_tui_pages.h"

namespace lingshu {

/// 回读状态初始占位（首帧未回读时 running_status_ 的文案）
constexpr const char* kRunningStatusIdle = "未回读（按 U 刷新）";
/// 回读请求提示（U 键按下时先写状态行，回读完成结果覆盖它）
constexpr const char* kReadbackRequestHint = "已请求回读运行状态";
/// 回读进行中文案（running_status_ 在请求后写入）
constexpr const char* kReadbackInProgress = "回读中...";

namespace {

namespace oc = ui::terminal::colors::opencode;

using TuiRect = ui::terminal::rect;

/// 特殊键键码（terminal_ui_manager::translate_key 口径，与五页框架同源）
constexpr int kKeyUp = 0x0100;
constexpr int kKeyDown = 0x0101;
constexpr int kKeyLeft = 0x0102;
constexpr int kKeyRight = 0x0103;
constexpr int kKeyHome = 0x0105;
constexpr int kKeyEnd = 0x0106;
constexpr int kKeyPageUp = 0x0107;
constexpr int kKeyPageDown = 0x0108;
constexpr int kTabKey = 9;
constexpr int kEscapeKey = 27;

/// 加载请求读超时（llama-server 首次拉起可达数十秒，与 run_chat 同口径）
constexpr int kLoadTimeoutMs = 120000;
/// 后端 v1 会话端点（--run 同一路径，加载经它触发 ensure_model）
constexpr const char* kBackendChatPath = "/lingshu/v1/chat/completions";

/// 页状态：进程级单例，new 出来永不析构（后台线程持引用安全，见文件头说明）
struct LibraryPageState {
    std::vector<InstalledModel> models_;
    ui::terminal::list_view list_;
    bool scanned_ = false;
    std::string status_;

    // 详情缓存（选中下标 / 标签页变化或重扫后重算）
    int detail_index_ = -1;
    TuiModelDetailTab detail_tab_ = TuiModelDetailTab::info;
    int detail_scroll_ = 0;
    std::vector<std::pair<std::string, std::string>> detail_fields_;
    TuiDoubleClickGuard double_click_;  ///< 模型列表双击弹窗判定

    // 运行状态快照（forward 协议 GET /api/task 的 running_models 口径）
    std::mutex running_mutex_;
    std::vector<live_model_view> running_;
    std::string running_status_ = kRunningStatusIdle;
    std::atomic<bool> running_fetching_{false};
    std::atomic<unsigned long long> running_version_{0};  ///< 快照版本（主循环据此失效详情）

    // 状态行（后台加载线程也写，统一经 status_mutex_ 保护）
    std::mutex status_mutex_;

    // 加载动作（后台线程，进行中拒绝重复触发）
    std::atomic<bool> load_in_flight_{false};
};

/// 状态行写（后台线程与主循环共用一把锁）
void set_status(LibraryPageState& s, const std::string& text) {
    std::lock_guard<std::mutex> lock(s.status_mutex_);
    s.status_ = text;
}

/// 状态行读
std::string get_status(LibraryPageState& s) {
    std::lock_guard<std::mutex> lock(s.status_mutex_);
    return s.status_;
}

/// 页状态单例：故意泄漏（进程级生命周期），后台 detached 线程写入无退出竞态
LibraryPageState& state() {
    static LibraryPageState* instance = new LibraryPageState();
    return *instance;
}

/// 是否为交还全局路由的键（Ctrl+C 恒退出、Ctrl 语义键切页、Ctrl+D 下载覆盖层）
bool is_global_pass_key(int key) {
    if (key == 3) {
        return true;
    }
    using manager = ui::terminal::terminal_ui_manager;
    return key == manager::ctrl_key('C') || key == manager::ctrl_key('T') ||
           key == manager::ctrl_key('B') || key == manager::ctrl_key('L') ||
           key == manager::ctrl_key('G') || key == manager::ctrl_key('O') ||
           key == manager::ctrl_key('D');
}

/// Enter 判定（回车的两种字节形态都收，raw 模式平台差异）
bool is_enter_key(int key) {
    return key == static_cast<int>(ui::terminal::text_input::KEY_ENTER) || key == '\n';
}

/// 读 lingshu.ctl 令牌（失败返回空串，v1_auth 开启时请求会被拒）
std::string read_ctl_token(const TuiContext& ctx) {
    CtlInfo info;
    std::string error;
    if (!ctl_usable(path_from_utf8(ctx.exe_dir_), 0, info, error)) {
        return std::string();
    }
    return info.token;
}

/// 扫描并重建列表（保留高亮下标）
void rescan_models(LibraryPageState& s, const TuiContext& ctx) {
    const int highlight = s.list_.get_highlight();
    const LingshuConfig cfg = load_config(path_from_utf8(ctx.exe_dir_));
    s.models_ = library_scan_rows(cfg.models_dir);
    s.list_.clear_items();
    for (std::size_t i = 0; i < s.models_.size(); ++i) {
        s.list_.add_item(ui::terminal::list_view_item(static_cast<int>(i),
                                                      s.models_[i].name));
    }
    if (!s.models_.empty()) {
        const int clamped = highlight >= 0 && highlight < static_cast<int>(s.models_.size())
                                ? highlight
                                : 0;
        s.list_.set_highlight(clamped);
    }
    s.scanned_ = true;
    s.detail_index_ = -1;  // 失效详情缓存
    set_status(s, s.models_.empty()
                      ? "扫描完成：models_dir 无模型（或目录不存在）"
                      : "扫描完成：" + std::to_string(s.models_.size()) + " 个模型");
}

/// 重算选中模型的详情键值（gguf 元数据只在选中变化时读，不逐帧读盘）
void refresh_detail(LibraryPageState& s, const TuiContext& ctx) {
    const int index = s.list_.get_highlight();
    if (index < 0 || index >= static_cast<int>(s.models_.size())) {
        s.detail_index_ = -1;
        s.detail_fields_.clear();
        return;
    }
    if (index == s.detail_index_ && !s.detail_fields_.empty()) {
        return;
    }
    const InstalledModel& model = s.models_[static_cast<std::size_t>(index)];
    if (s.detail_tab_ == TuiModelDetailTab::inference) {
        s.detail_fields_ = library_inference_tab_fields();
        s.detail_index_ = index;
        return;
    }
    if (s.detail_tab_ == TuiModelDetailTab::load) {
        std::vector<std::string> warnings;
        const std::map<std::string, std::string> params =
            load_model_params(path_from_utf8(ctx.exe_dir_), model.name, warnings);
        s.detail_fields_ = library_load_tab_fields(params);
        s.detail_index_ = index;
        return;
    }
    const ModelFixedParams fixed =
        inspect_model_fixed_params_in_dir(model.name, path_from_utf8(model.dir_utf8));
    bool params_exists = false;
    const std::filesystem::path params_path =
        model_params_file(path_from_utf8(ctx.exe_dir_), model.name);
    if (!params_path.empty()) {
        std::error_code ec;
        params_exists = std::filesystem::is_regular_file(params_path, ec) && !ec;
    }
    std::string running_state;
    {
        std::lock_guard<std::mutex> lock(s.running_mutex_);
        running_state = library_running_display(s.running_status_, s.running_, model.name);
    }
    s.detail_fields_ = library_detail_fields(model, fixed, params_exists, running_state);
    s.detail_index_ = index;
}

/**
 * @brief 后台回读运行状态（forward 协议 GET /api/task，Bearer ctl 令牌）
 *
 * running_models 由后端现算（task 协议口径），不缓存不合并 ModelCache。
 */
void start_running_refresh(const TuiContext& ctx) {
    LibraryPageState& s = state();
    if (s.running_fetching_.exchange(true)) {
        return;
    }
    const std::string token = read_ctl_token(ctx);
    const std::uint16_t port = ctx.port_;
    {
        std::lock_guard<std::mutex> lock(s.running_mutex_);
        s.running_status_ = kReadbackInProgress;
    }
    std::thread([token, port]() {
        LibraryPageState& s = state();
        task_reply reply;
        int http_status = 0;
        std::string error;
        std::string status;
        if (!forward_task(port, token, reply, http_status, error)) {
            status = "回读失败: " + error;
        } else if (!reply.valid || reply.code != 0) {
            status = "回读失败: " + (reply.error.empty() ? std::string("协议错或鉴权失败")
                                                         : reply.error);
        } else {
            std::lock_guard<std::mutex> lock(s.running_mutex_);
            s.running_ = reply.running_models;
            status =
                "回读成功: 运行中模型 " + std::to_string(reply.running_models.size()) + " 个";
        }
        {
            std::lock_guard<std::mutex> lock(s.running_mutex_);
            s.running_status_ = status;
        }
        set_status(s, status);  // 终态写状态行：请求提示 -> 完成时被结果覆盖
        s.running_fetching_.store(false);
        s.running_version_.fetch_add(1);  // 主循环据此失效详情缓存（不在后台碰主循环状态）
    }).detach();
}

/**
 * @brief 后台加载选中模型（走既有 run 协议：POST /lingshu/v1/chat/completions）
 *
 * 后端先经 V1Runtime::ensure_model 定位模型 -> 闸门 -> 拉起 llama-server
 * （与 --run 完全同一链路），首个非错误 SSE 载荷即视为加载成功；失败载荷
 * 经 library_sse_error_text 判定。加载完成后回读一次运行状态。
 */
void start_model_load(const TuiContext& ctx, const std::string& model) {
    LibraryPageState& s = state();
    if (s.load_in_flight_.exchange(true)) {
        return;
    }
    const std::string token = read_ctl_token(ctx);
    const std::uint16_t port = ctx.port_;
    const std::string exe_dir = ctx.exe_dir_;
    set_status(s, "加载中: " + model + "（llama-server 首次启动可能需数十秒）...");
    std::thread([token, port, exe_dir, model]() {
        LibraryPageState& s = state();
        using parser::json::json_value;
        json_value body;
        body["model"] = json_value(model);
        json_value::array_type messages;
        json_value message;
        message["role"] = json_value("user");
        message["content"] = json_value("ping");
        messages.push_back(std::move(message));
        body["messages"] = json_value(std::move(messages));
        body["stream"] = json_value(true);
        body["max_tokens"] = json_value(1);
        json_value kwargs;
        kwargs["enable_thinking"] = json_value(false);
        body["chat_template_kwargs"] = std::move(kwargs);

        comm::llama::HttpRequest request;
        request.host = "127.0.0.1";
        request.port = port;
        request.method = "POST";
        request.path = kBackendChatPath;
        request.body = body.serialize();
        request.content_type = "application/json";
        request.timeout_ms = kLoadTimeoutMs;
        if (!token.empty()) {
            request.headers.emplace_back("Authorization", "Bearer " + token);
        }

        std::string error_text;
        bool saw_good_payload = false;
        const auto transport = comm::llama::make_stream_socket_transport();
        const auto sent = transport->send_stream(
            request, [&](const comm::llama::StreamEvent& event) {
                if (event.type == comm::llama::StreamEvent::Type::data) {
                    const std::string payload_error = library_sse_error_text(event.data);
                    if (!payload_error.empty()) {
                        if (error_text.empty()) {
                            error_text = payload_error;
                        }
                    } else if (!event.data.empty() && event.data != "[DONE]") {
                        saw_good_payload = true;
                    }
                } else if (event.type == comm::llama::StreamEvent::Type::error) {
                    if (error_text.empty()) {
                        error_text = event.data;
                    }
                }
            });

        std::string status;
        if (!error_text.empty()) {
            status = "加载失败: " + error_text;
        } else if (!sent.ok()) {
            status = "加载失败: " + sent.error_string();
        } else {
            status = saw_good_payload ? "已加载: " + model + "（v1 端点就绪）"
                                      : "已加载: " + model;
        }
        set_status(s, status);
        s.load_in_flight_.store(false);
        // 加载成功后回读一次运行状态（复用回读线程）
        if (status.rfind("已加载", 0) == 0) {
            start_running_refresh(TuiContext{exe_dir, port});
        }
    }).detach();
}

/// 单行绘制（截断到宽度）
void draw_single_line(ui::terminal::canvas& cvs, int x, int y, int width,
                      const std::string& text, const ui::terminal::terminal_color& fg) {
    if (width <= 0) {
        return;
    }
    cvs.draw_text_bounded(x, y, width, text, fg, oc::bg);
}

/// 模型库页整帧绘制
void draw_library_page(ui::terminal::canvas& cvs, const TuiContext& ctx,
                       const TuiRect& inner, bool focused) {
    LibraryPageState& s = state();
    if (inner.is_empty()) {
        return;
    }
    if (!s.scanned_) {
        rescan_models(s, ctx);
        start_running_refresh(ctx);  // 首帧回读一次运行状态
    }
    // 后台回读完成 → 失效详情缓存，下一次 refresh_detail 重算运行状态行
    static unsigned long long seen_version = 0;
    const unsigned long long version = s.running_version_.load();
    if (seen_version != version) {
        seen_version = version;
        s.detail_index_ = -1;
    }
    refresh_detail(s, ctx);

    const TuiLibraryLayout layout = tui_library_layout(inner);
    const TuiRect& upper = layout.upper_;
    const TuiRect list_header{layout.list_.x, layout.list_.y - 1,
                              layout.list_.width, 1};
    const TuiRect detail_header{layout.detail_.x, layout.detail_.y - 1,
                                layout.detail_.width, 1};

    // 左列：模型列表（标题行 + 列表）
    if (layout.list_.width > 0 && layout.list_.height > 0) {
        draw_single_line(cvs, list_header.x, list_header.y, list_header.width,
                         "模型列表（" + std::to_string(s.models_.size()) + "）",
                         oc::accent);
        if (layout.list_.width > 2) {
            ui::terminal::list_view_config& config = s.list_.get_config();
            config.selected_fg = oc::bg;
            config.selected_bg = focused ? oc::accent : oc::dim;
            config.highlight_fg = oc::accent;
            config.hover_fg = oc::bg;
            config.hover_bg = oc::accent;
            s.list_.render(cvs, layout.list_);
        }
    }

    // 中间 1 列分隔条
    if (layout.list_.width > 0) {
        const int splitter_x = layout.list_.x + layout.list_.width;
        for (int y = upper.y; y < upper.y + upper.height; ++y) {
            cvs.draw_text(splitter_x, y, "│", oc::border, oc::bg);
        }
    }

    // 右列：Model Information 详情（对齐三张单模型设置图片：头部按钮 + Info/Load/Inference 标签）
    if (layout.detail_.width > 0 && layout.detail_.height > 0) {
        draw_single_line(cvs, detail_header.x, detail_header.y, detail_header.width,
                         "Model Information  (Enter 加载 · C 应用于对话)", oc::accent);
        int row = 0;
        const int detail_height = layout.detail_.height;
        if (detail_height > 0) {
            const int index = s.list_.get_highlight();
            std::string head = index >= 0 && index < static_cast<int>(s.models_.size())
                                   ? s.models_[static_cast<std::size_t>(index)].name
                                   : std::string("（无选中模型）");
            if (s.detail_tab_ == TuiModelDetailTab::info &&
                !s.detail_fields_.empty() &&
                s.detail_index_ == index) {
                // 参数文件已落盘时给 Customized 徽标（对齐单模型设置-模型信息.png）
                for (const auto& field : s.detail_fields_) {
                    if (field.first == "params.json" && field.second.rfind("已落盘", 0) == 0) {
                        head += "  [Customized]";
                        break;
                    }
                }
            }
            draw_single_line(cvs, layout.detail_.x, layout.detail_.y + row,
                             layout.detail_.width, head, oc::title);
            ++row;
        }
        if (detail_height > row) {
            std::string tabs = "  [Use in New Chat]   [<> Load Model]   ";
            const std::vector<std::string>& names = library_detail_tabs();
            for (std::size_t i = 0; i < names.size(); ++i) {
                tabs += (static_cast<int>(s.detail_tab_) == static_cast<int>(i) ? "[" : " ") +
                        names[i] +
                        (static_cast<int>(s.detail_tab_) == static_cast<int>(i) ? "]" : " ");
                if (i + 1 < names.size()) tabs += " | ";
            }
            draw_single_line(cvs, layout.detail_.x, layout.detail_.y + row,
                             layout.detail_.width, tabs, oc::accent);
            ++row;
        }
        const int body_height = std::max(0, detail_height - row);
        const int max_scroll = std::max(0, static_cast<int>(s.detail_fields_.size()) - body_height);
        s.detail_scroll_ = std::clamp(s.detail_scroll_, 0, max_scroll);
        for (int i = 0; i < body_height; ++i) {
            const int idx = s.detail_scroll_ + i;
            if (idx >= static_cast<int>(s.detail_fields_.size())) break;
            const auto& field = s.detail_fields_[static_cast<std::size_t>(idx)];
            const bool section = field.second.empty();
            draw_single_line(cvs, layout.detail_.x, layout.detail_.y + row + i,
                             layout.detail_.width,
                             section ? field.first : (field.first + ": " + field.second),
                             section ? oc::accent : oc::fg);
        }
    }

    // 状态行（页内最后一行）：回读状态并入（回读中与请求提示同显，终态由
    // 回读线程写入状态行覆盖请求提示；回读失败与详情栏「未加载」可区分）
    std::string status = get_status(s);
    if (status.empty()) {
        status = "Enter/双击 选择模型操作  C 应用于对话  R 重扫  U 刷新运行状态  ←→ 详情标签";
    }
    std::string running_status;
    bool running_fetching = false;
    {
        std::lock_guard<std::mutex> lock(s.running_mutex_);
        running_status = s.running_status_;
        running_fetching = s.running_fetching_.load();
    }
    status = library_status_line(status, running_status, running_fetching);
    const bool has_status = true;
    draw_single_line(cvs, inner.x, inner.y + inner.height - 1, inner.width, status,
                     has_status ? oc::title : oc::dim);
}

/// 模型库页鼠标：左列选中/双击弹出操作窗，右列标签切换与详情滚动
bool library_page_mouse(const ui::terminal::terminal_mouse_event& mouse,
                        const TuiContext& ctx, const TuiRect& bounds, bool focused) {
    if (!focused || bounds.is_empty()) return false;
    LibraryPageState& s = state();
    const TuiLibraryLayout layout = tui_library_layout(bounds);
    const bool press = (mouse.type == ui::terminal::terminal_mouse_event::kind::press ||
                        mouse.type == ui::terminal::terminal_mouse_event::kind::double_click);
    const bool move = (mouse.type == ui::terminal::terminal_mouse_event::kind::move);
    const bool wheel = (mouse.type == ui::terminal::terminal_mouse_event::kind::wheel);
    const int before = s.list_.get_highlight();

    if (!layout.list_.is_empty() && layout.list_.contains(mouse.x, mouse.y)) {
        if (press && mouse.button == 1) {
            s.list_.handle_mouse(mouse, layout.list_);
            s.detail_index_ = -1;
            s.detail_scroll_ = 0;
            // 双击不再直接加载：弹三选一操作窗（加载 / 应用于对话 / 返回）
            const bool dbl =
                s.double_click_.observe(mouse.x, mouse.y,
                                        std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::steady_clock::now().time_since_epoch())
                                            .count()) ||
                mouse.type == ui::terminal::terminal_mouse_event::kind::double_click;
            if (dbl) {
                const int index = s.list_.get_highlight();
                if (index >= 0 && index < static_cast<int>(s.models_.size())) {
                    tui_model_action_open(s.models_[static_cast<std::size_t>(index)].name);
                }
            }
            return true;
        }
        if (move || wheel) {
            s.list_.handle_mouse(mouse, layout.list_);
            if (s.list_.get_highlight() != before) {
                s.detail_index_ = -1;
                s.detail_scroll_ = 0;
            }
            return true;
        }
    }
    if (!layout.detail_.is_empty() && layout.detail_.contains(mouse.x, mouse.y)) {
        s.double_click_.reset();
        if (wheel) {
            const int body = std::max(0, layout.detail_.height - 2);
            const int max_scroll =
                std::max(0, static_cast<int>(s.detail_fields_.size()) - body);
            s.detail_scroll_ = std::clamp(
                s.detail_scroll_ + (mouse.wheel_delta >= 0 ? -3 : 3), 0, max_scroll);
        } else if (press && mouse.button == 1 && layout.detail_.height >= 2) {
            // 点击第二行标签区切换 Info / Load / Inference
            if (mouse.y == layout.detail_.y + 1) {
                const std::string tabs = "  [Use in New Chat]   [<> Load Model]   ";
                const int base_x = layout.detail_.x + static_cast<int>(
                    ui::terminal::text_utils::string_width(tabs));
                const int rel = mouse.x - base_x;
                if (rel >= 0 && rel < 34) {
                    s.detail_tab_ = TuiModelDetailTab::info;
                } else if (rel >= 34 && rel < 52) {
                    s.detail_tab_ = TuiModelDetailTab::load;
                } else if (rel >= 52) {
                    s.detail_tab_ = TuiModelDetailTab::inference;
                }
                s.detail_index_ = -1;
                s.detail_scroll_ = 0;
            }
        }
        return press || move || wheel;
    }
    if (!layout.upper_.is_empty() && layout.upper_.contains(mouse.x, mouse.y)) {
        return press || move || wheel;
    }
    return false;
}

/// 模型库页按键接缝
bool library_page_key(int key, const TuiContext& ctx, const TuiRect& bounds, bool focused) {
    (void)bounds;
    LibraryPageState& s = state();
    if (!focused) {
        return false;
    }
    if (key == 9) {  // Tab 交全局（导航 <-> 页内容）
        return false;
    }
    // 全局键交还外壳：Ctrl+C 退出、Ctrl 语义键切页、Ctrl+D 下载覆盖层
    if (is_global_pass_key(key)) {
        return false;
    }
    if (key == kEscapeKey || key == kTabKey) {
        return false;  // Esc / Tab 交全局（本页无页内焦点分区）
    }
    if (key >= '1' && key <= '5') {
        return false;  // 数字键切页交全局
    }
    if (key == kKeyUp || key == kKeyDown || key == kKeyHome || key == kKeyEnd ||
        key == kKeyPageUp || key == kKeyPageDown) {
        s.list_.handle_key(key);
        s.detail_index_ = -1;  // 选中变化，下帧重算详情
        s.detail_scroll_ = 0;
        return true;
    }
    // 左右方向键切单模型详情标签（Info / Load / Inference）
    if (key == kKeyLeft || key == kKeyRight) {
        const int step = (key == kKeyRight) ? 1 : -1;
        int tab = static_cast<int>(s.detail_tab_) + step;
        const int count = static_cast<int>(library_detail_tabs().size());
        if (tab < 0) tab = count - 1;
        if (tab >= count) tab = 0;
        s.detail_tab_ = static_cast<TuiModelDetailTab>(tab);
        s.detail_index_ = -1;
        s.detail_scroll_ = 0;
        return true;
    }
    if (is_enter_key(key) || key == 'l' || key == 'L' || key == 'c' || key == 'C') {
        const int index = s.list_.get_highlight();
        if (index < 0 || index >= static_cast<int>(s.models_.size())) {
            set_status(s, "无选中模型");
            return true;
        }
        // 加载统一经三选一弹窗（选项1 加载 / 选项2 应用于对话 / 选项3 返回）
        tui_model_action_open(s.models_[static_cast<std::size_t>(index)].name);
        return true;
    }
    if (key == 'r' || key == 'R') {
        rescan_models(s, ctx);
        return true;
    }
    if (key == 'u' || key == 'U') {
        set_status(s, kReadbackRequestHint);  // 请求提示先落，回读完成结果随后覆盖
        start_running_refresh(ctx);
        return true;
    }
    return false;
}

/// 模型库页自注册（静态初始化期完成，主循环零改动）
struct LibraryPageRegistrar {
    LibraryPageRegistrar() {
        TuiPageDef def = tui_default_page_def(TuiPageId::library);
        def.draw_ = draw_library_page;
        def.on_key_ = library_page_key;
        def.on_mouse_ = library_page_mouse;
        def.focusable_ = true;
        tui_register_page(def);
    }
} g_library_page_registrar;

} // namespace

TuiLibraryLayout tui_library_layout(const TuiRect& inner) {
    TuiLibraryLayout layout;
    if (inner.is_empty()) return layout;
    layout.upper_ = TuiRect{inner.x, inner.y, inner.width,
                            std::max(0, inner.height - 1)};
    const ui::terminal::SplitBounds split =
        ui::terminal::split_bounds(layout.upper_, 0.4f,
                                   ui::terminal::split_axis::left_right);
    if (split.first_.height > 1) {
        layout.list_ = TuiRect{split.first_.x, split.first_.y + 1,
                               split.first_.width, split.first_.height - 1};
    }
    if (split.second_.height > 1) {
        layout.detail_ = TuiRect{split.second_.x, split.second_.y + 1,
                                 split.second_.width, split.second_.height - 1};
    }
    return layout;
}

std::vector<InstalledModel> library_scan_rows(const std::string& models_dir_utf8) {
    std::vector<InstalledModel> models;
    scan_installed_models(models_dir_utf8, models);
    return models;
}

const std::vector<std::string>& library_detail_tabs() {
    static const std::vector<std::string> tabs = {"Info", "Load", "Inference"};
    return tabs;
}

std::vector<std::pair<std::string, std::string>> library_load_tab_fields(
    const std::map<std::string, std::string>& params) {
    std::vector<std::pair<std::string, std::string>> fields;
    auto get = [&params](const std::string& key) -> std::string {
        const auto it = params.find(key);
        return it != params.end() ? it->second : std::string("-");
    };
    auto on_off = [&get](const std::string& key) -> std::string {
        return get(key) == "1" ? "ON" : "OFF";
    };
    fields.emplace_back("Context and Offload", "");
    fields.emplace_back("Context Length", get("context_length"));
    fields.emplace_back("GPU 卸载层数", get("gpu_layers"));
    fields.emplace_back("将 KV 缓存卸载到 GPU 内存", on_off("offload_kv_to_gpu"));
    fields.emplace_back("KV 缓存类型", get("kv_cache_type"));
    fields.emplace_back("Advanced", "");
    fields.emplace_back("CPU 线程池大小", get("thread_count"));
    fields.emplace_back("评估批处理大小", get("n_batch"));
    fields.emplace_back("Physical Batch Size", "512（只读，未接入）");
    fields.emplace_back("Max Concurrent Pre...", "1（只读，未接入）");
    fields.emplace_back("Unified KV Cache", "ON（只读，未接入）");
    fields.emplace_back("Context Checkpoints", "32（只读，未接入）");
    fields.emplace_back("Reasoning Budget Message", "（未接入）");
    fields.emplace_back("RoPE 频率基", "自动");
    fields.emplace_back("RoPE 频率比例", "自动");
    fields.emplace_back("保持模型在内存中", on_off("mlock"));
    fields.emplace_back("尝试 mmap()", "ON（只读，未接入）");
    fields.emplace_back("种子", "随机种子");
    fields.emplace_back("Speculative Decoding", "Off");
    return fields;
}

std::vector<std::pair<std::string, std::string>> library_inference_tab_fields() {
    std::vector<std::pair<std::string, std::string>> fields;
    fields.emplace_back("系统提示", "");
    fields.emplace_back("系统提示内容", "（由后端默认提供，未接入编辑）");
    fields.emplace_back("Reasoning", "（由后端默认提供）");
    fields.emplace_back("设置", "（只读）");
    fields.emplace_back("Reasoning Parsing", "（只读）");
    fields.emplace_back("采样", "");
    fields.emplace_back("Top K 采样", "40（只读，未接入）");
    fields.emplace_back("重复惩罚", "1.1（只读，未接入）");
    fields.emplace_back("存在惩罚", "OFF（只读，未接入）");
    return fields;
}

void library_load_model(const TuiContext& ctx, const std::string& model) {
    start_model_load(ctx, model);
}

/// 单模型量化标签（gguf 文件名中的 Q*/IQ* 标签）
std::string library_quant_from_file(const std::string& file_name) {
    static const std::vector<std::string> known = {
        "IQ4_XS", "IQ4_NL", "IQ3_M", "IQ3_S", "IQ2_M", "IQ2_S", "IQ2_XS", "IQ1_M",
        "Q8_0", "Q6_K", "Q5_K_M", "Q5_K_S", "Q4_K_M", "Q4_K_S", "Q4_0", "Q4_1",
        "Q3_K_M", "Q3_K_S", "Q2_K", "F16", "F32", "BF16"};
    for (const std::string& tag : known) {
        std::string needle = "-" + tag + ".";
        if (file_name.find(needle) != std::string::npos ||
            file_name.find("_" + tag + ".") != std::string::npos) {
            return tag;
        }
    }
    return "-";
}

/// 单模型 Disk 大小（取 gguf 文件字节数，缺失时 "-"）
std::string library_size_on_disk(const InstalledModel& model, const std::string& gguf) {
    if (model.dir_utf8.empty() || gguf.empty()) return "-";
    std::error_code ec;
    const std::filesystem::path p =
        path_from_utf8(model.dir_utf8) / path_from_utf8(gguf);
    const auto bytes = std::filesystem::file_size(p, ec);
    if (ec) return "-";
    const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 1.0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f GB", gb);
        return buf;
    }
    return std::to_string(bytes) + " B";
}

std::vector<std::pair<std::string, std::string>> library_detail_fields(
    const InstalledModel& model, const ModelFixedParams& fixed, bool params_file_exists,
    const std::string& running_state) {
    std::vector<std::pair<std::string, std::string>> fields;
    // 对齐单模型设置-模型信息.png 的 Model Information 字段
    fields.emplace_back("Model", model.name.empty() ? std::string("-") : model.name);
    fields.emplace_back("File", fixed.gguf.empty() ? std::string("-") : fixed.gguf);
    fields.emplace_back("Format", fixed.gguf.empty() ? std::string("-") : "GGUF");
    fields.emplace_back("Quantization", library_quant_from_file(fixed.gguf));
    fields.emplace_back("Arch", "-（gguf 元数据未导出）");
    std::string capabilities;
    const std::string lower_name = [&] {
        std::string s = model.name;
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }();
    if (lower_name.find("vision") != std::string::npos ||
        lower_name.find("-vl") != std::string::npos ||
        lower_name.find("vl-") != std::string::npos) {
        capabilities = "Vision";
    }
    if (!capabilities.empty() &&
        (lower_name.find("reasoning") != std::string::npos ||
         lower_name.find("-r1") != std::string::npos ||
         lower_name.find("think") != std::string::npos)) {
        capabilities += ", ";
    }
    if (lower_name.find("reasoning") != std::string::npos ||
        lower_name.find("-r1") != std::string::npos ||
        lower_name.find("think") != std::string::npos) {
        capabilities += "Reasoning";
    }
    fields.emplace_back("Capabilities", capabilities.empty() ? std::string("-") : capabilities);
    fields.emplace_back("Domain", fixed.max_context_length > 0
                                     ? (std::to_string(fixed.max_context_length / 1024) + "k")
                                     : std::string("-"));
    fields.emplace_back("Size on disk", library_size_on_disk(model, fixed.gguf));
    fields.emplace_back("模型", model.name.empty() ? std::string("-") : model.name);
    fields.emplace_back("形态", model.two_level ? "两层（发布者/模型）" : "单层（目录名）");
    fields.emplace_back("目录", model.dir_utf8.empty() ? std::string("-") : model.dir_utf8);
    fields.emplace_back("权重 gguf", fixed.gguf.empty() ? std::string("-") : fixed.gguf);
    fields.emplace_back("ctx 训练上限",
                        fixed.max_context_length > 0
                            ? std::to_string(fixed.max_context_length)
                            : std::string("-（校验跳过）"));
    fields.emplace_back("模型总层数",
                        fixed.total_layers > 0 ? std::to_string(fixed.total_layers)
                                               : std::string("-（校验跳过）"));
    std::string source = fixed.source.empty() ? std::string("-") : fixed.source;
    if (!fixed.note.empty()) {
        source += "（" + fixed.note + "）";
    }
    fields.emplace_back("固定内参来源", source);
    fields.emplace_back("params.json",
                        params_file_exists ? "已落盘" : "未落盘（显示内置默认）");
    fields.emplace_back("运行状态",
                        running_state.empty() ? std::string("未加载") : running_state);
    return fields;
}

std::string library_sse_error_text(const std::string& payload) {
    if (payload.empty() || payload == "[DONE]") {
        return std::string();
    }
    try {
        const parser::json::json_value node = parser::json::json_value::parse(payload);
        if (node.is_string()) {
            return node.as_string();  // 后端错误载荷常以 JSON 字符串给出
        }
        if (node.is_object()) {
            const parser::json::json_value& error = node["error"];
            if (!error.is_null()) {
                return error.is_string() ? error.as_string() : error.serialize();
            }
            return std::string();  // 带 choices / usage 等正常对象
        }
        if (node.is_null()) {
            return std::string();  // 解析失败（parse 失败返回 null）按裸文本算错误
        }
        return std::string();  // 数组 / 数值 / 无害载荷
    } catch (...) {
        // 解析异常按裸文本处理（与 classify_sse_payload 口径一致）
        return payload;
    }
}

std::string library_running_state(const std::vector<live_model_view>& running,
                                   const std::string& model) {
    for (const live_model_view& view : running) {
        if (view.model == model) {
            std::string state_text = view.state.empty() ? std::string("running") : view.state;
            if (view.port > 0) {
                state_text += " :" + std::to_string(view.port);
            }
            return state_text;
        }
    }
    return std::string();
}

std::string library_status_line(const std::string& base_status,
                                 const std::string& running_status, bool fetching) {
    if (running_status.empty() || running_status == kRunningStatusIdle) {
        return base_status;  // 回读未开始：基础提示原样展示
    }
    if (fetching) {
        // 回读进行中：并入 回读中...（请求提示在场时两者同显）
        return base_status.empty()
                   ? std::string(running_status)
                   : base_status + "  |  " + running_status;
    }
    // 终态：覆盖请求提示与空提示；更晚写入的动作提示（扫描 / 加载）保留
    if (base_status.empty() || base_status == kReadbackRequestHint) {
        return running_status;
    }
    return base_status;
}

std::string library_running_display(const std::string& running_status,
                                     const std::vector<live_model_view>& running,
                                     const std::string& model) {
    if (running_status.rfind("回读失败", 0) == 0) {
        return running_status;  // 回读失败不回落 未加载，与真实未加载可区分
    }
    return library_running_state(running, model);
}

} // namespace lingshu
