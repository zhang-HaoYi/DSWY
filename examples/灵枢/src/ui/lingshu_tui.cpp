/**
 * @file lingshu_tui.cpp
 * @brief 灵枢终端 TUI 主循环实现（T3 骨架 + T4 五页框架）
 *
 * 事件循环用 terminal_ui_manager::poll_event_nowait 统一轮询按键与鼠标，
 * 鼠标经 tui_handle_mouse 命中测试分派（T9），每帧限量消费避免移动事件积压；
 * 进入原始模式时同步开 VT 鼠标跟踪、退出时恢复（TuiSessionGuard 配对）。
 * 终端恢复由 TuiSessionGuard 析构兜底（正常返回、异常展开都生效）。
 * 退出键：Ctrl+C 恒退出；Esc 退出语义由 tui_route_key 决定（焦点在导航时
 * 退出、焦点在页时先清焦点回导航），T3 的 Esc 直退口径在初始焦点 = 导航下
 * 保持不变。帧间隔 33ms，空闲不占满 CPU。
 *
 * T4 起画面与键位走五页框架（lingshu_tui_pages）：tui_setup_pages 在进循环前
 * 复位外壳，每帧 tui_draw_frame 画整屏，按键经 tui_handle_key 路由；
 * tui_set_page_draw 注册的整帧覆盖器仍是 T3 兼容逃生舱，注册后回到 T3 行为。
 *
 * 约束 C10：只用控制台 VT 输出与原始输入，不引入任何窗口 / 显示服务器依赖。
 */

#include "ui/lingshu_tui.h"
#include "ui/lingshu_tui_pages.h"

#include <chrono>
#include <iostream>
#include <thread>

#include "UI/Terminal/primitives.h"
#include "UI/Terminal/terminal_ui.h"
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"
#include "ui/tui_page_chat.h"
#include "ui/tui_page_library.h"

namespace lingshu {
namespace {

namespace oc = ui::terminal::colors::opencode;

/// 页面绘制注册点（T4 扩展点）；空函数时走 T3 骨架占位画面
TuiPageDraw g_page_draw;

/// 帧间隔（毫秒）：约 30fps，兼顾按键响应与空闲占用
constexpr int kFrameIntervalMs = 33;

/// 单帧最多消费的输入事件数：鼠标移动事件成串到达，限量消费防止
/// 积压把点击与按键拖到几帧之后，也避免事件流独占整帧
constexpr int kMaxEventsPerFrame = 32;

/// Esc 键码（ASCII ESC）
constexpr int kEscapeKey = 27;

/// 原始模式下 Ctrl+C 的控制字节
constexpr int kCtrlCByte = 3;

/**
 * @brief 终端会话 RAII：构造启用原始模式，析构恢复模式 / 颜色 / 光标
 *
 * 析构在正常返回与栈展开两条路径上都会执行，保证 raw 模式不残留（残留会让
 * 后续 shell 回显丢失）。clear_screen 只在成功进入 raw 模式时做，否则会把
 * 失败提示一并清掉。
 */
class TuiSessionGuard {
public:
    TuiSessionGuard() {
        ui::terminal::terminal_ui_manager& ui = ui::terminal::terminal_ui_manager::instance();
        ui.initialize({});
        raw_ok_ = ui.enable_raw_mode();
        if (raw_ok_) {
            // 进入原始模式即开 VT 鼠标跟踪（SGR 1006 优先，兼容 1000/1002 组合）
            ui.enable_mouse_tracking();
        }
    }

    ~TuiSessionGuard() {
        ui::terminal::terminal_ui_manager& ui = ui::terminal::terminal_ui_manager::instance();
        if (raw_ok_) {
            ui.clear_screen();
            ui.disable_mouse_tracking();  // 退出前恢复鼠标跟踪，与开启配对
        }
        ui.disable_raw_mode();
        ui.shutdown();      // 复位颜色、显示光标并清 initialized_
        ui.show_cursor();
        std::cout << std::flush;
    }

    TuiSessionGuard(const TuiSessionGuard&) = delete;
    TuiSessionGuard& operator=(const TuiSessionGuard&) = delete;

    /// 是否成功进入原始模式（false = 管道/重定向等非交互场景）
    [[nodiscard]] bool raw_ok() const { return raw_ok_; }

private:
    bool raw_ok_ = false;
};

/// T3 骨架帧：外框标题 + 状态条 + 居中占位提示 + 底部键位提示
void draw_skeleton_frame(ui::terminal::canvas& cvs, const TuiContext& ctx,
                         int width, int height) {
    if (width < 4 || height < 4) {
        return;  // 过小终端：外框都画不下，等 resize
    }

    cvs.clear(oc::bg);
    ui::terminal::primitives::draw_titled_border(
        cvs, ui::terminal::rect{0, 0, width, height}, "灵枢 TUI（T3 骨架）",
        ui::terminal::border_style::single, oc::border, oc::bg, oc::accent, oc::bg);

    // 状态条（边框内第一行）：后端端口与 exe 目录
    const std::string status = "后端 127.0.0.1:" + std::to_string(ctx.port_) +
                               "   exe " + ctx.exe_dir_;
    ui::terminal::primitives::draw_aligned_text(
        cvs, ui::terminal::rect{2, 1, width - 4, 1}, status,
        ui::terminal::horizontal_align::left, ui::terminal::vertical_align::top,
        oc::dim, oc::bg);

    // 居中占位提示（T4 接管后由注册的页面绘制器替换）
    ui::terminal::primitives::draw_aligned_text(
        cvs, ui::terminal::rect{2, 2, width - 4, height - 4},
        "TUI 骨架就绪（后续任务填充页面）",
        ui::terminal::horizontal_align::center, ui::terminal::vertical_align::center,
        oc::accent, oc::bg, ui::terminal::cell_flags::bold);

    // 底部键位提示（边框内最后一行）
    ui::terminal::primitives::draw_aligned_text(
        cvs, ui::terminal::rect{2, height - 2, width - 4, 1},
        "Esc 退出    Ctrl+C 退出",
        ui::terminal::horizontal_align::center, ui::terminal::vertical_align::top,
        oc::fg, oc::bg);
}

/**
 * @brief 下载覆盖层轮询（T5：打开期间按 10s 节流 GET /api/task，关闭即停）
 *
 * 只在覆盖层打开且距上次轮询超过 kTuiOverlayPollMs 时发一次请求：
 * 读 exe 旁 lingshu.ctl 取 Bearer 令牌（task.md 第 4 章），成功刷新快照，
 * 失败只改状态行不崩帧；轮询时间戳无论成败都先落，避免失败风暴。
 */
void poll_download_overlay(const TuiContext& ctx) {
    TuiOverlayState& state = tui_overlay_state();
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    if (!tui_overlay_should_poll(state.open_, now, state.last_poll_ms_)) {
        return;
    }
    state.last_poll_ms_ = now;

    CtlInfo ctl;
    std::string ctl_error;
    if (!ctl_usable(ctx.exe_dir_, ctx.port_, ctl, ctl_error)) {
        state.status_ = "lingshu.ctl 不可用：" + ctl_error;
        return;
    }
    task_reply reply;
    int http_status = 0;
    std::string error;
    if (!forward_task(ctx.port_, ctl.token, reply, http_status, error)) {
        state.status_ = "后端不可达：" + error;
        return;
    }
    if (!reply.valid || reply.code != 0) {
        state.status_ = "任务查询失败（HTTP " + std::to_string(http_status) + "）：" +
                        (reply.error.empty() ? error : reply.error);
        return;
    }
    state.reply_ = reply;
    state.status_ = reply.generated_at.empty()
                         ? std::string("已刷新")
                         : ("已刷新 " + reply.generated_at);
}

} // namespace

void tui_set_page_draw(TuiPageDraw draw) {
    g_page_draw = std::move(draw);
}

int lingshu_tui_run(const std::string& exe_dir, std::uint16_t port) {
    TuiContext ctx;
    ctx.exe_dir_ = exe_dir;
    ctx.port_ = port;

    TuiSessionGuard guard;
    if (!guard.raw_ok()) {
        // 管道 / 重定向：拿不到原始输入，进不了事件循环（不挂死、不半初始化）
        std::cout << "TUI 需要交互式控制台（当前 stdin 不是终端），已退出" << std::endl;
        return 0;
    }

    tui_setup_pages();  // T4：装入五页注册表并复位外壳（导航 / 当前页 / 焦点）

    ui::terminal::terminal_ui_manager& ui = ui::terminal::terminal_ui_manager::instance();
    int term_w = ui.get_terminal_width();
    int term_h = ui.get_terminal_height();
    ui::terminal::canvas cvs(term_w, term_h, oc::bg);

    /// 模型库双击弹窗的确认动作（选项1 加载 / 选项2 加载并跳转对话 / 选项3 返回）
    auto apply_model_action = [](TuiModelActionChoice choice, const std::string& model,
                                 const TuiContext& context) {
        if (choice == TuiModelActionChoice::load ||
            choice == TuiModelActionChoice::apply_to_chat) {
            library_load_model(context, model);
        }
        if (choice == TuiModelActionChoice::apply_to_chat) {
            tui_chat_select_model(model);
            tui_switch_page(TuiPageId::chat);
        }
    };

    bool running = true;
    while (running) {
        if (ui.check_terminal_resize() ||
            term_w != ui.get_terminal_width() || term_h != ui.get_terminal_height()) {
            term_w = ui.get_terminal_width();
            term_h = ui.get_terminal_height();
            cvs = ui::terminal::canvas(term_w, term_h, oc::bg);
            ui.clear_screen();  // 尺寸变化后重建画布，避免残影
        }

        if (g_page_draw) {
            g_page_draw(cvs, ctx, term_w, term_h);  // T3 兼容：整帧覆盖器
        } else {
            tui_draw_frame(cvs, ctx, term_w, term_h);  // T4：五页整屏框架
            // 下载覆盖层：打开期间 10s 节流轮询并叠画居中面板（关闭即停）
            poll_download_overlay(ctx);
            tui_overlay_draw(cvs, term_w, term_h);
            tui_model_action_draw(cvs, term_w, term_h);
        }
        cvs.render();

        // 每帧限量消费输入事件：按键与鼠标统一走 poll_event_nowait，
        // 消费到队列空或达到上限为止
        for (int i = 0; i < kMaxEventsPerFrame && running; ++i) {
            const ui::terminal::input_event ev = ui.poll_event_nowait();
            if (ev.type == ui::terminal::input_event::kind::none) {
                break;
            }
            if (ev.type == ui::terminal::input_event::kind::key) {
                const bool is_ctrl_c =
                    ev.key == kCtrlCByte ||
                    ev.key == ui::terminal::terminal_ui_manager::ctrl_key('C');
                if (g_page_draw) {
                    // 覆盖器模式回到 T3 键位：Esc / Ctrl+C 直接退出
                    if (ev.key == kEscapeKey || is_ctrl_c) {
                        running = false;
                    }
                } else if (tui_model_action_popup().open_ &&
                           tui_model_action_handle_key(ev.key) == TuiKeyResult::consumed) {
                    const std::string model = tui_model_action_popup().model_;
                    apply_model_action(tui_model_action_take_confirm(), model, ctx);
                } else if (!is_ctrl_c &&
                           tui_overlay_handle_key(ev.key) == TuiKeyResult::consumed) {
                    // 下载覆盖层打开期间独占按键（开合与滚动）；Ctrl+C 恒退出
                } else if (tui_handle_key(ev.key) == TuiKeyResult::quit) {
                    running = false;
                }
            } else if (!g_page_draw) {
                // 鼠标走命中测试分派；整帧覆盖器（T3 逃生舱）只认键，不接鼠标。
                // 覆盖层打开期间鼠标不透传（关闭前不改页状态）。
                // 返回值只有 consumed / ignored，退出仍归 Ctrl+C / Esc
                if (tui_model_action_popup().open_) {
                    const std::string model = tui_model_action_popup().model_;
                    const bool consumed =
                        tui_model_action_handle_mouse(ev.mouse, term_w, term_h);
                    if (consumed) {
                        apply_model_action(tui_model_action_take_confirm(), model, ctx);
                    }
                } else if (!tui_overlay_state().open_) {
                    tui_handle_mouse(ev.mouse);
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(kFrameIntervalMs));
    }

    return 0;  // guard 析构在此之后恢复终端
}

} // namespace lingshu
