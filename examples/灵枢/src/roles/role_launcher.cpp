/**
 * @file role_launcher.cpp
 * @brief 前端启动器角色接缝实现（本轮为阶段占位）
 *
 * 填充点（T7）：读 exe 旁 lingshu.ctl 探活 GET /health；缺失按 config port 尝试；
 * 均失败则 ProcessPipe 重入自身 --server --port N（detach）并 50x100ms 就绪轮询；
 * LINGSHU_BUILD_UI=ON 时在后端就绪后进入 UI 占位接口。
 *
 * UI 分支口径（方案 0.1 / 约束 C4）：只有「无参」这一条分发路径会走到本函数，
 * 带命令（#3-#8）与 --server 启动一律不进 UI；LINGSHU_BUILD_UI=OFF 时下面的
 * 编译分支整体不存在，enter_ui_placeholder 不参与编译与链接。
 *
 * 约束 C2：本函数是退出路径，只用 std::cout，不走 MES。
 */

#include "roles/role_launcher.h"

#include <iostream>
#include <string>

#include "config/lingshu_config.h"
#include "file/path.hpp"
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"

#ifdef LINGSHU_BUILD_UI
#include "ui/ui_placeholder.h"
#endif

namespace fs = std::filesystem;

namespace lingshu {

int run_launcher(const CliOptions& opts) {
    (void)opts;  // 无参模式无参数可消费，保留签名以统一分发接口

    const fs::path exe_dir = file::get_executable_path().parent_path();

    // 方案 0.2 探活顺序：读 exe 旁 lingshu.ctl 取 port -> GET /health；
    // ctl 缺失/无效则按 config port 尝试；均失败视为后端未起并走拉起路径。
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

#ifdef LINGSHU_BUILD_UI
    // LINGSHU_BUILD_UI=ON：无参启动在后端就绪后进入 UI 占位接口；
    // --noui 三别名（opts.no_ui）置位时跳过 UI 循环。
    if (!opts.no_ui) {
        enter_ui_placeholder();
    }
#else
    // LINGSHU_BUILD_UI=OFF：打印后端地址后退出 0（后端常驻，不退出）；
    // 无 UI 编译时三别名无副作用，本分支不含任何 no_ui 引用。
    std::cout << "灵枢后端地址：http://127.0.0.1:" << port << std::endl;
#endif

    return 0;
}

} // namespace lingshu
