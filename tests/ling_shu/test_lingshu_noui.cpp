/// @file test_lingshu_noui.cpp
/// @brief T7：--noui/--no_ui/--no-ui 三别名解析与互斥无回归测试（debug::test 框架）
///
/// 覆盖质量门：
/// - 三别名各自解析为 no_ui=true；默认 no_ui=false；多别名并存幂等
/// - --noui 不是启动模式：可与 none/server/业务命令并存，不追加操作数 token
/// - 既有互斥矩阵无回归：--server/业务命令互斥、--port 约束、未知开关退 2
/// - 帮助文本列出三别名（只检查开关行，不触碰配置键白名单展示段）

#include <debug/test.hpp>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "cli/cli_parser.h"
#include "cli/help_text.h"

// 三别名各自统一映射 no_ui=true；无参时默认 false；多别名并存幂等。
DEBUG_TEST(lingshu_noui, three_aliases_map_to_no_ui) {
    for (const std::string alias : {"--noui", "--no_ui", "--no-ui"}) {
        const lingshu::CliParseResult r = lingshu::parse_cli({alias});
        DEBUG_EXPECT_TRUE(r.ok);
        DEBUG_EXPECT_EQ(r.exit_code, 0);
        DEBUG_EXPECT_TRUE(r.options.mode == lingshu::RunMode::none);
        DEBUG_EXPECT_TRUE(r.options.no_ui);
        DEBUG_EXPECT_TRUE(r.options.operands.empty());
    }

    const lingshu::CliParseResult multi =
        lingshu::parse_cli({"--noui", "--no_ui", "--no-ui"});
    DEBUG_EXPECT_TRUE(multi.ok);
    DEBUG_EXPECT_TRUE(multi.options.no_ui);

    const lingshu::CliParseResult plain = lingshu::parse_cli({});
    DEBUG_EXPECT_TRUE(plain.ok);
    DEBUG_EXPECT_FALSE(plain.options.no_ui);
}

// --noui 不是启动模式：可与默认模式（none）和任意既有模式并存，
// 不进 business、不追加操作数 token（区别于 --update/--force 的透传语义）。
DEBUG_TEST(lingshu_noui, coexists_with_modes_without_operands) {
    const lingshu::CliParseResult with_server =
        lingshu::parse_cli({"--server", "--noui"});
    DEBUG_EXPECT_TRUE(with_server.ok);
    DEBUG_EXPECT_TRUE(with_server.options.mode == lingshu::RunMode::server);
    DEBUG_EXPECT_TRUE(with_server.options.no_ui);

    const lingshu::CliParseResult with_list =
        lingshu::parse_cli({"--list", "--no-ui"});
    DEBUG_EXPECT_TRUE(with_list.ok);
    DEBUG_EXPECT_TRUE(with_list.options.mode == lingshu::RunMode::cmd_list);
    DEBUG_EXPECT_TRUE(with_list.options.no_ui);
    DEBUG_EXPECT_TRUE(with_list.options.operands.empty());

    const lingshu::CliParseResult with_search =
        lingshu::parse_cli({"--search", "Qwen", "--no_ui"});
    DEBUG_EXPECT_TRUE(with_search.ok);
    DEBUG_EXPECT_TRUE(with_search.options.mode == lingshu::RunMode::cmd_search);
    DEBUG_EXPECT_TRUE(with_search.options.no_ui);
    DEBUG_EXPECT_EQ(with_search.options.operands.size(), 1);
    DEBUG_EXPECT_STREQ(with_search.options.operands[0].c_str(), "Qwen");
}

// 既有互斥矩阵无回归：--server/业务命令互斥、--port 约束、未知开关退 2、
// --help 优先（--noui 与 --help 并存时帮助优先，mode=help）。
DEBUG_TEST(lingshu_noui, mutex_no_regression) {
    const lingshu::CliParseResult server_list =
        lingshu::parse_cli({"--server", "--list", "--noui"});
    DEBUG_EXPECT_FALSE(server_list.ok);
    DEBUG_EXPECT_EQ(server_list.exit_code, 2);

    const lingshu::CliParseResult list_show =
        lingshu::parse_cli({"--list", "--show", "m", "--noui"});
    DEBUG_EXPECT_FALSE(list_show.ok);
    DEBUG_EXPECT_EQ(list_show.exit_code, 2);

    // --port 仍只随 --server/--run，--noui 不解除该约束。
    const lingshu::CliParseResult port_alone =
        lingshu::parse_cli({"--port", "9000", "--noui"});
    DEBUG_EXPECT_FALSE(port_alone.ok);
    DEBUG_EXPECT_EQ(port_alone.exit_code, 2);

    const lingshu::CliParseResult typo =
        lingshu::parse_cli({"--noui-typo"});
    DEBUG_EXPECT_FALSE(typo.ok);
    DEBUG_EXPECT_EQ(typo.exit_code, 2);

    const lingshu::CliParseResult help =
        lingshu::parse_cli({"--noui", "--help"});
    DEBUG_EXPECT_TRUE(help.ok);
    DEBUG_EXPECT_TRUE(help.options.mode == lingshu::RunMode::help);
}

// 帮助文本列出三别名开关行（不校验配置键白名单展示段，避免与并发任务耦合）。
DEBUG_TEST(lingshu_noui, help_lists_all_aliases) {
    std::ostringstream captured;
    std::streambuf* const old = std::cout.rdbuf(captured.rdbuf());
    lingshu::print_help();
    std::cout.rdbuf(old);
    const std::string text = captured.str();
    DEBUG_EXPECT_TRUE(text.find("--noui") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("--no_ui") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("--no-ui") != std::string::npos);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
