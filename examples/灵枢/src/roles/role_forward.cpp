/**
 * @file role_forward.cpp
 * @brief 业务命令转发角色接缝实现
 *
 * 职责（T7 填充 + T9 展示层强化）：读 exe 旁 lingshu.ctl 取 port/token ->
 * POST /api/command 携带 {"cmd":"list|set|llama|search|install|show","args":[...]} ->
 * 成功时按 T9 裁定做人读排版后打印（固定模板、无业务判断）；失败路径打印
 * 后端 error 文案 -> 业务失败按后端错误码透传（>= 1），后端不可达退出 3。
 *
 * 约束 C1：本文件只做转发与展示映射，不扫模型目录、不访问魔搭/GitHub、
 * 不克隆或构建 llama；人读排版模板固定，data 结构由后端定。config 侧只做
 * 首次自动生成（T9 裁定的例外写入点），不改既有配置内容。
 * 约束 C2：退出路径只用 std::cout/std::cerr，不走 MES。
 */

#include "roles/role_forward.h"

#include <iostream>
#include <string>

#include "config/lingshu_config.h"
#include "file/path.hpp"
#include "roles/frontend_protocol.h"
#include "roles/reply_format.h"
#include "server/ctl_file.h"

namespace fs = std::filesystem;

namespace lingshu {

int run_business_command(const CliOptions& opts) {
    const std::string cmd = mode_command_name(opts.mode);
    if (cmd.empty()) {
        std::cerr << "非业务命令模式，拒绝转发" << std::endl;
        return 3;
    }

    // 方案 0.2：读 exe 旁 lingshu.ctl 取 port/token；ctl 不可用时按 config port 兜底探活。
    // 前端只做协议搬运，不扫模型目录、不访问外部资源（约束 C1）。config 落盘属
    // 前端本地职责边界内的例外（T9 裁定：业务命令路径首次执行自动生成默认
    // config.json；ensure_default_config 只在文件缺失时原子生成，已有文件不动）。
    const fs::path exe_dir = file::get_executable_path().parent_path();
    {
        std::string gen_error;
        ensure_default_config(exe_dir, gen_error);  // 失败不阻断，后续 load 用默认值
    }
    CtlInfo ctl;
    std::string ctl_error;
    const bool ctl_ok = ctl_usable(exe_dir, 0, ctl, ctl_error);
    const LingshuConfig cfg = load_config(exe_dir);
    const uint16_t port = launcher_resolve_port(ctl_ok, ctl.port, cfg.port);
    if (!ctl_ok) {
        const health_probe_report probe = probe_health(port, 800);
        if (probe.result != health_probe_result::healthy) {
            std::cerr << "灵枢后端不可达：" << ctl_error << "（" << probe.detail << "）"
                      << std::endl;
            return 3;
        }
        std::cerr << "lingshu.ctl 不可用（" << ctl_error << "），无令牌无法转发鉴权请求"
                  << std::endl;
        return 3;
    }

    command_reply reply;
    int http_status = 0;
    std::string error;
    if (!forward_command(port, ctl.token, cmd, opts.operands, reply, http_status, error)) {
        std::cerr << "灵枢后端不可达：" << error << std::endl;
        return 3;
    }

    const int exit_code = command_reply_exit_code(http_status, reply);
    if (!reply.valid) {
        std::cerr << "后端响应错误（HTTP " << http_status << "）：" << error << std::endl;
        return 3;
    }
    if (exit_code == 0) {
        // T9 裁定：成功路径默认人读排版（固定模板展示映射，不含业务判断）
        std::cout << format_command_data(cmd, reply.data) << std::flush;
        return 0;
    }
    std::cerr << "业务失败（code " << reply.code << "）：" << reply.error << std::endl;
    return exit_code;  // 后端业务错误码透传
}

} // namespace lingshu
