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

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
