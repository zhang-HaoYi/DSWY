/**
 * @file cli_options.h
 * @brief 命令矩阵解析结果：方案 0.1 的 9 种启动模式落到本结构
 *
 * 9 种启动模式 = 8 个命令行开关 + 无参；互斥规则与退出码约定一并落在
 * cli_parser 的解析阶段，本头只承载数据，不含任何业务逻辑（约束 C1）。
 */

#pragma once

#include <string>
#include <vector>

namespace lingshu {

/// 启动模式（方案 0.1 命令矩阵 + 用户裁定追加的 --stop 本地停机开关，
/// 偏差台账：原方案 §3「不加 --stop」被用户推翻）
enum class RunMode {
    none,         ///< #1 无参：前端启动器
    server,       ///< #2 --server：后端常驻（角色开关，非业务命令）
    help,         ///< #9 --help：静态帮助
    cmd_stop,     ///< --stop：前端本地停机（用户裁定追加，不经后端业务路由）
    cmd_list,     ///< #3 --list
    cmd_set,      ///< #4 --set k=v …
    cmd_llama,    ///< #5 --llama
    cmd_search,   ///< #6 --search <名称|llama>
    cmd_install,  ///< #7 --install <名称|llama>
    cmd_show,     ///< #8 --show <名称>
    cmd_run,      ///< --run <名称>：加载已安装模型进交互会话（T7，非后端业务命令）
    tui,          ///< --TUI / --tui：终端 TUI 角色（T3，探活/拉起后端后进入全屏终端界面）
    cmd_task,     ///< --task：从后端 GET /api/task 获取一次任务快照并展示即退
};

/// 启动模式 → 对应的命令行开关（无参返回空串，help 返回 --help）
inline const char* mode_switch_name(RunMode mode) {
    switch (mode) {
        case RunMode::none:         return "";
        case RunMode::server:       return "--server";
        case RunMode::help:         return "--help";
        case RunMode::cmd_stop:     return "--stop";
        case RunMode::cmd_list:     return "--list";
        case RunMode::cmd_set:      return "--set";
        case RunMode::cmd_llama:    return "--llama";
        case RunMode::cmd_search:   return "--search";
        case RunMode::cmd_install:  return "--install";
        case RunMode::cmd_show:     return "--show";
        case RunMode::cmd_run:      return "--run";
        case RunMode::tui:          return "--TUI";
        case RunMode::cmd_task:     return "--task";
    }
    return "";
}

/// 启动模式 → 后端 /api/command 的 cmd 字段名（仅 #3-#8 有值，其余返回空串）
/// --run 走前端进程内直连 llama 端口（方案 §4），不经后端业务路由，故返回空串。
/// --task 直接 GET /api/task 取一次任务快照，不经 POST /api/command，故返回空串。
inline const char* mode_command_name(RunMode mode) {
    switch (mode) {
        case RunMode::cmd_list:     return "list";
        case RunMode::cmd_set:      return "set";
        case RunMode::cmd_llama:    return "llama";
        case RunMode::cmd_search:   return "search";
        case RunMode::cmd_install:  return "install";
        case RunMode::cmd_show:     return "show";
        default:                     return "";
    }
}

/// 解析结果：模式 + --port + --update/--force/--noui + 四个后端开关 + 位置操作数
/// 后端开关是 --install llama 的附加限定：解析期校验互斥，约定 token 透传到后端 do_install。
struct CliOptions {
    RunMode mode = RunMode::none;   ///< 命令矩阵模式
    int port = 0;                     ///< --port 原值；0 = 未给；只允许随 --server（后端端口）
                                      ///< 或 --run（llama-server 端口，禁 8765）同现
    bool update = false;              ///< --update 附加限定；只允许与 --install llama 同现
    bool force = false;               ///< --force 附加限定；只允许与 --search <关键字> 同现
    bool no_ui = false;               ///< --noui/--no_ui/--no-ui 三别名的统一映射：仅修饰
                                      ///< 前端启动器的 UI 门（默认 false 保持原有行为）；
                                      ///< 不是启动模式，不参与既有模式互斥矩阵
    bool tui = false;                 ///< --TUI/--tui 两别名的统一标志：任一命中即置 true，
                                      ///< 模式落 RunMode::tui；与 --server/--stop/#3-#8/--run
                                      ///< 任一并存按参数矛盾退出 2，--port 不随本开关
    bool backend_cuda = false;        ///< --cuda：强制 CUDA 后端，仅随 --install llama 合法；四者互斥
    bool backend_rocm = false;        ///< --rocm：强制 ROCm 后端，仅随 --install llama 合法；四者互斥
    bool backend_vk = false;          ///< --vk：强制 Vulkan 后端，仅随 --install llama 合法；四者互斥
    bool backend_cpu = false;         ///< --cpu：强制 CPU 后端，仅随 --install llama 合法；四者互斥
    std::vector<std::string> operands;///< 位置操作数：--set 的 k=v 对 / --search 等的名称；
                                      ///< --install llama 的 --update 与后端开关以约定 token 追加末尾
};

/// 解析包装：ok=false 时 message 为错误说明、exit_code 为 2（参数类错误）
struct CliParseResult {
    bool ok = true;
    CliOptions options;
    std::string message;
    int exit_code = 0;
};

} // namespace lingshu
