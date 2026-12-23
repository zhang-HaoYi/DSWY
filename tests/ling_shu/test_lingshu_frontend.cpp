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

// --cuda/--rocm/--vk/--cpu 四开关：仅随 --install llama 合法、彼此互斥、可与 --update 并存。
// token 顺序固定：operands = [llama, --update, 后端 token]（无 --update 则 [llama, 后端 token]）。
DEBUG_TEST(lingshu_frontend, backend_switches_parse_and_token_order) {
    const char* const switches[] = {"--cuda", "--rocm", "--vk", "--cpu"};
    for (const char* sw : switches) {
        const lingshu::CliParseResult result = lingshu::parse_cli({"--install", "llama", sw});
        DEBUG_EXPECT_TRUE(result.ok);
        DEBUG_EXPECT_EQ(result.exit_code, 0);
        DEBUG_EXPECT_TRUE(result.options.mode == lingshu::RunMode::cmd_install);
        DEBUG_EXPECT_EQ(result.options.operands.size(), std::size_t(2));
        DEBUG_EXPECT_STREQ(result.options.operands[0].c_str(), "llama");
        DEBUG_EXPECT_STREQ(result.options.operands[1].c_str(), sw);
    }
    // 与 --update 并存：--update 在前，后端 token 在后
    const lingshu::CliParseResult with_update =
        lingshu::parse_cli({"--install", "llama", "--update", "--vk"});
    DEBUG_EXPECT_TRUE(with_update.ok);
    DEBUG_EXPECT_TRUE(with_update.options.update);
    DEBUG_EXPECT_EQ(with_update.options.operands.size(), std::size_t(3));
    DEBUG_EXPECT_STREQ(with_update.options.operands[1].c_str(), "--update");
    DEBUG_EXPECT_STREQ(with_update.options.operands[2].c_str(), "--vk");
}

DEBUG_TEST(lingshu_frontend, backend_switches_mutex_and_scope) {
    // 两个及以上后端开关：退 2
    DEBUG_EXPECT_EQ(lingshu::parse_cli({"--install", "llama", "--vk", "--cpu"}).exit_code, 2);
    DEBUG_EXPECT_EQ(lingshu::parse_cli({"--install", "llama", "--cuda", "--rocm"}).exit_code, 2);
    // 单独出现 / 与非 llama 操作数 / 与其他模式并存：退 2
    DEBUG_EXPECT_EQ(lingshu::parse_cli({"--vk"}).exit_code, 2);
    DEBUG_EXPECT_EQ(lingshu::parse_cli({"--install", "Qwen", "--vk"}).exit_code, 2);
    DEBUG_EXPECT_EQ(lingshu::parse_cli({"--search", "Qwen", "--vk"}).exit_code, 2);
    DEBUG_EXPECT_EQ(lingshu::parse_cli({"--server", "--vk"}).exit_code, 2);
    // --help 优先级最高：与后端开关并存只输出帮助退 0
    const lingshu::CliParseResult with_help = lingshu::parse_cli({"--vk", "--help"});
    DEBUG_EXPECT_TRUE(with_help.ok);
    DEBUG_EXPECT_TRUE(with_help.options.mode == lingshu::RunMode::help);
}

// ===== T5：GET /api/task 协议纯函数与契约（running/done/failed/协议错/超时/非法 JSON） =====

DEBUG_TEST(lingshu_frontend, task_url_and_bearer_contract) {
    DEBUG_EXPECT_STREQ(lingshu::build_task_url(8765).c_str(),
                       "http://127.0.0.1:8765/api/task");
    DEBUG_EXPECT_STREQ(lingshu::build_task_url(9123).c_str(),
                       "http://127.0.0.1:9123/api/task");

    const std::string token = "sk-abc+/= 中文!@#$%^&*()";
    network::http::request req;
    req.set_method(network::http::method::get);
    req.set_url(lingshu::build_task_url(9123));
    req.headers["Authorization"] = "Bearer " + token;
    DEBUG_EXPECT_STREQ(req.get_header("Authorization").c_str(),
                       ("Bearer " + token).c_str());
    const std::string head = req.serialize_head();
    DEBUG_EXPECT_TRUE(head.find("GET /api/task") != std::string::npos);
    DEBUG_EXPECT_TRUE(head.find(token) != std::string::npos);
}

DEBUG_TEST(lingshu_frontend, parse_task_reply_running_and_progress) {
    const std::string body =
        R"({"code":0,"data":{"generated_at":"2026-12-22T12:00:00Z","running_models":[],)"
        R"("tasks":[{"task_id":"task-1","kind":"install","target":"llama","state":"running",)"
        R"("created_at":"c","updated_at":"u","error":"",)"
        R"("download":{"phase":"clone","source":"github","files_total":10,"files_done":3,)"
        R"("bytes_received":512,"bytes_total":1024,"percent":-1,"current_file":"a.gguf",)"
        R"("redirects":0,"hash_verified":false},)"
        R"("build":{"phase":"build","step":12,"step_total":100,"percent":12,)"
        R"("last_line":"[12/100] Building","gpu_stack":"cuda","idle_ms":0},)"
        R"("result":""}]}})";
    const lingshu::task_reply reply = lingshu::parse_task_reply(body);
    DEBUG_EXPECT_TRUE(reply.valid);
    DEBUG_EXPECT_EQ(reply.code, 0);
    DEBUG_EXPECT_STREQ(reply.generated_at.c_str(), "2026-12-22T12:00:00Z");
    DEBUG_EXPECT_EQ(reply.tasks.size(), static_cast<std::size_t>(1));

    const lingshu::task_view* view = lingshu::find_task(reply, "task-1");
    DEBUG_EXPECT_TRUE(view != nullptr);
    if (view == nullptr) {
        return;
    }
    DEBUG_EXPECT_STREQ(view->state.c_str(), "running");
    DEBUG_EXPECT_STREQ(view->target.c_str(), "llama");
    DEBUG_EXPECT_STREQ(view->error.c_str(), "");
    DEBUG_EXPECT_TRUE(view->download.present);
    DEBUG_EXPECT_STREQ(view->download.phase.c_str(), "clone");
    DEBUG_EXPECT_EQ(view->download.files_total, static_cast<long long>(10));
    DEBUG_EXPECT_EQ(view->download.files_done, static_cast<long long>(3));
    DEBUG_EXPECT_EQ(view->download.bytes_received, static_cast<long long>(512));
    DEBUG_EXPECT_EQ(view->download.bytes_total, static_cast<long long>(1024));
    DEBUG_EXPECT_EQ(view->download.percent, static_cast<long long>(-1));
    DEBUG_EXPECT_TRUE(view->build.present);
    DEBUG_EXPECT_EQ(view->build.step, static_cast<long long>(12));
    DEBUG_EXPECT_EQ(view->build.step_total, static_cast<long long>(100));
    DEBUG_EXPECT_EQ(view->build.percent, static_cast<long long>(12));
    // percent 未给时按字节折算（512/1024 = 50%）
    DEBUG_EXPECT_EQ(lingshu::download_percent(view->download), static_cast<long long>(50));
    DEBUG_EXPECT_TRUE(view->raw_json.find("task-1") != std::string::npos);
    DEBUG_EXPECT_TRUE(lingshu::find_task(reply, "missing") == nullptr);
}

DEBUG_TEST(lingshu_frontend, parse_task_reply_terminal_states) {
    const std::string done =
        R"({"code":0,"data":{"tasks":[{"task_id":"t-done","state":"succeeded",)"
        R"("result":"{\"name\":\"Qwen\"}"}]}})";
    const lingshu::task_reply done_reply = lingshu::parse_task_reply(done);
    DEBUG_EXPECT_TRUE(done_reply.valid);
    const lingshu::task_view* done_view = lingshu::find_task(done_reply, "t-done");
    DEBUG_EXPECT_TRUE(done_view != nullptr);
    if (done_view != nullptr) {
        DEBUG_EXPECT_STREQ(done_view->state.c_str(), "succeeded");
        DEBUG_EXPECT_TRUE(done_view->result.find("Qwen") != std::string::npos);
        DEBUG_EXPECT_TRUE(lingshu::task_poll_decision(done_view->state, false) == lingshu::task_poll_action::succeeded);
    }

    const std::string failed =
        R"({"code":0,"data":{"tasks":[{"task_id":"t-fail","state":"failed",)"
        R"("error":"下载失败"}]}})";
    const lingshu::task_reply fail_reply = lingshu::parse_task_reply(failed);
    DEBUG_EXPECT_TRUE(fail_reply.valid);
    const lingshu::task_view* fail_view = lingshu::find_task(fail_reply, "t-fail");
    DEBUG_EXPECT_TRUE(fail_view != nullptr);
    if (fail_view != nullptr) {
        DEBUG_EXPECT_STREQ(fail_view->error.c_str(), "下载失败");
        DEBUG_EXPECT_TRUE(lingshu::task_poll_decision(fail_view->state, false) == lingshu::task_poll_action::failed);
    }
}

DEBUG_TEST(lingshu_frontend, task_poll_decision_and_exit_code) {
    DEBUG_EXPECT_TRUE(lingshu::task_poll_decision("queued", false) == lingshu::task_poll_action::keep_polling);
    DEBUG_EXPECT_TRUE(lingshu::task_poll_decision("running", false) == lingshu::task_poll_action::keep_polling);
    DEBUG_EXPECT_TRUE(lingshu::task_poll_decision("succeeded", false) == lingshu::task_poll_action::succeeded);
    DEBUG_EXPECT_TRUE(lingshu::task_poll_decision("failed", false) == lingshu::task_poll_action::failed);
    DEBUG_EXPECT_TRUE(lingshu::task_poll_decision("canceled", false) == lingshu::task_poll_action::failed);
    DEBUG_EXPECT_TRUE(lingshu::task_poll_decision("unknown", false) == lingshu::task_poll_action::aborted);
    // 40 分钟预算耗尽：即便任务仍在 running 也停止轮询
    DEBUG_EXPECT_TRUE(lingshu::task_poll_decision("running", true) == lingshu::task_poll_action::aborted);

    lingshu::task_reply reply;
    reply.valid = true;
    reply.code = 0;
    DEBUG_EXPECT_EQ(lingshu::task_reply_exit_code(200, reply), 0);
    reply.code = 7;
    DEBUG_EXPECT_EQ(lingshu::task_reply_exit_code(200, reply), 7);
    reply.code = -1;
    DEBUG_EXPECT_EQ(lingshu::task_reply_exit_code(200, reply), 3);
    lingshu::task_reply invalid;
    DEBUG_EXPECT_EQ(lingshu::task_reply_exit_code(200, invalid), 3);
    DEBUG_EXPECT_EQ(lingshu::task_reply_exit_code(401, reply), 3);
}

DEBUG_TEST(lingshu_frontend, task_reply_protocol_and_json_fault_tolerance) {
    DEBUG_EXPECT_FALSE(lingshu::parse_task_reply("not json").valid);
    DEBUG_EXPECT_FALSE(lingshu::parse_task_reply("[]").valid);
    DEBUG_EXPECT_FALSE(lingshu::parse_task_reply(R"({"data":1})").valid);
    DEBUG_EXPECT_FALSE(lingshu::parse_task_reply(R"({"code":"0"})").valid);

    // code!=0 走人读原因；data 缺对象不崩
    const lingshu::task_reply denied = lingshu::parse_task_reply(
        R"({"code":401,"error":"unauthorized"})");
    DEBUG_EXPECT_TRUE(denied.valid);
    DEBUG_EXPECT_EQ(denied.code, 401);
    DEBUG_EXPECT_STREQ(denied.error.c_str(), "unauthorized");
    const lingshu::task_reply no_data = lingshu::parse_task_reply(R"({"code":0})");
    DEBUG_EXPECT_TRUE(no_data.valid);
    DEBUG_EXPECT_TRUE(no_data.tasks.empty());

    // tasks 元素非对象跳过；字段非数字/非字符串按默认回退，不崩
    const lingshu::task_reply sparse = lingshu::parse_task_reply(
        R"({"code":0,"data":{"tasks":[1,"x",{"task_id":7,"state":123,"download":5}]}})");
    DEBUG_EXPECT_TRUE(sparse.valid);
    DEBUG_EXPECT_EQ(sparse.tasks.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_STREQ(sparse.tasks[0].task_id.c_str(), "");
    DEBUG_EXPECT_STREQ(sparse.tasks[0].state.c_str(), "");
    DEBUG_EXPECT_FALSE(sparse.tasks[0].download.present);
    DEBUG_EXPECT_EQ(lingshu::download_percent(sparse.tasks[0].download),
                    static_cast<long long>(-1));

    const parser::json::json_value non_object(42.0);
    const lingshu::task_download_progress bad = lingshu::parse_download_progress(non_object);
    DEBUG_EXPECT_FALSE(bad.present);
    DEBUG_EXPECT_EQ(bad.bytes_total, static_cast<long long>(-1));

    DEBUG_EXPECT_STREQ(lingshu::install_task_id(R"({"task_id":"task-9"})").c_str(), "task-9");
    DEBUG_EXPECT_STREQ(lingshu::install_task_id("not json").c_str(), "");
    DEBUG_EXPECT_STREQ(lingshu::install_task_id(R"({"name":"Qwen"})").c_str(), "");
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
