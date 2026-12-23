/// @file test_lingshu_task_cmd.cpp
/// @brief --task 一次性任务列表查询测试（debug::test 框架）
///
/// 覆盖：
/// - --task 解析为 RunMode::cmd_task，mode_switch_name/mode_command_name 口径
/// - 不接受操作数/--port/--update/--force/--vk/--cpu 等附加限定
/// - 与 --server/--stop/#3-#8/--run/--TUI 互斥退 2，--task --help 退 0
/// - 帮助文本含 --task 与互斥规则 12
/// - parse_task_reply 对 running_models 与 tasks 的解析与容错
/// - format_task_snapshot 对多任务/空任务/非法 JSON 的展示与占位
///
/// C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。

#include <debug/test.hpp>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "cli/cli_parser.h"
#include "cli/help_text.h"
#include "parser/json/json_value.h"
#include "roles/frontend_protocol.h"
#include "roles/reply_format.h"

namespace {

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

} // namespace

DEBUG_TEST(lingshu_task_cmd, parse_and_mode_names) {
    const lingshu::CliParseResult r = lingshu::parse_cli({"--task"});
    DEBUG_EXPECT_TRUE(r.ok);
    DEBUG_EXPECT_EQ(r.exit_code, 0);
    DEBUG_EXPECT_TRUE(r.options.mode == lingshu::RunMode::cmd_task);
    DEBUG_EXPECT_TRUE(r.options.operands.empty());
    DEBUG_EXPECT_EQ(r.options.port, 0);
    DEBUG_EXPECT_FALSE(r.options.update);
    DEBUG_EXPECT_FALSE(r.options.force);
    DEBUG_EXPECT_FALSE(r.options.backend_vk);

    // --noui 三别名只修饰前端启动器 UI 门，不进 business，与 --task 并存无效果（既有口径不变）
    const lingshu::CliParseResult with_noui = lingshu::parse_cli({"--task", "--noui"});
    DEBUG_EXPECT_TRUE(with_noui.ok);
    DEBUG_EXPECT_TRUE(with_noui.options.mode == lingshu::RunMode::cmd_task);
    DEBUG_EXPECT_TRUE(with_noui.options.no_ui);

    DEBUG_EXPECT_STREQ(lingshu::mode_switch_name(lingshu::RunMode::cmd_task), "--task");
    DEBUG_EXPECT_STREQ(lingshu::mode_command_name(lingshu::RunMode::cmd_task), "");
}

DEBUG_TEST(lingshu_task_cmd, rejects_operands_port_and_qualifiers) {
    const std::vector<std::vector<std::string>> invalid = {
        {"--task", "Qwen"},
        {"--task", "--port", "9000"},
        {"--task", "--update"},
        {"--task", "--force"},
        {"--task", "--vk"},
        {"--task", "--cpu"},
        {"--task", "--cuda"},
        {"--task", "--rocm"},
    };
    for (const std::vector<std::string>& args : invalid) {
        const lingshu::CliParseResult r = lingshu::parse_cli(args);
        DEBUG_EXPECT_FALSE(r.ok);
        DEBUG_EXPECT_EQ(r.exit_code, 2);
    }
}

DEBUG_TEST(lingshu_task_cmd, mutex_with_all_other_modes_and_help_priority) {
    const std::vector<std::vector<std::string>> conflicts = {
        {"--task", "--server"},
        {"--server", "--task"},
        {"--task", "--stop"},
        {"--task", "--list"},
        {"--task", "--set", "port=9000"},
        {"--task", "--llama"},
        {"--task", "--search", "Qwen"},
        {"--task", "--install", "Qwen"},
        {"--task", "--show", "Qwen"},
        {"--task", "--run", "Qwen"},
        {"--task", "--TUI"},
        {"--tui", "--task"},
    };
    for (const std::vector<std::string>& args : conflicts) {
        const lingshu::CliParseResult r = lingshu::parse_cli(args);
        DEBUG_EXPECT_FALSE(r.ok);
        DEBUG_EXPECT_EQ(r.exit_code, 2);
    }

    const lingshu::CliParseResult help = lingshu::parse_cli({"--task", "--help"});
    DEBUG_EXPECT_TRUE(help.ok);
    DEBUG_EXPECT_TRUE(help.options.mode == lingshu::RunMode::help);
}

DEBUG_TEST(lingshu_task_cmd, help_lists_task_and_rule_12) {
    std::ostringstream captured;
    std::streambuf* const old = std::cout.rdbuf(captured.rdbuf());
    lingshu::print_help();
    std::cout.rdbuf(old);
    const std::string text = captured.str();

    DEBUG_EXPECT_TRUE(contains(text, "ling_shu --task"));
    DEBUG_EXPECT_TRUE(contains(text, "任务查询"));
    DEBUG_EXPECT_TRUE(contains(text, "12. --task"));
    DEBUG_EXPECT_TRUE(contains(text, "单次 GET"));
}

DEBUG_TEST(lingshu_task_cmd, parse_reply_with_running_models_and_tasks) {
    const lingshu::task_reply reply = lingshu::parse_task_reply(
        R"({"code":0,"data":{"generated_at":"2026-12-23T10:00:00Z",)"
        R"("running_models":[{"model":"Qwen/Qwen2.5","state":"running","port":8081,)"
        R"("pid":4321,"last_access_at":"2026-12-23T09:58:00Z","idle_seconds":120}],)"
        R"("tasks":[{"task_id":"t-1","kind":"install","target":"llama","state":"running",)"
        R"("download":{"phase":"clone","percent":40}},)"
        R"({"task_id":"t-2","kind":"install","target":"Qwen","state":"succeeded"}]}})");
    const std::string out = lingshu::format_task_snapshot(reply);
    DEBUG_EXPECT_TRUE(contains(out, "任务快照："));
    DEBUG_EXPECT_TRUE(contains(out, "2026-12-23T10:00:00Z"));
    DEBUG_EXPECT_TRUE(contains(out, "运行中模型数"));
    DEBUG_EXPECT_TRUE(contains(out, "任务数"));
    DEBUG_EXPECT_TRUE(contains(out, "运行中模型："));
    DEBUG_EXPECT_TRUE(contains(out, "Qwen/Qwen2.5"));
    DEBUG_EXPECT_TRUE(contains(out, "8081"));
    DEBUG_EXPECT_TRUE(contains(out, "4321"));
    DEBUG_EXPECT_TRUE(contains(out, "120.0"));
    DEBUG_EXPECT_FALSE(contains(out, "run-"));
    DEBUG_EXPECT_TRUE(contains(out, "任务列表："));
    DEBUG_EXPECT_TRUE(contains(out, "t-1"));
    DEBUG_EXPECT_TRUE(contains(out, "克隆仓库"));
    DEBUG_EXPECT_TRUE(contains(out, "40%"));
    DEBUG_EXPECT_TRUE(contains(out, "t-2"));
    DEBUG_EXPECT_TRUE(contains(out, "完成"));
}

DEBUG_TEST(lingshu_task_cmd, snapshot_display_empty_and_invalid) {
    const lingshu::task_reply empty = lingshu::parse_task_reply(
        R"({"code":0,"data":{"running_models":[],"tasks":[]}})");
    const std::string empty_out = lingshu::format_task_snapshot(empty);
    DEBUG_EXPECT_TRUE(contains(empty_out, "当前无任务"));
    DEBUG_EXPECT_TRUE(contains(empty_out, "（无）"));

    const lingshu::task_reply invalid;
    const std::string bad_out = lingshu::format_task_snapshot(invalid);
    DEBUG_EXPECT_TRUE(contains(bad_out, "任务快照："));
    DEBUG_EXPECT_TRUE(contains(bad_out, "-"));
    DEBUG_EXPECT_TRUE(contains(bad_out, "当前无任务"));

    // 单条任务 raw_json 损坏时由 format_task_progress 占位，不抛出
    lingshu::task_reply broken_task;
    broken_task.valid = true;
    broken_task.generated_at = "t";
    lingshu::task_view view;
    view.raw_json = "{truncated";
    broken_task.tasks.push_back(view);
    const std::string broken_out = lingshu::format_task_snapshot(broken_task);
    DEBUG_EXPECT_TRUE(contains(broken_out, "任务进度："));
    DEBUG_EXPECT_TRUE(contains(broken_out, "-"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
