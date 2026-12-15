// examples/model/ui/log_screen.cpp
// 全屏日志窗实现（模式对齐 examples/ai_cli 的 frontend_view_backend_logs）：
// 主线程渲染 terminal_panel + terminal_console_output，任务在工作线程执行，
// 日志经 log_sink 环形缓冲增量 append 到日志窗，画布不被直写文本撕裂（C4）。

#include "ui/log_screen.h"

#include "log_sink.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "UI/Terminal/canvas.h"
#include "UI/Terminal/control/console_output.h"
#include "UI/Terminal/control/widget.h"
#include "UI/Terminal/terminal_ui.h"

namespace app {

void run_with_log_screen(const std::string& title, const std::function<void()>& job) {
    auto& sink = log_sink::instance();
    const bool capture = sink.installed();
    if (capture) sink.begin_capture();

    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    const bool raw_ok = ui_man.enable_raw_mode();

    if (!raw_ok) {
        // 管道/非 raw 场景：不渲染画布，任务文本直出（与承接层设计边界一致）
        job();
        if (capture) sink.end_capture();
        return;
    }

    ui_man.initialize({});

    // 任务在工作线程执行，主线程渲染日志直到任务结束
    std::atomic<bool> done{false};
    std::thread worker([&]() {
        try {
            job();
        } catch (...) {
            // 任务异常不终止渲染循环；失败日志已由任务自身写入日志窗
        }
        done.store(true);
    });

    const auto theme_bg = ui::terminal::terminal_theme_manager::instance().palette().bg;
    int term_w = ui_man.get_terminal_width();
    int term_h = ui_man.get_terminal_height();
    ui::terminal::canvas cvs(term_w, term_h, theme_bg);

    ui::terminal::terminal_panel panel;
    panel.set_title(title);
    auto log_cv = std::make_shared<ui::terminal::terminal_console_output>();
    log_cv->set_max_lines(1000);
    log_cv->set_auto_scroll(true);
    log_cv->set_show_line_numbers(false);
    panel.add_child(log_cv);

    auto frame_start = std::chrono::steady_clock::now();
    while (!done.load()) {
        // 终端尺寸变化检测：变化则重建画布并清屏
        if (ui_man.check_terminal_resize() ||
            term_w != ui_man.get_terminal_width() || term_h != ui_man.get_terminal_height()) {
            term_w = ui_man.get_terminal_width();
            term_h = ui_man.get_terminal_height();
            cvs = ui::terminal::canvas(term_w, term_h, theme_bg);
            ui_man.clear_screen();
        }

        auto frame_end = std::chrono::steady_clock::now();
        int delta_ms = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                            frame_end - frame_start).count());
        frame_start = frame_end;

        panel.set_bounds({0, 0, term_w, term_h});
        auto content = panel.content_rect();
        log_cv->set_bounds({content.x + 1, content.y + 1,
                            content.width - 2, content.height - 2});

        // 增量追加：承接层环形缓冲按行取走，追加到日志窗
        for (auto& line : sink.drain_lines()) {
            log_cv->append(line);
        }

        panel.update(delta_ms);
        cvs.clear(panel.palette().bg);
        panel.render(cvs);
        cvs.render_at(0, 0);

        // 任务不可中断：期间按键不响应回车/Esc；滚轮翻看日志
        auto ev = ui_man.poll_event_nowait();
        if (ev.type == ui::terminal::input_event::kind::mouse) {
            const auto& me = ev.mouse;
            if (me.type == ui::terminal::terminal_mouse_event::kind::wheel) {
                if (me.wheel_delta > 0) log_cv->scroll_up();
                else                    log_cv->scroll_down();
            } else if (me.type == ui::terminal::terminal_mouse_event::kind::press ||
                       me.type == ui::terminal::terminal_mouse_event::kind::move) {
                log_cv->handle_mouse(me.x, me.y, true);
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }

    worker.join();

    // 收尾：等泵线程把管道尾部日志灌入环，补进日志窗渲染最后一帧
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    for (auto& line : sink.drain_lines()) {
        log_cv->append(line);
    }
    panel.update(0);
    cvs.clear(panel.palette().bg);
    panel.render(cvs);
    cvs.render_at(0, 0);

    if (capture) sink.end_capture();
    ui_man.disable_raw_mode();
    ui_man.show_cursor();
}

}  // namespace app
