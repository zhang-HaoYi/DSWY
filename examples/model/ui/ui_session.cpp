// examples/model/ui/ui_session.cpp
// 终端会话桥实现：日志承接层的安装/收口与菜单、输入框包装（C4 承接作用域）。
//
// 作用域边界（与 ui_session.h 头注一致）：
// - 全屏 TUI 模式（raw 可用）：会话开始安装承接层；每次菜单 run、输入框、
//   训练日志窗开启 fd 级承接（begin_capture/end_capture），期间 LOG、库侧
//   printf/fprintf 一律进日志环，不直写终端；收口时环内日志补写控制台。
// - fallback 文本菜单（管道 stdin，raw 不可用）：不安装承接层，全部直出。

#include "ui/ui_session.h"

#include "log_sink.h"

#include "UI/Terminal/control/text_input.h"
#include "UI/Terminal/terminal_ui.h"

namespace app {

bool ui_session_begin() {
    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    // 探测 raw 模式：只探测不驻留（enable/disable 配对），菜单与输入框进入时
    // 会自行再次 enable（raw_depth_ 嵌套计数由控件内部管理）
    const bool raw_ok = ui_man.enable_raw_mode();
    if (raw_ok) ui_man.disable_raw_mode();

    if (raw_ok) {
        // 全屏 TUI 模式：安装日志承接层（保活句柄接管 PEB + stdout 无缓冲）
        log_sink::instance().install();
    }
    return raw_ok;
}

void ui_session_end() {
    // 兜底收口：仍在承接则先结束，恢复 fd 与输出通道
    log_sink::instance().uninstall();
}

ui::menu_result run_menu(ui::interactive_menu& menu) {
    auto& sink = log_sink::instance();
    if (!sink.installed()) {
        // fallback 文本菜单：无承接层，直出（argv 管道冒烟路径）
        return menu.run();
    }
    sink.begin_capture();
    ui::menu_result result = menu.run();
    sink.end_capture();
    return result;
}

std::string input_text(const std::string& prompt,
                       const std::string& default_value,
                       size_t max_length) {
    auto& sink = log_sink::instance();
    if (!sink.installed()) {
        return ui::terminal::input_text(prompt, default_value, max_length);
    }
    sink.begin_capture();
    std::string result = ui::terminal::input_text(prompt, default_value, max_length);
    sink.end_capture();
    return result;
}

void ui_wait_key() {
    auto& ui_man = ui::terminal::terminal_ui_manager::instance();
    if (!ui_man.enable_raw_mode()) {
        // fallback（管道 stdin）：不等待，也不消费后续菜单输入
        return;
    }
    ui_man.initialize({});
    (void)ui_man.read_key();  // 阻塞读一次按键（日志窗末行已提示）
    ui_man.disable_raw_mode();
    ui_man.show_cursor();
}

}  // namespace app
