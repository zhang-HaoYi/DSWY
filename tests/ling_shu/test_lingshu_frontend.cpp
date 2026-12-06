/// @file test_lingshu_frontend.cpp
/// @brief 灵枢前端启动器/转发协议层单元测试（debug::test 框架）
///
/// 覆盖 T7 质量门的可测点：
/// - 端口口径 launcher_resolve_port（ctl 端口 > config 端口 > 默认 8765）
/// - 请求体组装 build_command_payload（cmd 字段 + args 数组，含特殊字符操作数）
/// - 响应解析 parse_command_reply（成功 data / 失败 error / 非法体）
/// - 退出码映射 command_reply_exit_code（0 成功 / 业务码透传 / 不可达 3）
/// - Bearer 令牌原始头值保留（TryAddWithoutValidation 等价：特殊字符不编码不校验）
/// - --stop 解析与互斥（cmd_stop 落位 / 与 --server 并存 2 / 与业务命令并存 2 /
///   操作数拒绝 / --help 优先）
///
/// C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。

#include <debug/test.hpp>

#include <string>
#include <vector>

#include "network/api/http_client.hpp"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头
#include "cli/cli_parser.h"
#include "roles/frontend_protocol.h"
#include "roles/role_launcher.h"

// 端口口径：ctl 有效优先；无效/越界回落 config；config 越界回默认 8765。
DEBUG_TEST(lingshu_frontend, resolve_port_priority) {
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(true, 9123, 8765), 9123);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(false, 9123, 8766), 8766);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(false, 0, 8765), 8765);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(false, 0, 70000), 8765);
    DEBUG_EXPECT_EQ(lingshu::launcher_resolve_port(false, 0, 0), 8765);
}

// 请求体组装：cmd 与 args 落位正确；无参数时 args 为空数组；中文与特殊字符原样进入 JSON。
DEBUG_TEST(lingshu_frontend, build_command_payload_shape) {
    const std::string body = lingshu::build_command_payload("set", {"k=v", "名=中文"});
    const parser::json::json_value root = parser::json::json_value::parse(body);
    DEBUG_EXPECT_TRUE(root.is_object());
    DEBUG_EXPECT_STREQ(root["cmd"].as_string().c_str(), "set");
    DEBUG_EXPECT_TRUE(root["args"].is_array());
    DEBUG_EXPECT_EQ(root["args"].size(), 2);
    DEBUG_EXPECT_STREQ(root["args"][0].as_string().c_str(), "k=v");
    DEBUG_EXPECT_STREQ(root["args"][1].as_string().c_str(), "名=中文");

    const std::string no_args = lingshu::build_command_payload("list", {});
    const parser::json::json_value empty = parser::json::json_value::parse(no_args);
    DEBUG_EXPECT_TRUE(empty["args"].is_array());
    DEBUG_EXPECT_EQ(empty["args"].size(), 0);
}

// 响应解析：成功 data 为 JSON 文本；失败 error 为人读串；非法体/缺 code 一律 valid=false。
DEBUG_TEST(lingshu_frontend, parse_command_reply_success_and_error) {
    const lingshu::command_reply ok =
        lingshu::parse_command_reply("{\"code\":0,\"data\":{\"models\":[\"a\",\"b\"]}}");
    DEBUG_EXPECT_TRUE(ok.valid);
    DEBUG_EXPECT_EQ(ok.code, 0);
    DEBUG_EXPECT_TRUE(ok.data.find("\"models\"") != std::string::npos);

    const lingshu::command_reply fail =
        lingshu::parse_command_reply("{\"code\":7,\"error\":\"未找到模型\"}");
    DEBUG_EXPECT_TRUE(fail.valid);
    DEBUG_EXPECT_EQ(fail.code, 7);
    DEBUG_EXPECT_STREQ(fail.error.c_str(), "未找到模型");

    DEBUG_EXPECT_FALSE(lingshu::parse_command_reply("not json").valid);
    DEBUG_EXPECT_FALSE(lingshu::parse_command_reply("[]").valid);
    DEBUG_EXPECT_FALSE(lingshu::parse_command_reply("{\"data\":1}").valid);
    DEBUG_EXPECT_FALSE(lingshu::parse_command_reply("{\"code\":\"0\"}").valid);
}

// 退出码映射：HTTP 非 200 / 非法体 -> 3；code 0 -> 0；业务码 >=1 透传；负码 -> 3。
DEBUG_TEST(lingshu_frontend, exit_code_mapping) {
    lingshu::command_reply ok;
    ok.valid = true;
    ok.code = 0;
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(200, ok), 0);

    lingshu::command_reply business;
    business.valid = true;
    business.code = 12;
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(200, business), 12);
    business.code = 1;
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(200, business), 1);

    lingshu::command_reply negative;
    negative.valid = true;
    negative.code = -1;
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(200, negative), 3);

    lingshu::command_reply invalid;
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(200, invalid), 3);
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(0, ok), 3);
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(401, ok), 3);
    DEBUG_EXPECT_EQ(lingshu::command_reply_exit_code(500, ok), 3);
}

// Bearer 原始头值保留：含空格/斜杠/加号/中文的令牌原样落头，不编码不校验。
// 这是 C++ 侧对 .NET TryAddWithoutValidation 的等价保证（库 set_header 直接赋值）。
DEBUG_TEST(lingshu_frontend, bearer_header_raw_value) {
    const std::string token = "sk-abc+/= 中文!@#$%^&*()";
    network::http::request req;
    req.set_json("{}");
    req.headers["Authorization"] = "Bearer " + token;
    DEBUG_EXPECT_STREQ(req.get_header("Authorization").c_str(),
                       ("Bearer " + token).c_str());
    // 序列化后的头值也应原样出现（不做 URL 编码）
    DEBUG_EXPECT_TRUE(req.serialize_head().find(token) != std::string::npos);
}

// --stop 解析与互斥（用户裁定追加，偏差台账：原方案 §3「不加 --stop」被推翻）：
// 单独出现落 cmd_stop 无操作数；与 --server 并存退出 2；与业务命令并存退出 2；
// 带操作数退出 2；与 --help 并存 --help 优先。
DEBUG_TEST(lingshu_frontend, stop_mode_parse_and_mutex) {
    const lingshu::CliParseResult alone = lingshu::parse_cli({"--stop"});
    DEBUG_EXPECT_TRUE(alone.ok);
    DEBUG_EXPECT_TRUE(alone.options.mode == lingshu::RunMode::cmd_stop);
    DEBUG_EXPECT_TRUE(alone.options.operands.empty());

    const lingshu::CliParseResult with_server =
        lingshu::parse_cli({"--server", "--stop"});
    DEBUG_EXPECT_FALSE(with_server.ok);
    DEBUG_EXPECT_EQ(with_server.exit_code, 2);

    const lingshu::CliParseResult with_server_rev =
        lingshu::parse_cli({"--stop", "--server"});
    DEBUG_EXPECT_FALSE(with_server_rev.ok);
    DEBUG_EXPECT_EQ(with_server_rev.exit_code, 2);

    const lingshu::CliParseResult with_list = lingshu::parse_cli({"--stop", "--list"});
    DEBUG_EXPECT_FALSE(with_list.ok);
    DEBUG_EXPECT_EQ(with_list.exit_code, 2);

    const lingshu::CliParseResult with_operand = lingshu::parse_cli({"--stop", "extra"});
    DEBUG_EXPECT_FALSE(with_operand.ok);
    DEBUG_EXPECT_EQ(with_operand.exit_code, 2);

    const lingshu::CliParseResult with_help = lingshu::parse_cli({"--stop", "--help"});
    DEBUG_EXPECT_TRUE(with_help.ok);
    DEBUG_EXPECT_TRUE(with_help.options.mode == lingshu::RunMode::help);
}

// --force 解析与互斥（T3：--search 附加限定参数）：单独出现退 2；
// 与 --search <关键字> 并存退 0 且 token 透传到 operands 末尾；
// 与其他模式 / --server 并存退 2；--help 优先。
DEBUG_TEST(lingshu_frontend, force_search_parse_and_mutex) {
    const lingshu::CliParseResult alone = lingshu::parse_cli({"--force"});
    DEBUG_EXPECT_FALSE(alone.ok);
    DEBUG_EXPECT_EQ(alone.exit_code, 2);

    const lingshu::CliParseResult with_search =
        lingshu::parse_cli({"--search", "Qwen", "--force"});
    DEBUG_EXPECT_TRUE(with_search.ok);
    DEBUG_EXPECT_EQ(with_search.exit_code, 0);
    DEBUG_EXPECT_TRUE(with_search.options.mode == lingshu::RunMode::cmd_search);
    DEBUG_EXPECT_TRUE(with_search.options.force);
    DEBUG_EXPECT_EQ(with_search.options.operands.size(), 2);
    DEBUG_EXPECT_STREQ(with_search.options.operands[0].c_str(), "Qwen");
    DEBUG_EXPECT_STREQ(with_search.options.operands[1].c_str(), "--force");

    const lingshu::CliParseResult with_list = lingshu::parse_cli({"--force", "--list"});
    DEBUG_EXPECT_FALSE(with_list.ok);
    DEBUG_EXPECT_EQ(with_list.exit_code, 2);

    const lingshu::CliParseResult with_server = lingshu::parse_cli({"--force", "--server"});
    DEBUG_EXPECT_FALSE(with_server.ok);
    DEBUG_EXPECT_EQ(with_server.exit_code, 2);

    const lingshu::CliParseResult with_help =
        lingshu::parse_cli({"--force", "--help"});
    DEBUG_EXPECT_TRUE(with_help.ok);
    DEBUG_EXPECT_TRUE(with_help.options.mode == lingshu::RunMode::help);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
