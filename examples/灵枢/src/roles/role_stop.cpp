/**
 * @file role_stop.cpp
 * @brief 前端本地停机角色实现（--stop，用户裁定追加）
 *
 * 职责（方案 0.2 /admin/shutdown 端点的消费端）：
 *   - 探活顺序与转发角色同口径：读 exe 旁 lingshu.ctl 取 port/token -> GET /health；
 *   - 命中后 POST /admin/shutdown（Bearer token），打印停机结果退出 0；
 *   - 探活失败（无 ctl / 后端未起）打印明确提示退出 3（后端不可达口径）；
 *   - 不拉起后端（停机语义不含反向操作）。
 *
 * 停机是前端本地职责，不经 /api/command 业务路由，约束 C1 的 6 命令转发
 * 检查面不变。
 * 约束 C2：退出路径只用 std::cout/std::cerr，不走 MES。
 */

#include "roles/role_stop.h"

#include <iostream>
#include <string>

#include "config/lingshu_config.h"
#include "file/path.hpp"
#include "roles/frontend_protocol.h"
#include "server/ctl_file.h"

namespace fs = std::filesystem;

namespace lingshu {

int run_stop(const CliOptions& opts) {
    (void)opts;  // --stop 无操作数，保留签名以统一分发接口

    const fs::path exe_dir = file::get_executable_path().parent_path();

    // 探活顺序与 role_forward 同口径：ctl 有效优先；无效/缺失按 config port 尝试。
    CtlInfo ctl;
    std::string ctl_error;
    const bool ctl_ok = ctl_usable(exe_dir, 0, ctl, ctl_error);
    const LingshuConfig cfg = load_config(exe_dir);
    const uint16_t port = launcher_resolve_port(ctl_ok, ctl.port, cfg.port);

    const health_probe_report probe = probe_health(port, 800);
    if (probe.result != health_probe_result::healthy) {
        std::cerr << "灵枢后端未在运行（" << probe.detail << "），--stop 无可停机目标"
                  << std::endl;
        return 3;
    }

    // ctl 不可用但端口健康：无令牌无法通过 /admin/shutdown 鉴权
    if (!ctl_ok) {
        std::cerr << "lingshu.ctl 不可用（" << ctl_error
                  << "），无令牌无法请求停机" << std::endl;
        return 3;
    }

    int http_status = 0;
    std::string error;
    if (!request_shutdown(port, ctl.token, http_status, error)) {
        std::cerr << "灵枢后端停机请求失败：" << error << std::endl;
        return 3;
    }
    if (http_status != 200) {
        std::cerr << "灵枢后端停机请求被拒（HTTP " << http_status << "）" << std::endl;
        return 3;
    }

    std::cout << "灵枢后端停机已受理（http://127.0.0.1:" << port
              << " 将优雅退出）" << std::endl;
    return 0;
}

} // namespace lingshu
