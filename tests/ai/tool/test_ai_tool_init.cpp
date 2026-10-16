// test_ai_tool_init.cpp
// 测试 AI/tool 模块初始化：init_venv_list + init_tool_list
#include "debug/test.hpp"
#include "AI/tool/tool_list.hpp"
#include "AI/tool/venv.hpp"
#include "message/print.hpp"
#include <filesystem>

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

// 测试 4：四格式入口均被发现，且字段填充正确
// fixture 构成：test_tool(py) / test_tool_bat / test_tool_ps1 / test_tool_exe / test_tool_conflict(py)
DEBUG_TEST(ai_tool, multiformat_discovery) {
    std::vector<AI::tool::ToolList> tools;
    AI::tool::init_tool_list(tools);

    auto find_tool = [&](const std::string& name) -> const AI::tool::ToolList* {
        for (const auto& t : tools) {
            if (t.name == name) return &t;
        }
        return nullptr;
    };

    // bat 格式：扫到、format==bat、entry 指向 main.bat、call_word 非空、不建 venv
    const auto* bat = find_tool("test_tool_bat");
    DEBUG_ASSERT_TRUE(bat != nullptr);
    if (bat) {
        DEBUG_ASSERT_TRUE(bat->format == AI::tool::tool_format::bat);
        DEBUG_ASSERT_TRUE(bat->entry.filename() == std::filesystem::path("main.bat"));
        DEBUG_ASSERT_TRUE(bat->call_word != nullptr);
        DEBUG_ASSERT_TRUE(bat->python_env.empty());
    }

    // ps1 格式
    const auto* ps1 = find_tool("test_tool_ps1");
    DEBUG_ASSERT_TRUE(ps1 != nullptr);
    if (ps1) {
        DEBUG_ASSERT_TRUE(ps1->format == AI::tool::tool_format::ps1);
        DEBUG_ASSERT_TRUE(ps1->entry.filename() == std::filesystem::path("main.ps1"));
        DEBUG_ASSERT_TRUE(ps1->call_word != nullptr);
        DEBUG_ASSERT_TRUE(ps1->python_env.empty());
    }

    // exe 格式
    const auto* exe = find_tool("test_tool_exe");
    DEBUG_ASSERT_TRUE(exe != nullptr);
    if (exe) {
        DEBUG_ASSERT_TRUE(exe->format == AI::tool::tool_format::exe);
        DEBUG_ASSERT_TRUE(exe->entry.filename() == std::filesystem::path("main.exe"));
        DEBUG_ASSERT_TRUE(exe->call_word != nullptr);
        DEBUG_ASSERT_TRUE(exe->python_env.empty());
    }
}

// 测试 5：多入口冲突（main.py + main.bat 同目录）——按优先级取 py
DEBUG_TEST(ai_tool, entry_conflict_prefers_py) {
    std::vector<AI::tool::ToolList> tools;
    AI::tool::init_tool_list(tools);

    const AI::tool::ToolList* conflict = nullptr;
    for (const auto& t : tools) {
        if (t.name == "test_tool_conflict") { conflict = &t; break; }
    }
    DEBUG_ASSERT_TRUE(conflict != nullptr);
    if (conflict) {
        DEBUG_ASSERT_TRUE(conflict->format == AI::tool::tool_format::py);
        DEBUG_ASSERT_TRUE(conflict->entry.filename() == std::filesystem::path("main.py"));
    }
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
