// ==============================================================================
// test_command_queue.cpp
// WebUI 命令队列单元测试（debug::test 框架）
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/webui/bridge/command_queue.h"

#include <nlohmann/json.hpp>
#include <cstdint>
#include <vector>

DEBUG_TEST(webui_command_queue, push) {
    rhi::webui::command_queue q;
    const nlohmann::json cmd1 = {{"command", "drawArrays"}, {"count", 3}};
    q.push(cmd1, 1);
    DEBUG_EXPECT_EQ(q.size(), static_cast<size_t>(1));
    const nlohmann::json cmd2 = {{"command", "drawElements"}, {"count", 6}};
    q.push(cmd2, 2);
    DEBUG_EXPECT_EQ(q.size(), static_cast<size_t>(2));
}

DEBUG_TEST(webui_command_queue, flush) {
    rhi::webui::command_queue q;
    q.push({{"command", "drawArrays"}}, 1);
    q.push({{"command", "drawElements"}}, 2);
    q.push({{"command", "clear"}}, 3);
    const auto cmds = q.flush();
    DEBUG_EXPECT_EQ(cmds.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_TRUE(q.empty());
    DEBUG_EXPECT_EQ(cmds[0].request_id, 1u);
    DEBUG_EXPECT_EQ(cmds[1].request_id, 2u);
    DEBUG_EXPECT_EQ(cmds[2].request_id, 3u);
}

DEBUG_TEST(webui_command_queue, clear) {
    rhi::webui::command_queue q;
    q.push({{"command", "drawArrays"}}, 1);
    q.push({{"command", "drawElements"}}, 2);
    DEBUG_EXPECT_EQ(q.size(), static_cast<size_t>(2));
    q.clear();
    DEBUG_EXPECT_TRUE(q.empty());
}

DEBUG_TEST(webui_command_queue, binary_command) {
    rhi::webui::command_queue q;
    const std::vector<uint8_t> data = {0x01, 0x02, 0x03, 0x04};
    q.push_binary(1, data);
    const auto cmds = q.flush();
    DEBUG_EXPECT_EQ(cmds.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_TRUE(cmds[0].is_binary);
    DEBUG_EXPECT_TRUE(cmds[0].binary_data == data);
}

DEBUG_TEST(webui_command_queue, mixed_order) {
    rhi::webui::command_queue q;
    q.push({{"command", "drawArrays"}}, 1);
    const std::vector<uint8_t> tex_data = {0xFF, 0x00, 0x00, 0xFF};
    q.push_binary(2, tex_data);
    q.push({{"command", "clear"}}, 3);
    const auto cmds = q.flush();
    DEBUG_EXPECT_EQ(cmds.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_FALSE(cmds[0].is_binary);
    DEBUG_EXPECT_TRUE(cmds[1].is_binary);
    DEBUG_EXPECT_FALSE(cmds[2].is_binary);
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
