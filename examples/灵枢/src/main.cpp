/**
 * @file main.cpp
 * @brief 灵枢入口：UTF-8 argv -> 命令矩阵解析 -> 角色分发 -> 顶层异常兜底
 *
 * 单 exe 多角色（约束 C2），角色分发按方案 0.1 的 9 种启动模式：
 *   无参       -> run_launcher（前端启动器，T7 填充探活与拉起）
 *   --server   -> run_server（后端常驻，T4 填充 HTTP 与 ctl）
 *   #3-#8      -> run_business_command（业务命令转发，T7 填充）
 *   --run      -> run_session（本地运行会话：复用/拉起后端 + v1 流式交互）
 *   --TUI/--tui -> run_tui（终端 TUI：探活/拉起后端 + 全屏终端界面，T3）
 *   --task     -> run_task_query（单次 GET /api/task 任务快照，不轮询/不拉起后端）
 *   --help     -> print_help（静态帮助，前端本地输出）
 * 互斥规则与退出码在 cli_parser 判定，本文件只做分发，不含业务逻辑（约束 C1）。
 *
 * argv UTF-8：Windows 下窄 argv 走系统 ANSI 代码页，中文路径/中文操作数会失真，
 * 故入口统一经宽命令行 CommandLineToArgvW 转 UTF-8 再解析（网关与云杼模型预览先例）。
 *
 * 顶层兜底（约束 C2）：任何未捕获异常只打印并返回 3，绝不让异常逃出 main
 * （逃逸会触发 std::terminate -> 0xC0000409）。退出路径只用 std::cout/std::cerr，
 * 不走 MES。
 */

#include <exception>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <shellapi.h>   // CommandLineToArgvW
#endif

#include "cli/cli_options.h"
#include "cli/cli_parser.h"
#include "cli/help_text.h"
#include "roles/role_forward.h"
#include "roles/role_launcher.h"
#include "roles/role_run.h"
#include "roles/role_server.h"
#include "roles/role_stop.h"
#include "roles/role_tui.h"

namespace {

/// 取全 UTF-8 参数表（Windows：宽命令行 CommandLineToArgvW -> UTF-8；失败回退窄 argv）
std::vector<std::string> get_args_u8(int argc, char* argv[]) {
    std::vector<std::string> out;
#ifdef _WIN32
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv != nullptr) {
        for (int i = 0; i < wargc; ++i) {
            const int needed =
                WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
            std::string item;
            if (needed > 1) {
                item.resize(static_cast<std::string::size_type>(needed - 1));
                WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, &item[0], needed,
                                    nullptr, nullptr);
            }
            out.push_back(std::move(item));
        }
        LocalFree(wargv);
        return out;
    }
#endif
    for (int i = 0; i < argc; ++i) {
        out.emplace_back(argv[i] != nullptr ? argv[i] : "");
    }
    return out;
}

/// 真实主流程：解析 + 分发（main 的顶层 catch 之下）
int lingshu_main(int argc, char* argv[]) {
    using lingshu::CliParseResult;
    using lingshu::CliOptions;
    using lingshu::RunMode;

    // 入口统一把命令行转成 UTF-8 再解析（argv[0] 是 exe 路径，须剔除：
    // parse_cli 只收 argv[1..]，否则 exe 路径会被当成一个位置操作数）
    const std::vector<std::string> raw = get_args_u8(argc, argv);
    std::vector<std::string> args;
    if (raw.size() > 1) {
        args.assign(raw.begin() + 1, raw.end());
    }

    const CliParseResult parsed = lingshu::parse_cli(args);
    if (!parsed.ok) {
        std::cerr << parsed.message << std::endl;
        std::cerr << "用法与退出码见：ling_shu --help" << std::endl;
        return parsed.exit_code;
    }

    const CliOptions& opts = parsed.options;
    if (opts.mode == RunMode::help) {
        lingshu::print_help();   // 前端本地静态输出，退出 0
        return 0;
    }

    // 角色分发（方案 0.1）。UI 分支只可能落在「无参」这一条路上：
    // 带命令（#3-#8）与 --server 启动一律不进 UI；LINGSHU_BUILD_UI=OFF 时
    // run_launcher 内部的 UI 编译分支不存在。
    // TUI 分支（--TUI/--tui）走独立的 RunMode::tui，不受 LINGSHU_BUILD_UI 管辖：
    // 探活/拉起后端后进全屏终端 TUI，与上面的无参 UI 分支互不相干。
    switch (opts.mode) {
        case RunMode::none:
            return lingshu::run_launcher(opts);
        case RunMode::tui:
            return lingshu::run_tui(opts);
        case RunMode::server:
            return lingshu::run_server(opts);
        case RunMode::cmd_stop:
            return lingshu::run_stop(opts);
        case RunMode::cmd_run:
            // T6：--run 只作后端 v1 API 客户端（复用/拉起后端后经
            // /lingshu/v1/chat/completions 读流），绝不落到 run_business_command
            // （那会 POST /api/command「run」，违 C1）
            return lingshu::run_session(opts);
        case RunMode::cmd_task:
            // 单次 GET /api/task 取任务快照，不轮询、不拉起后端
            return lingshu::run_task_query(opts);
        default:
            return lingshu::run_business_command(opts);
    }
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // 控制台代码页切到 UTF-8：中文 Windows 控制台默认按 GBK(936) 解释输出字节，
    // 而本程序按 /utf-8 编译、退出路径只用 std::cout/std::cerr（不走 MES），
    // 不切页就会把 UTF-8 中文打成乱码。必须在任何输出之前执行。
    // 先例：examples/Robot Control/main.cpp、examples/云杼/模型预览/main.cpp；
    // MES 的同款做法见 src/message/console.cpp（本目标不链 message，就地两行即可）。
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
#endif

    try {
        return lingshu_main(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "灵枢异常终止：" << e.what() << std::endl;
        return 3;
    } catch (...) {
        std::cerr << "灵枢异常终止：未知异常" << std::endl;
        return 3;
    }
}
