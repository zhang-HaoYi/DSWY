#include <cassert>
#include <thread>
#include <chrono>
#include "client/ui/main_window.h"
#include "client/network/api_client.h"
#include "server/api/api_server.h"
#include "server/storage/storage_manager.h"
#include "message/api/message_api.h"
#include "file/path.hpp"

void test_full_integration() {
    MES::set_log_enable(true);

    LOG_INFO("=== my-cloud 集成测试 ===");

    LOG_INFO("1. 初始化服务器...");
    mycloud::StorageManager storage;
    assert(storage.initialize("temp_integration_test"));

    mycloud::ApiServer server;
    assert(server.initialize(&storage, 8081));

    LOG_INFO("2. 启动服务器...");
    std::thread server_thread([&server]() {
        server.start();
    });

    std::this_thread::sleep_for(std::chrono::seconds(1));

    LOG_INFO("3. 初始化客户端...");
    mycloud::ApiClient client;
    assert(client.initialize("http://localhost:8081"));

    mycloud::MainWindow window;
    assert(window.initialize("my-cloud 客户端 - 集成测试"));
    window.set_api_client(std::make_shared<mycloud::ApiClient>(client));

    LOG_INFO("4. 测试基本操作...");

    assert(storage.create_directory("/documents"));
    assert(storage.create_directory("/images"));

    auto file_id = storage.upload_file("/documents/test.txt", "Hello, my-cloud!");
    assert(file_id > 0);

    auto files = storage.list_directory("/");
    assert(files.size() == 2);

    auto content = storage.download_file(file_id);
    assert(content.has_value());
    assert(*content == "Hello, my-cloud!");

    LOG_INFO("5. 集成测试结果:");
    LOG_INFO("  - 服务器运行中: {}", server.is_running() ? "是" : "否");
    LOG_INFO("  - 客户端连接: {}", client.is_connected() ? "是" : "否");
    LOG_INFO("  - 文件数量: {}", storage.get_file_count());
    LOG_INFO("  - 总大小: {} 字节", storage.get_total_size());

    LOG_INFO("6. 清理...");
    server.stop();
    server_thread.join();

    std::remove("temp_integration_test/metadata/mycloud.db");
    std::remove("temp_integration_test/metadata");
    std::remove("temp_integration_test/files/test.txt");
    std::remove("temp_integration_test/files");
    std::remove("temp_integration_test");

    LOG_INFO("=== 集成测试通过! ===");
}

int main() {
    test_full_integration();
    return 0;
}