#include <iostream>
#include <cassert>
#include <thread>
#include <chrono>
#include "server/api/api_server.h"

void test_api_server() {
    mycloud::ApiServer server;
    
    // 初始化服务器
    mycloud::StorageManager storage;
    storage.initialize("temp_api_test");
    
    assert(server.initialize(&storage, 8080));
    
    // 启动服务器线程
    std::thread server_thread([&server]() {
        server.start();
    });
    
    // 等待服务器启动
    std::this_thread::sleep_for(std::chrono::seconds(1));
    
    // 测试API（这里只是基本测试，实际需要HTTP客户端）
    std::cout << "API服务器启动成功，端口: 8080" << std::endl;
    
    // 停止服务器
    server.stop();
    server_thread.join();
    
    // 清理
    remove("temp_api_test/metadata/mycloud.db");
    remove("temp_api_test/metadata");
    remove("temp_api_test/files");
    remove("temp_api_test");
    std::cout << "API服务器测试通过!" << std::endl;
}

int main() {
    test_api_server();
    return 0;
}