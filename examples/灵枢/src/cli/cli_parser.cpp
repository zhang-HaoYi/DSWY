/**
 * @file cli_parser.cpp
 * @brief 命令矩阵解析实现（方案 0.1 的 9 种启动模式 + 互斥规则 + 退出码口径）
 *
 * 解析分四步，顺序即优先级：
 *   1) --help 优先级最高：argv 里出现 --help 或 -h，直接定为帮助模式退出 0，
 *      不再判任何参数矛盾（方案 0.1 术语口径）。
 *   2) 未知开关：任何以 - 开头且未精确命中已登记开关的 token，按参数错误退出 2。
 *      这里做精确匹配而不是放任 parser 的前缀缩写，是为了堵住 --se 静默命中
 *      --search 这类歧义命中，保证命令矩阵行为确定。
 *   3) parser::argparse 正式解析：矩阵开关全部登记为布尔标志，只有 --port 取整数值。
 *      --set / --search 等的操作数走位置参数收集，避免「选项吞掉下一个开关」
 *      （例如 --search --list 被解析成 search 的值为 --list）。
 *   4) 互斥与操作数校验：--server 对 --stop/#3-#8 互斥、--stop 与 #3-#8 彼此互斥、
 *      --port 只随 --server 或 --run（T6：--run 下语义为灵枢后端端口，llama 端口
 *      归后端分配）、--update 只随 --install llama（附加限定参数，不新增启动模式）、
 *      各模式的操作数个数与 key=value 形态，任一不符即退出 2。
 *
 * --stop 是前端本地停机开关（用户裁定追加，偏差台账：原方案 §3「不加 --stop」被
 * 推翻）：归入业务互斥组，与 --server 并存退出 2、与 #3-#8 并存退出 2；停机走
 * /admin/shutdown 端点，不经后端业务路由（约束 C1 的 6 命令转发检查面不变）。
 *
 * --update 是 --install llama 的附加限定（不新增启动模式）：解析通过后以约定 token
 * 追加到 operands 末尾，经现有 args 协议透传给后端 do_install 识别（前端只转发，
 * 不改 9 模式矩阵）。
 *
 * --cuda/--rocm/--vk/--cpu 是 --install llama 的四个强制后端附加限定（不新增启动模式）：
 * 彼此互斥、可与 --update 并存，不指定时由后端自动探测加速栈。解析通过后以约定 token
 * 追加到 operands 末尾（--update 在前、后端 token 在后），经同一 args 协议透传给
 * do_install：循环剥离 token、置本次后端并写回 config 的 llama_backend 键。
 *
 * --run 是本地运行会话开关（T7 建立，T6 改为 v1 API 客户端）：归入业务互斥组
 * （单次只能给一个），但与 --server / --stop 不同，它不是后端业务命令——
 * mode_command_name 返回空串，由 roles/role_run.cpp 探活/复用（缺失则拉起）
 * 灵枢后端，再经 POST /lingshu/v1/chat/completions 读 SSE（所有权裁定：llama、
 * 注册表、闸门、任务 token 全归后端），不反向 POST /api/command 或
 * /api/resource/*（C1）。
 * --port 与 --run 同现时语义为灵枢后端端口（llama 端口归后端分配），8765 为
 * 保留端口须拒绝。
 *
 * --TUI/--tui 是终端 TUI 角色开关（T3）：两别名大小写敏感、各自独立登记为开关、
 * 归一到同一标志 CliOptions.tui 与同一启动模式 RunMode::tui。互斥口径与 --server
 * 同级——与 --server/--stop/#3-#8/--run/--task 任一并存退出 2；--port 不随本开关（4a 现有
 * 规则即拦下，TUI 端口一律走 config 三档）；不接受位置操作数。探活/拉起后端失败退 3
 * 属角色层（roles/role_tui.cpp）职责，不在解析期判定。
 *
 * --task 是从后端取一次任务快照的查询开关：归入 business 互斥组，与 --server/--stop/
 * #3-#8/--run/--TUI 任一并存退出 2；不接受操作数、--port 与 --update/--force/四后端
 * 开关等附加限定；单次 GET /api/task，不轮询、不拉起后端，后端不可达退 3。
 *
 * 约束 C1：本文件只做参数语法，不含业务逻辑；业务一律在角色接缝之后。
 */

#include "cli/cli_parser.h"

#include <exception>
#include <string>
#include <vector>

#include "parser/argparse/argparse.hpp"

namespace lingshu {
namespace {

/// 方案 0.1 全部长开关的精确集合（含 -h 别名），用于第 2) 步未知开关判定。
/// --stop 为用户裁定追加（偏差台账：原方案 §3「不加 --stop」被推翻）。
const std::vector<std::string>& known_switches() {
    static const std::vector<std::string> k_switches = {
        "-h", "--help", "--server", "--port", "--update", "--force", "--stop",
        "--list", "--set", "--llama", "--search", "--install", "--show", "--run",
        "--noui", "--no_ui", "--no-ui", "--TUI", "--tui", "--task",
        "--cuda", "--rocm", "--vk", "--cpu",
    };
    return k_switches;
}

bool is_known_switch(const std::string& token) {
    for (const std::string& known : known_switches()) {
        if (token == known) {
            return true;
        }
    }
    return false;
}

/// 构造参数类错误结果：文案给到 std::cerr，退出码固定 2
CliParseResult fail(const std::string& message) {
    CliParseResult result;
    result.ok = false;
    result.message = message;
    result.exit_code = 2;
    return result;
}

/// 构造解析成功结果
CliParseResult pass(const CliOptions& options) {
    CliParseResult result;
    result.ok = true;
    result.options = options;
    result.exit_code = 0;
    return result;
}

} // namespace

CliParseResult parse_cli(const std::vector<std::string>& args) {
    // ---- 1) --help 优先级最高 ----
    for (const std::string& token : args) {
        if (token == "--help" || token == "-h") {
            CliOptions options;
            options.mode = RunMode::help;
            return pass(options);
        }
    }

    // ---- 2) 未识别开关 → 参数类错误 2 ----
    for (const std::string& token : args) {
        if (token.size() > 1 && token[0] == '-' && !is_known_switch(token)) {
            return fail("参数错误：未识别的开关 " + token +
                        "（合法开关与用法见 ling_shu --help）");
        }
    }

    // ---- 3) parser::argparse 正式解析 ----
    // 注意：add_argument 只传一个参数时，argparse 会把它登记成位置参数并进
    // positional_order_，随后首个非 - token（例如 exe 路径或 --search 的操作数）
    // 会被写到 "--server" 名下，直接污染角色判定；故全部走两参重载，
    // 第二参传空短选项名，确保只有 --port 是取值选项、其余全部是布尔标志，
    // 操作数一律落进 Args::positional()。
    parser::argparse::ArgumentParser parser("ling_shu");
    parser.set_description("灵枢：单 exe 多角色（前端启动器 / 后端常驻 / 业务命令）");
    parser.add_argument("--help", "-h")
        .set_boolean()
        .set_help("输出静态帮助文本（优先级最高，退出 0）");
    parser.add_argument("--server", "")
        .set_boolean()
        .set_help("以后端常驻角色运行（与业务命令互斥）");
    parser.add_argument("--port", "")
        .set_type<int>()
        .set_help("后端监听端口，只允许与 --server 或 --run 同现");
    parser.add_argument("--update", "")
        .set_boolean()
        .set_help("显式确认更新 llama.cpp 仓库，只允许与 --install llama 同现");
    parser.add_argument("--force", "")
        .set_boolean()
        .set_help("绕过搜索缓存强刷，只允许与 --search <关键字> 同现");
    // 四个强制后端开关：--install llama 的附加限定（不新增模式），彼此互斥、可与 --update 并存。
    // 不指定时由后端自动探测加速栈；指定时约定 token 透传给 do_install 并写回 config。
    parser.add_argument("--cuda", "")
        .set_boolean()
        .set_help("强制 CUDA 后端构建 llama，只允许与 --install llama 同现");
    parser.add_argument("--rocm", "")
        .set_boolean()
        .set_help("强制 ROCm 后端构建 llama，只允许与 --install llama 同现");
    parser.add_argument("--vk", "")
        .set_boolean()
        .set_help("强制 Vulkan 后端构建 llama，只允许与 --install llama 同现");
    parser.add_argument("--cpu", "")
        .set_boolean()
        .set_help("强制 CPU 后端构建 llama，只允许与 --install llama 同现");
    parser.add_argument("--stop", "")
        .set_boolean()
        .set_help("停掉常驻后端（前端本地停机：探活命中后 POST /admin/shutdown）");
    parser.add_argument("--list", "")
        .set_boolean()
        .set_help("列本地已安装模型（业务命令 #3）");
    parser.add_argument("--set", "")
        .set_boolean()
        .set_help("写入 key=value 对到 config.json（业务命令 #4，操作数为 k=v 列表）");
    parser.add_argument("--llama", "")
        .set_boolean()
        .set_help("当前 llama.cpp 信息（业务命令 #5）");
    parser.add_argument("--search", "")
        .set_boolean()
        .set_help("搜索模型或 llama releases（业务命令 #6，需 1 个操作数）");
    parser.add_argument("--install", "")
        .set_boolean()
        .set_help("安装模型或构建 llama（业务命令 #7，需 1 个操作数）");
    parser.add_argument("--show", "")
        .set_boolean()
        .set_help("展示模型详情（业务命令 #8，需 1 个操作数）");
    parser.add_argument("--run", "")
        .set_boolean()
        .set_help("加载已安装模型进交互会话（需 1 个操作数；可加 --port 指定灵枢后端端口，"
                  "llama 端口由后端分配）");
    // --noui 三别名：仅修饰前端启动器的 UI 门，不是启动模式、不参与模式互斥矩阵。
    // --TUI / --tui：终端 TUI 角色开关（T3）。两别名独立登记、大小写敏感，
    // 归一到同一标志与同一启动模式 RunMode::tui；精确命中后不会被前缀缩写命中
    // （第 2) 步已把未登记的 - 开头 token 拦成参数错误）。
    parser.add_argument("--TUI", "")
        .set_boolean()
        .set_help("进入终端 TUI（探活/拉起后端后进全屏界面；与 --server/--stop/#3-#8/--run 互斥）");
    parser.add_argument("--tui", "")
        .set_boolean()
        .set_help("--TUI 的等价别名（小写形式，语义相同）");
    parser.add_argument("--noui", "")
        .set_boolean()
        .set_help("拉起后端后跳过 UI 循环（仅修饰前端启动器；--no_ui/--no-ui 为等价别名）");
    parser.add_argument("--no_ui", "")
        .set_boolean()
        .set_help("--noui 的等价别名，语义相同");
    parser.add_argument("--no-ui", "")
        .set_boolean()
        .set_help("--noui 的等价别名，语义相同");
    parser.add_argument("--task", "")
        .set_boolean()
        .set_help("从后端 GET /api/task 获取一次任务快照并展示（不轮询、不拉起后端）");

    parser::argparse::Args parsed;
    try {
        parsed = parser.parse_args(args);
    } catch (const std::exception& e) {
        return fail(std::string("参数解析失败：") + e.what());
    } catch (...) {
        return fail("参数解析失败：未知异常");
    }

    // 兜底：第 2) 步已拦下未知开关，正常路径不会走到这里
    if (!parsed.remaining().empty()) {
        return fail("参数错误：未识别的开关 " + parsed.remaining().front() +
                    "（合法开关与用法见 ling_shu --help）");
    }

    CliOptions options;
    options.operands = parsed.positional();

    const bool has_server = parsed.has("--server");
    const bool has_port = parsed.has("--port");
    const bool has_update = parsed.has("--update");
    const bool has_force = parsed.has("--force");
    // 四个强制后端开关：仅作附加限定，不进入 business 互斥矩阵，独立校验互斥与归属。
    const bool has_cuda = parsed.has("--cuda");
    const bool has_rocm = parsed.has("--rocm");
    const bool has_vk = parsed.has("--vk");
    const bool has_cpu = parsed.has("--cpu");
    // --noui 三别名统一映射：任一命中即置 no_ui=true；不进入 business，
    // 故不改 #1-#9 互斥矩阵；与 --help 并存时 --help 已在第 1) 步优先返回。
    const bool has_no_ui = parsed.has("--noui") || parsed.has("--no_ui") ||
                           parsed.has("--no-ui");
    options.no_ui = has_no_ui;
    // --TUI/--tui 两别名统一映射：任一命中即置 tui=true，模式落 RunMode::tui；
    // 它是启动模式（不是 --noui 那类修饰开关），进互斥校验（见 4d-2）。
    const bool has_tui = parsed.has("--TUI") || parsed.has("--tui");
    options.tui = has_tui;
    std::vector<RunMode> business;
    if (parsed.has("--stop"))    business.push_back(RunMode::cmd_stop);
    if (parsed.has("--list"))    business.push_back(RunMode::cmd_list);
    if (parsed.has("--set"))     business.push_back(RunMode::cmd_set);
    if (parsed.has("--llama"))   business.push_back(RunMode::cmd_llama);
    if (parsed.has("--search"))  business.push_back(RunMode::cmd_search);
    if (parsed.has("--install")) business.push_back(RunMode::cmd_install);
    if (parsed.has("--show"))    business.push_back(RunMode::cmd_show);
    if (parsed.has("--run"))     business.push_back(RunMode::cmd_run);
    if (parsed.has("--task"))    business.push_back(RunMode::cmd_task);

    // ---- 4a) --port 只允许与 --server 或 --run 同现（单独出现即参数矛盾 2）----
    // T6：--run 下 --port 语义为灵枢后端端口；--server 下仍是后端端口。
    if (has_port && !has_server && !parsed.has("--run")) {
        return fail("参数矛盾：--port 只能与 --server 或 --run 同时使用"
                    "（单独出现按参数矛盾退出 2）");
    }

    // ---- 4a-2) --update 只允许与 --install llama 同现 ----
    // 附加限定参数，不新增启动模式、不改 #3-#8 互斥矩阵；
    // 单独出现 / 与 --server 或其他模式 / 与 --install 的非 llama 操作数并存：矛盾退出 2。
    if (has_update) {
        const bool install_llama_mode = business.size() == 1 &&
                                        business.front() == RunMode::cmd_install &&
                                        options.operands.size() == 1 &&
                                        options.operands.front() == "llama";
        if (!install_llama_mode) {
            return fail("参数矛盾：--update 只能与 --install llama 同时使用"
                        "（单独出现或与其他模式并存按参数矛盾退出 2）");
        }
        options.update = true;
    }

    // ---- 4a-3) --force 只允许与 --search <关键字> 同现（同构 --update 附加限定）----
    // 单独出现 / 与 --server 或其他模式并存 / --search 参数个数不对：矛盾退出 2。
    if (has_force) {
        const bool search_mode = business.size() == 1 &&
                                 business.front() == RunMode::cmd_search &&
                                 options.operands.size() == 1;
        if (!search_mode) {
            return fail("参数矛盾：--force 只能与 --search <关键字> 同时使用"
                        "（单独出现或与其他模式并存按参数矛盾退出 2）");
        }
        options.force = true;
    }

    // ---- 4a-4) 四个后端开关：彼此互斥，且只能与 --install llama 同现 ----
    // 附加限定参数，不新增启动模式、不改 #3-#8 互斥矩阵；可与 --update 并存。
    // 出现 2 个及以上（含重复）一律退 2；单独出现或与其他模式并存退 2。
    const int backend_flags = (has_cuda ? 1 : 0) + (has_rocm ? 1 : 0) +
                              (has_vk ? 1 : 0) + (has_cpu ? 1 : 0);
    if (backend_flags > 0) {
        if (backend_flags > 1) {
            return fail("参数矛盾：--cuda/--rocm/--vk/--cpu 四者互斥，单次只能给一个");
        }
        const bool install_llama_mode = business.size() == 1 &&
                                        business.front() == RunMode::cmd_install &&
                                        options.operands.size() == 1 &&
                                        options.operands.front() == "llama";
        if (!install_llama_mode) {
            return fail("参数矛盾：后端开关只能与 --install llama 同现"
                        "（单独出现或与其他模式并存按参数矛盾退出 2）");
        }
        options.backend_cuda = has_cuda;
        options.backend_rocm = has_rocm;
        options.backend_vk = has_vk;
        options.backend_cpu = has_cpu;
    }

    // ---- 4b) 无任何开关：无参启动（多余操作数按参数错误 2）----
    if (!has_server && !has_tui && business.empty()) {
        if (!options.operands.empty()) {
            return fail("参数错误：未识别的操作数 " + options.operands.front() +
                        "（合法启动方式见 ling_shu --help）");
        }
        options.mode = RunMode::none;
        return pass(options);
    }

    // ---- 4c) 互斥：--server 与 --stop/#3-#8 任一并存 → 2 ----
    if (has_server && !business.empty()) {
        return fail(std::string("参数矛盾：--server 与 ") +
                    mode_switch_name(business.front()) +
                    " 不可同时使用（并存按参数矛盾退出 2）");
    }

    // ---- 4d) 互斥：--stop 与 #3-#8 之间互斥，单次只能给一个 ----
    if (business.size() > 1) {
        return fail(std::string("参数矛盾：") + mode_switch_name(business[0]) + " 与 " +
                    mode_switch_name(business[1]) +
                    " 不可同时使用（业务命令单次只能给一个）");
    }

    // ---- 4d-2) 互斥：--TUI/--tui 与 --server 及全部业务命令（含 --stop/--run）互斥 ----
    // T3 终端 TUI 是独立角色：--port 不随本开关（沿用现规则，--port 只随 --server/--run，
    // 4a 已把 --TUI --port 拦成矛盾 2），端口一律走 config 三档（ctl > config > 8765）。
    if (has_tui) {
        if (has_server) {
            return fail("参数矛盾：--TUI 与 --server 不可同时使用"
                        "（并存按参数矛盾退出 2）");
        }
        if (!business.empty()) {
            return fail(std::string("参数矛盾：--TUI 与 ") +
                        mode_switch_name(business.front()) +
                        " 不可同时使用（并存按参数矛盾退出 2）");
        }
        if (!options.operands.empty()) {
            return fail("参数错误：--TUI 不接受操作数 " + options.operands.front());
        }
        options.mode = RunMode::tui;
        return pass(options);
    }

    // ---- 4e) --server 角色：不接受任何操作数 ----
    if (has_server) {
        if (!options.operands.empty()) {
            return fail("参数错误：--server 不接受操作数 " + options.operands.front());
        }
        options.mode = RunMode::server;
        if (has_port) {
            options.port = parsed.get_or<int>("--port", 0);
            if (options.port < 1 || options.port > 65535) {
                return fail("参数错误：--port 需在 1-65535 之间（收到 " +
                            std::to_string(options.port) + "）");
            }
        }
        return pass(options);
    }

    // ---- 4f) 业务命令与 --stop：逐模式校验操作数 ----
    options.mode = business.front();
    const std::string name = mode_switch_name(options.mode);
    switch (options.mode) {
        case RunMode::cmd_stop:
        case RunMode::cmd_list:
        case RunMode::cmd_llama:
        case RunMode::cmd_task:
            if (!options.operands.empty()) {
                return fail("参数错误：" + name + " 不接受操作数 " + options.operands.front());
            }
            break;
        case RunMode::cmd_search:
        case RunMode::cmd_install:
        case RunMode::cmd_show:
            if (options.operands.size() != 1) {
                return fail("参数错误：" + name + " 需要恰好 1 个操作数（收到 " +
                            std::to_string(options.operands.size()) + " 个）");
            }
            break;
        case RunMode::cmd_set:
            if (options.operands.empty()) {
                return fail("参数错误：" + name + " 需要至少 1 对 key=value");
            }
            for (const std::string& pair : options.operands) {
                const std::string::size_type eq = pair.find('=');
                if (eq == std::string::npos || eq == 0) {
                    return fail("参数错误：" + name +
                                " 的操作数须为 key=value 形式（收到 " + pair + "）");
                }
            }
            break;
        case RunMode::cmd_run:
            // T7：--run 恰好 1 个操作数（模型名）
            if (options.operands.size() != 1) {
                return fail("参数错误：" + name + " 需要恰好 1 个操作数（模型名，收到 " +
                            std::to_string(options.operands.size()) + " 个）");
            }
            // T6：--run 下 --port 语义为灵枢后端端口；8765 为保留端口（C6）
            if (has_port) {
                options.port = parsed.get_or<int>("--port", 0);
                if (options.port < 1 || options.port > 65535) {
                    return fail("参数错误：--port 需在 1-65535 之间（收到 " +
                                std::to_string(options.port) + "）");
                }
                if (options.port == 8765) {
                    return fail("参数错误：端口 8765 为保留端口（用户自有实例），"
                                "--run 不得使用，请换用其他端口");
                }
            }
            break;
        default:
            return fail("参数错误：内部模式越界（" + name + "）");
    }

    // --update 与后端开关经现有 args 协议透传给后端（前端只转发 opts.operands，不碰 roles）：
    // 追加约定 token，顺序固定为 --update 在前、后端 token 在后；do_install 从末尾循环剥离。
    if (options.mode == RunMode::cmd_install) {
        if (options.update) {
            options.operands.push_back("--update");
        }
        const char* backend_token = options.backend_cuda ? "--cuda" :
                                    options.backend_rocm ? "--rocm" :
                                    options.backend_vk ? "--vk" :
                                    options.backend_cpu ? "--cpu" : nullptr;
        if (backend_token != nullptr) {
            options.operands.push_back(backend_token);
        }
    }
    // --force 经同一 args 协议透传给后端：追加约定 token，do_search 识别后剥离并置 force。
    if (options.force && options.mode == RunMode::cmd_search) {
        options.operands.push_back("--force");
    }
    return pass(options);
}

} // namespace lingshu
