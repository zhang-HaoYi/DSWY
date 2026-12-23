/**
 * @file role_tui.cpp
 * @brief 终端 TUI 角色实现（--TUI/--tui，T3）
 *
 * 就绪链与 run_launcher 完全同口径（复用 frontend_protocol 的探活/拉起/就绪轮询
 * 与 launcher_resolve_port 端口三档），差别只在就绪后的去向：进入 TUI 主循环，
 * 而不是打印地址退出。退出路径只用 std::cout（约束 C2），不经 MES。
 *
 * 约束 C1：TUI 源与本文件都不被 LINGSHU_BUILD_UI 包裹，该宏只管无参启动器的
 * ui_placeholder 占位接口；约束 C10：TUI 只依赖控制台 VT 输出与原始输入。
 */

#include "roles/role_tui.h"

#include <iostream>
#include <string>

#include "config/lingshu_config.h"
#include "config/path_text.h"
#include "file/path.hpp"
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"
#include "ui/lingshu_tui.h"

namespace fs = std::filesystem;

namespace lingshu {

int run_tui(const CliOptions& opts) {
    (void)opts;  // TUI 无参数可消费（--port 不随本开关），保留签名以统一分发接口

    const fs::path exe_dir = file::get_executable_path().parent_path();

    // 端口口径与启动器一致：exe 旁 lingshu.ctl 的 port > config port > 默认 8765
    CtlInfo ctl;
    std::string ctl_error;
    const bool ctl_ok = ctl_usable(exe_dir, 0, ctl, ctl_error);
    const LingshuConfig cfg = load_config(exe_dir);
    const uint16_t port = launcher_resolve_port(ctl_ok, ctl.port, cfg.port);

    health_probe_report probe = probe_health(port, 800);
    if (probe.result != health_probe_result::healthy) {
        std::cout << "灵枢后端未就绪（" << probe.detail << "），拉起自身 --server --port "
                  << port << std::endl;
        std::string spawn_error;
        if (!spawn_self_server(port, spawn_error)) {
            std::cout << "灵枢后端拉起失败：" << spawn_error << std::endl;
            return 3;
        }
        std::string ready_detail;
        if (!wait_until_ready(port, 50, 100, ready_detail)) {
            std::cout << "灵枢后端就绪等待失败：" << ready_detail << std::endl;
            return 3;
        }
        std::cout << "灵枢后端已就绪：" << ready_detail << std::endl;
    } else {
        std::cout << "灵枢后端已在运行：" << probe.detail << std::endl;
    }

    // exe 目录走 UTF-8 通道（path_text 同口径），中文路径不因窄化失真
    return lingshu_tui_run(to_utf8(exe_dir), port);
}

} // namespace lingshu
