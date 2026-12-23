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

#include <algorithm>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

#include "config/lingshu_config.h"
#include "file/path.hpp"
#include "roles/frontend_protocol.h"
#include "roles/reply_format.h"
#include "server/ctl_file.h"

namespace fs = std::filesystem;

namespace lingshu {
namespace {

// 轮询节奏：10s 一次，总预算 40 分钟（用户裁定：llama 可能超时，后端同指令去重续接）
constexpr long long kTaskPollIntervalMs = 10000;
constexpr long long kTaskPollBudgetMs = 40LL * 60 * 1000;

/// install 异步任务轮询：只按协议字段判定，不按模型名分流业务（约束 C1）
int poll_install_task(uint16_t port, const std::string& token, const std::string& task_id,
                      const std::string& cmd) {
    using clock = std::chrono::steady_clock;
    const clock::time_point start = clock::now();
    std::string last_progress;

    while (true) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            clock::now() - start);
        const bool exhausted = elapsed.count() >= kTaskPollBudgetMs;

        task_reply reply;
        int http_status = 0;
        std::string error;
        if (!forward_task(port, token, reply, http_status, error)) {
            std::cerr << "任务查询不可达：" << error << std::endl;
            return 3;
        }
        const int query_code = task_reply_exit_code(http_status, reply);
        if (query_code != 0) {
            std::cerr << "任务查询失败（HTTP " << http_status << "，code " << reply.code
                      << "）：" << error << std::endl;
            return query_code;
        }

        const task_view* view = find_task(reply, task_id);
        if (view == nullptr) {
            std::cerr << "任务快照中找不到 task " << task_id << std::endl;
            return 3;
        }

        const task_poll_action action = task_poll_decision(view->state, exhausted);
        if (action == task_poll_action::succeeded) {
            std::cout << format_command_data(cmd, view->result) << std::flush;
            return 0;
        }
        if (action == task_poll_action::failed) {
            std::cerr << "任务失败（state " << view->state << "）：" << view->error << std::endl;
            return 3;
        }
        if (action == task_poll_action::aborted) {
            if (exhausted) {
                std::cerr << "任务轮询超过 40 分钟仍未完成（task " << task_id
                          << "）；后端同指令去重，重新执行相同 install 可续接同一任务"
                          << std::endl;
            } else {
                std::cerr << "任务状态无法识别（state " << view->state << "，task "
                          << task_id << "）" << std::endl;
            }
            return 3;
        }

        const std::string progress = format_task_progress(view->raw_json);
        if (progress != last_progress) {
            std::cout << progress << std::flush;
            last_progress = progress;
        }

        const auto remain = kTaskPollBudgetMs -
            std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count();
        if (remain <= 0) {
            continue;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(
            std::min<long long>(kTaskPollIntervalMs, remain)));
    }
}

/// 解析后端控制端点（ctl 端口/令牌 > config 端口 + 探活），两路角色共用。
/// 只做协议端点解析，不改既有业务命令行为；失败返回 false 并填人读原因。
bool resolve_ctl_endpoint(CtlInfo& ctl, uint16_t& port, std::string& error) {
    // 方案 0.2：读 exe 旁 lingshu.ctl 取 port/token；ctl 不可用时按 config port 兜底探活。
    // 前端只做协议搬运，不扫模型目录、不访问外部资源（约束 C1）。config 落盘属
    // 前端本地职责边界内的例外（T9 裁定：业务命令路径首次执行自动生成默认
    // config.json；ensure_default_config 只在文件缺失时原子生成，已有文件不动）。
    const fs::path exe_dir = file::get_executable_path().parent_path();
    {
        std::string gen_error;
        ensure_default_config(exe_dir, gen_error);  // 失败不阻断，后续 load 用默认值
    }
    std::string ctl_error;
    const bool ctl_ok = ctl_usable(exe_dir, 0, ctl, ctl_error);
    const LingshuConfig cfg = load_config(exe_dir);
    port = launcher_resolve_port(ctl_ok, ctl.port, cfg.port);
    if (!ctl_ok) {
        const health_probe_report probe = probe_health(port, 800);
        if (probe.result != health_probe_result::healthy) {
            error = ctl_error + "（" + probe.detail + "）";
            return false;
        }
        error = "lingshu.ctl 不可用（" + ctl_error + "），无令牌无法转发鉴权请求";
        return false;
    }
    return true;
}

} // namespace

int run_business_command(const CliOptions& opts) {
    const std::string cmd = mode_command_name(opts.mode);
    if (cmd.empty()) {
        std::cerr << "非业务命令模式，拒绝转发" << std::endl;
        return 3;
    }

    CtlInfo ctl;
    uint16_t port = 0;
    std::string endpoint_error;
    if (!resolve_ctl_endpoint(ctl, port, endpoint_error)) {
        std::cerr << "灵枢后端不可达：" << endpoint_error << std::endl;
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
        // T5：仅 install 且响应带 task_id 时进入 10s 轮询；无 task_id 兼容旧同步后端
        if (cmd == "install") {
            const std::string task_id = install_task_id(reply.data);
            if (!task_id.empty()) {
                return poll_install_task(port, ctl.token, task_id, cmd);
            }
        }
        // T9 裁定：成功路径默认人读排版（固定模板展示映射，不含业务判断）
        std::cout << format_command_data(cmd, reply.data) << std::flush;
        return 0;
    }
    std::cerr << "业务失败（code " << reply.code << "）：" << reply.error << std::endl;
    return exit_code;  // 后端业务错误码透传
}

int run_task_query(const CliOptions& opts) {
    (void)opts;
    CtlInfo ctl;
    uint16_t port = 0;
    std::string endpoint_error;
    if (!resolve_ctl_endpoint(ctl, port, endpoint_error)) {
        std::cerr << "灵枢后端不可达：" << endpoint_error << std::endl;
        return 3;
    }

    // 单次 GET /api/task：不轮询、不拉起后端、不重试（约束 C1）
    task_reply reply;
    int http_status = 0;
    std::string error;
    if (!forward_task(port, ctl.token, reply, http_status, error)) {
        std::cerr << "灵枢后端不可达：" << error << std::endl;
        return 3;
    }
    const int exit_code = task_reply_exit_code(http_status, reply);
    if (exit_code != 0) {
        std::cerr << "任务查询失败（HTTP " << http_status << "，code " << reply.code
                  << "）：" << (reply.error.empty() ? error : reply.error) << std::endl;
        return exit_code;
    }
    std::cout << format_task_snapshot(reply) << std::flush;
    return 0;
}

} // namespace lingshu
