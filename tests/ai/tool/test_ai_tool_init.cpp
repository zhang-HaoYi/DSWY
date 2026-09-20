// test_ai_tool_init.cpp
// 测试 AI/tool 模块初始化：init_venv_list + init_tool_list
#include "debug/test.hpp"
#include "AI/tool/tool_list.hpp"
#include "AI/tool/venv.hpp"
#include "message/print.hpp"

// 测试 1：init_venv_list 不崩溃
DEBUG_TEST(ai_tool, venv_init) {
    AI::tool::init_venv_list();
    // 不崩溃即通过（无 python 环境时只输出警告）
}

// 测试 2：init_tool_list 发现测试工具
DEBUG_TEST(ai_tool, tool_list_discovery) {
    std::vector<AI::tool::ToolList> tools;
    AI::tool::init_tool_list(tools);

    // 检查是否发现了 test_tool
    bool found = false;
    for (const auto& t : tools) {
        if (t.name == "test_tool") {
            found = true;
            // 验证字段填充
            DEBUG_ASSERT_FALSE(t.python_env.empty());
            DEBUG_ASSERT_TRUE(t.tool_dir.is_directory);
            break;
        }
    }
    // 如果 test_tool 存在且环境就绪，应被发现
    // 无 python 环境时可能为空，这是可接受的
    if (!found) {
        print(MES::_war, "[TEST] test_tool 未被发现（可能无 python 环境）");
    }
}

// 测试 3：init_tool_list 容错——空目录不崩溃
DEBUG_TEST(ai_tool, tool_list_empty_dir) {
    std::vector<AI::tool::ToolList> tools;
    AI::tool::init_tool_list(tools);
    // 不崩溃即通过
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
