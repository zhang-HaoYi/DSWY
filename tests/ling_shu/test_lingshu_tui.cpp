/// @file test_lingshu_tui.cpp
/// @brief T3：--TUI/--tui 解析进 tui 模式、互斥退 2 口径与帮助文本（debug::test 框架）
///
/// 覆盖质量门：
/// - 两别名各自解析为 RunMode::tui 且 CliOptions.tui 置位；两别名并存幂等
/// - 互斥：与 --server/--stop/#3-#8/--run 任一并存按参数矛盾退 2
/// - --port 不随 --TUI（沿用现规则退 2）；--TUI 不接受位置操作数
/// - 未识别的 tui 变体退 2；--help 优先级最高
/// - 帮助文本列出 --TUI 与 --tui；mode_switch_name(RunMode::tui) 为 --TUI
/// - 端口口径复用 frontend_protocol 的 launcher_resolve_port（inline 三档）
///
/// TUI 主循环本身不做自动化 UI 验收（无控制台环境），人工验证见检查点。

#include <debug/test.hpp>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "cli/cli_parser.h"
#include "cli/help_text.h"
#include "roles/frontend_protocol.h"

namespace {

/// 断言一次解析成功且落在 tui 模式（别名等价性共用）
void expect_tui_mode(const lingshu::CliParseResult& r, const std::string& input) {
    DEBUG_EXPECT_TRUE(r.ok);
    DEBUG_EXPECT_EQ(r.exit_code, 0);
    DEBUG_EXPECT_TRUE(r.options.mode == lingshu::RunMode::tui);
    DEBUG_EXPECT_TRUE(r.options.tui);
    DEBUG_EXPECT_TRUE(r.options.operands.empty());
    DEBUG_EXPECT_TRUE(r.options.port == 0);
    (void)input;
}

} // namespace

// 两别名各自解析进 tui 模式；并存幂等；无参默认不置位。
DEBUG_TEST(lingshu_tui, aliases_parse_to_tui_mode) {
    expect_tui_mode(lingshu::parse_cli({"--TUI"}), "--TUI");
    expect_tui_mode(lingshu::parse_cli({"--tui"}), "--tui");

    const lingshu::CliParseResult both = lingshu::parse_cli({"--TUI", "--tui"});
    expect_tui_mode(both, "--TUI --tui");

    const lingshu::CliParseResult plain = lingshu::parse_cli({});
    DEBUG_EXPECT_TRUE(plain.ok);
    DEBUG_EXPECT_TRUE(plain.options.mode == lingshu::RunMode::none);
    DEBUG_EXPECT_FALSE(plain.options.tui);
}

// 互斥：--TUI 与 --server 及全部业务命令（--stop/#3-#8/--run）任一并存退 2。
DEBUG_TEST(lingshu_tui, mutex_with_server_and_business_commands) {
    const std::vector<std::vector<std::string>> conflicts = {
        {"--TUI", "--task"},
        {"--TUI", "--server"},
        {"--tui", "--server"},
        {"--TUI", "--stop"},
        {"--TUI", "--list"},
        {"--TUI", "--set", "port=9000"},
        {"--TUI", "--llama"},
        {"--TUI", "--search", "Qwen"},
        {"--TUI", "--install", "Qwen"},
        {"--TUI", "--show", "Qwen"},
        {"--TUI", "--run", "Qwen"},
    };
    for (const std::vector<std::string>& args : conflicts) {
        const lingshu::CliParseResult r = lingshu::parse_cli(args);
        DEBUG_EXPECT_FALSE(r.ok);
        DEBUG_EXPECT_EQ(r.exit_code, 2);
    }

    // 反向无回归：既有互斥口径不受 --TUI 影响
    DEBUG_EXPECT_FALSE(lingshu::parse_cli({"--server", "--list"}).ok);
    DEBUG_EXPECT_FALSE(lingshu::parse_cli({"--list", "--show", "m"}).ok);
}

// --port 不随 --TUI（沿用「--port 只随 --server/--run」现规则退 2）；
// --TUI 不接受位置操作数；未识别的 tui 变体退 2；--help 优先级最高。
DEBUG_TEST(lingshu_tui, port_operand_and_unknown_rules) {
    const lingshu::CliParseResult port = lingshu::parse_cli({"--TUI", "--port", "9000"});
    DEBUG_EXPECT_FALSE(port.ok);
    DEBUG_EXPECT_EQ(port.exit_code, 2);

    const lingshu::CliParseResult operand = lingshu::parse_cli({"--TUI", "extra"});
    DEBUG_EXPECT_FALSE(operand.ok);
    DEBUG_EXPECT_EQ(operand.exit_code, 2);

    const lingshu::CliParseResult typo = lingshu::parse_cli({"--tui-typo"});
    DEBUG_EXPECT_FALSE(typo.ok);
    DEBUG_EXPECT_EQ(typo.exit_code, 2);

    // 大小写敏感：未登记的 --Tui 仍是未知开关
    const lingshu::CliParseResult mixed = lingshu::parse_cli({"--Tui"});
    DEBUG_EXPECT_FALSE(mixed.ok);
    DEBUG_EXPECT_EQ(mixed.exit_code, 2);

    const lingshu::CliParseResult help = lingshu::parse_cli({"--TUI", "--help"});
    DEBUG_EXPECT_TRUE(help.ok);
    DEBUG_EXPECT_TRUE(help.options.mode == lingshu::RunMode::help);
}

// 帮助文本列出两别名与用法行；mode_switch_name 指向规范拼写 --TUI。
DEBUG_TEST(lingshu_tui, help_lists_tui_switches) {
    std::ostringstream captured;
    std::streambuf* const old = std::cout.rdbuf(captured.rdbuf());
    lingshu::print_help();
    std::cout.rdbuf(old);
    const std::string text = captured.str();

    DEBUG_EXPECT_TRUE(text.find("--TUI") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("--tui") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("ling_shu --TUI|--tui") != std::string::npos);

    DEBUG_EXPECT_STREQ(lingshu::mode_switch_name(lingshu::RunMode::tui), "--TUI");
    // tui 不是后端业务命令：不经 /api/command 路由
    DEBUG_EXPECT_STREQ(lingshu::mode_command_name(lingshu::RunMode::tui), "");
}

// 端口口径复用：role_tui 与 run_launcher 共用 launcher_resolve_port 三档
// （ctl 端口 > config 端口 > 默认 8765），这里钉住同一 inline 纯函数。
DEBUG_TEST(lingshu_tui, port_resolution_reuses_launcher_rule) {
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(true, 9123, 8765), 9123);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(false, 9123, 8766), 8766);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(false, 0, 0), 8765);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(false, 0, 70000), 8765);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(true, 0, 9001), 9001);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
