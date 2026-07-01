#include <iostream>
#include <cassert>
#include <thread>
#include <chrono>
#include "client/ui/main_window.h"
#include "client/network/api_client.h"
#include "server/api/api_server.h"
#include "server/storage/storage_manager.h"

void test_full_integration() {
    std::cout << "=== my-cloud 集成测试 ===" << std::endl;
    
    // 1. 初始化服务器
    std::cout << "\n1. 初始化服务器..." << std::endl;
    mycloud::StorageManager storage;
    assert(storage.initialize("temp_integration_test"));
    
    mycloud::ApiServer server;
    assert(server.initialize(&storage, 8081));
    
    // 2. 启动服务器
    std::cout << "\n2. 启动服务器..." << std::endl;
    std::thread server_thread([&server]() {
        server.start();
    });
    
    std::this_thread::sleep_for(std::chrono::seconds(1));
    
    // 3. 初始化客户端
    std::cout << "\n3. 初始化客户端..." << std::endl;
    mycloud::ApiClient client;
    assert(client.initialize("http://localhost:8081"));
    
    mycloud::MainWindow window;
    assert(window.initialize("my-cloud 客户端 - 集成测试"));
    window.set_api_client(std::make_shared<mycloud::ApiClient>(client));
    
    // 4. 测试基本操作
    std::cout << "\n4. 测试基本操作..." << std::endl;
    
    // 创建目录
    assert(storage.create_directory("/documents"));
    assert(storage.create_directory("/images"));
    
    // 上传文件
    auto file_id = storage.upload_file("/documents/test.txt", "Hello, my-cloud!");
    assert(file_id > 0);
    
    // 列出文件
    auto files = storage.list_directory("/");
    assert(files.size() == 2);
    
    // 下载文件
    auto content = storage.download_file(file_id);
    assert(content.has_value());
    assert(*content == "Hello, my-cloud!");
    
    // 5. 显示结果
    std::cout << "\n5. 集成测试结果:" << std::endl;
    std::cout << "  - 服务器运行中: " << (server.is_running() ? "是" : "否") << std::endl;
    std::cout << "  - 客户端连接: " << (client.is_connected() ? "是" : "否") << std::endl;
    std::cout << "  - 文件数量: " << storage.get_file_count() << std::endl;
    std::cout << "  - 总大小: " << storage.get_total_size() << " 字节" << std::endl;
    
    // 6. 清理
    std::cout << "\n6. 清理..." << std::endl;
    server.stop();
    server_thread.join();
    
    // 清理临时目录
    remove("temp_integration_test/metadata/mycloud.db");
    remove("temp_integration_test/metadata");
    remove("temp_integration_test/files/test.txt");
    remove("temp_integration_test/files");
    remove("temp_integration_test");
    
    std::cout << "\n=== 集成测试通过! ===" << std::endl;
}

int main() {
    test_full_integration();
    return 0;
}