#include <cassert>
#include <iostream>
#include <vector>
#include <nlohmann/json.hpp>
#include "rhi/webui/bridge/command_queue.h"

void test_queue_push() {
    rhi::webui::command_queue q;
    
    nlohmann::json cmd1 = {{"command", "drawArrays"}, {"count", 3}};
    q.push(cmd1, 1);
    assert(q.size() == 1);
    
    nlohmann::json cmd2 = {{"command", "drawElements"}, {"count", 6}};
    q.push(cmd2, 2);
    assert(q.size() == 2);
    
    std::cout << "test_queue_push PASSED" << std::endl;
}

void test_queue_flush() {
    rhi::webui::command_queue q;
    
    q.push({{"command", "drawArrays"}}, 1);
    q.push({{"command", "drawElements"}}, 2);
    q.push({{"command", "clear"}}, 3);
    
    auto cmds = q.flush();
    assert(cmds.size() == 3);
    assert(q.empty());
    
    assert(cmds[0].request_id == 1);
    assert(cmds[1].request_id == 2);
    assert(cmds[2].request_id == 3);
    
    std::cout << "test_queue_flush PASSED" << std::endl;
}

void test_queue_clear() {
    rhi::webui::command_queue q;
    
    q.push({{"command", "drawArrays"}}, 1);
    q.push({{"command", "drawElements"}}, 2);
    assert(q.size() == 2);
    
    q.clear();
    assert(q.empty());
    
    std::cout << "test_queue_clear PASSED" << std::endl;
}

void test_queue_binary() {
    rhi::webui::command_queue q;
    
    std::vector<uint8_t> data = {0x01, 0x02, 0x03, 0x04};
    q.push_binary(1, data);
    
    auto cmds = q.flush();
    assert(cmds.size() == 1);
    assert(cmds[0].is_binary == true);
    assert(cmds[0].binary_data == data);
    
    std::cout << "test_queue_binary PASSED" << std::endl;
}

void test_queue_mixed() {
    rhi::webui::command_queue q;
    
    q.push({{"command", "drawArrays"}}, 1);
    
    std::vector<uint8_t> tex_data = {0xFF, 0x00, 0x00, 0xFF}; // red pixel
    q.push_binary(2, tex_data);
    
    q.push({{"command", "clear"}}, 3);
    
    auto cmds = q.flush();
    assert(cmds.size() == 3);
    assert(!cmds[0].is_binary);
    assert(cmds[1].is_binary);
    assert(!cmds[2].is_binary);
    
    std::cout << "test_queue_mixed PASSED" << std::endl;
}

int main() {
    test_queue_push();
    test_queue_flush();
    test_queue_clear();
    test_queue_binary();
    test_queue_mixed();
    std::cout << "All command queue tests PASSED" << std::endl;
    return 0;
}
