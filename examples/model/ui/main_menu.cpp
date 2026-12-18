// examples/model/ui/main_menu.cpp
// 顶层主菜单（1 训练 / 2 推理 / 命令行 / 0 退出）与 TUI 会话循环。
// 命令行入口：输入框取一行命令经 cli/command_parser 的 ui 通道执行（与 argv
// 通道同一套解析器），执行后回菜单，输出与报错由日志窗承接。

#include "ui/main_menu.h"

#include "app_config.h"
#include "cli/command_parser.h"
#include "ui/run_menu.h"
#include "ui/train_menu.h"
#include "ui/ui_session.h"

#include <sstream>
#include <string>
#include <vector>

#include "message/print.hpp"
#include "UI/Terminal/control/interactive_menu.h"

namespace app {

namespace {

/// 主菜单「命令行」项：输入框取一行命令，按空白拆成 argv 走同一套解析器，
/// 以 ui 通道执行（C4：提示与报错经 LOG 进 UI 日志窗，不破坏画布），执行后回菜单。
void command_line_entry() {
    const std::string line = input_text(
        "输入命令 (--help / --train / --run / --list-models / --list-datasets / --config):",
        "", 512);
    if (line.empty()) return;

    std::vector<std::string> tokens;
    std::istringstream iss(line);
    std::string token;
    while (iss >> token) tokens.push_back(token);
    if (tokens.empty()) return;

    // argv[0] = 程序名，其余为参数（与 argv 一次性通道共用 run_command 单源）
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>("model"));
    for (auto& t : tokens) argv.push_back(t.data());

    const int code = run_command(static_cast<int>(argv.size()), argv.data(),
                                 CommandChannel::ui);
    LOG_INFO("命令执行完毕（退出码 {}），返回主菜单", code);
}

}  // namespace

int run_tui_session() {
    // 会话开始：探测 raw 模式并安装日志承接层（管道场景为 fallback 文本菜单）
    ui_session_begin();

    TrainAppConfig train_cfg;
    RunAppConfig run_cfg;

    while (true) {
        ui::interactive_menu menu;
        menu.set_title("model 训练与推理工具");
        menu.set_subtitle("选择操作");

        menu.add_item(ui::menu_item(1, "训练", "进入 YOLOv8 训练工具（18 项配置菜单）"));
        menu.add_item(ui::menu_item(2, "推理", "进入实时推理工具（11 项配置菜单 + V1/V2/V3 引擎）"));
        menu.add_item(ui::menu_item(3, "命令行",
            "执行一次性命令（--help / --train / --run / --list-models / --list-datasets / --config）"));
        menu.add_item(ui::menu_item(0, "退出", "结束程序"));

        auto result = run_menu(menu);
        if (result.action != ui::menu_action::selected) break;

        switch (result.selected_id) {
            case 1: run_train_menu(train_cfg); break;
            case 2: run_run_menu(run_cfg); break;
            case 3: command_line_entry(); break;
            case 0: break;
        }
        if (result.selected_id == 0) break;
    }

    ui_session_end();
    return 0;
}

}  // namespace app
