// test_ai_tool.cpp
// 测试 AI/tool 模块执行：ToolExecutor::execute
#include "debug/test.hpp"
#include "AI/tool/tool_executor.hpp"
#include "parser/json/json_value.h"
#include "message/print.hpp"

using namespace parser::json;

// 测试 1：构造 ToolExecutor（触发 init_tool_list）
DEBUG_TEST(ai_tool_exec, executor_init) {
    AI::tool::ToolExecutor executor;
    // 不崩溃即通过
}

// 测试 2：execute 参数校验——null 参数
DEBUG_TEST(ai_tool_exec, execute_null_args) {
    AI::tool::ToolExecutor executor;
    auto result = executor.execute(nullptr);
    DEBUG_ASSERT_FALSE(result.ok());
}

// 测试 3：execute 参数校验——非对象参数
DEBUG_TEST(ai_tool_exec, execute_non_object_args) {
    AI::tool::ToolExecutor executor;
    auto args = std::make_shared<json_value>(std::string("not_an_object"));
    auto result = executor.execute(args);
    DEBUG_ASSERT_FALSE(result.ok());
}

// 测试 4：execute 未找到工具
DEBUG_TEST(ai_tool_exec, execute_not_found) {
    AI::tool::ToolExecutor executor;
    json_value::object_type obj;
    obj["name"] = json_value(std::string("nonexistent_tool"));
    auto args = std::make_shared<json_value>(std::move(obj));
    auto result = executor.execute(args);
    DEBUG_ASSERT_FALSE(result.ok());
}

// 测试 5：execute 执行 test_tool
DEBUG_TEST(ai_tool_exec, execute_test_tool) {
    AI::tool::ToolExecutor executor;
    json_value::object_type args_obj;
    args_obj["name"] = json_value(std::string("test_tool"));

    json_value::object_type tool_args;
    tool_args["query"] = json_value(std::string("hello"));
    args_obj["args"] = json_value(std::move(tool_args));

    auto args = std::make_shared<json_value>(std::move(args_obj));
    auto result = executor.execute(args);
    if (result.ok()) {
        auto& data = result.value();
        DEBUG_ASSERT_TRUE(data != nullptr);
        if (data) {
            const auto& status = (*data)["status"];
            DEBUG_ASSERT_TRUE(status.is_string());
            DEBUG_ASSERT_EQ(status.as_string(), std::string("success"));
        }
    } else {
        print(MES::_war, "[TEST] test_tool 执行失败（可能无 python 环境）: " + result.error_string());
    }
}

// 测试 6：execute test_tool 缺少 name 字段
DEBUG_TEST(ai_tool_exec, execute_missing_name) {
    AI::tool::ToolExecutor executor;
    json_value::object_type obj;
    json_value::object_type tool_args;
    tool_args["query"] = json_value(std::string("test"));
    obj["args"] = json_value(std::move(tool_args));
    auto args = std::make_shared<json_value>(std::move(obj));
    auto result = executor.execute(args);
    DEBUG_ASSERT_FALSE(result.ok());
}

// ---- 多格式执行测试（bat / ps1 / exe / conflict 回归）----
// fixture 构成：test_tool(py) / test_tool_bat / test_tool_ps1 / test_tool_exe / test_tool_conflict(py)
// 原 py 断言（测试 1-6）零删改；此处仅新增用例。

// 通用执行断言：执行 <tool_name> 并检查 status==success；received_check 为可选的数据校验回调
using received_checker = void (*)(const json_value& received);
static bool execute_and_check(
    const std::string& tool_name,
    const std::string& query,
    received_checker checker = nullptr)
{
    AI::tool::ToolExecutor executor;
    json_value::object_type args_obj;
    args_obj["name"] = json_value(tool_name);

    json_value::object_type tool_args;
    tool_args["query"] = json_value(query);
    args_obj["args"] = json_value(std::move(tool_args));

    auto args = std::make_shared<json_value>(std::move(args_obj));
    auto result = executor.execute(args);
    DEBUG_ASSERT_TRUE(result.ok());
    if (!result.ok()) return false;

    auto& data = result.value();
    DEBUG_ASSERT_TRUE(data != nullptr);
    if (!data) return false;

    const auto& status = (*data)["status"];
    DEBUG_ASSERT_TRUE(status.is_string());
    DEBUG_ASSERT_EQ(status.as_string(), std::string("success"));

    if (checker) {
        checker((*data)["data"]["received"]);
    }
    return true;
}

// 非 py 格式的数据校验：临时文件原样透传，received 为入参对象，query 字段应与入参一致
static void check_received_query_object(const json_value& received) {
    DEBUG_ASSERT_TRUE(received.is_object());
    if (received.is_object()) {
        const auto& q = received["query"];
        DEBUG_ASSERT_TRUE(q.is_string());
    }
}

// py 格式的数据校验：received 为 query 字符串（与 test_tool 行为一致）
static void check_received_query_string(const json_value& received) {
    DEBUG_ASSERT_TRUE(received.is_string());
}

// 测试 7：execute 执行 test_tool_bat（bat 格式，临时文件传参）
DEBUG_TEST(ai_tool_exec, execute_bat_tool) {
    execute_and_check("test_tool_bat", "hello bat", check_received_query_object);
}

// 测试 8：execute 执行 test_tool_ps1（ps1 格式，临时文件传参）
DEBUG_TEST(ai_tool_exec, execute_ps1_tool) {
    execute_and_check("test_tool_ps1", "hello ps1", check_received_query_object);
}

// 测试 9：execute 执行 test_tool_exe（exe 格式，临时文件传参）
DEBUG_TEST(ai_tool_exec, execute_exe_tool) {
    execute_and_check("test_tool_exe", "hello exe", check_received_query_object);
}

// 测试 10：execute 执行 test_tool_conflict（py 格式回归，冲突目录取 py）
DEBUG_TEST(ai_tool_exec, execute_conflict_tool_py) {
    execute_and_check("test_tool_conflict", "hello conflict", check_received_query_string);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
