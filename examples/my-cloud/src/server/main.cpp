#include <string>
#include "common/types.h"
#include "server/storage/storage_manager.h"
#include "server/api/api_server.h"
#include "file/path.hpp"
#include "message/api/message_api.h"

int main(int argc, char* argv[]) {
    MES::set_log_enable(true);

    LOG_INFO("my-cloud-server v1.0.0");
    LOG_INFO("程序路径: {EXE_PATH}");

    uint16_t port = 8080;
    std::string storage_path = (file::get_executable_path().parent_path() / "mycloud_data").string();

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = std::stoi(argv[++i]);
        } else if (arg == "--storage" && i + 1 < argc) {
            storage_path = argv[++i];
        } else if (arg == "--help") {
            LOG_INFO("用法: my-cloud-server [选项]");
            LOG_INFO("  --port <端口>      服务器端口 (默认: 8080)");
            LOG_INFO("  --storage <路径>   存储路径 (默认: 同目录/mycloud_data)");
            return 0;
        }
    }

    mycloud::StorageManager storage;
    if (!storage.initialize(storage_path)) {
        LOG_ERROR("初始化存储管理器失败");
        return 1;
    }

    LOG_INFO("文件数量: {}", storage.get_file_count());
    LOG_INFO("总大小: {} 字节", storage.get_total_size());

    mycloud::ApiServer server;
    if (!server.initialize(&storage, port)) {
        LOG_ERROR("初始化API服务器失败");
        return 1;
    }

    LOG_INFO("启动服务器...");
    server.start();

    LOG_INFO("服务器运行中...");
    LOG_INFO("访问 http://localhost:{} 使用WebUI", port);
    LOG_INFO("按 Enter 键停止服务器...");

    std::string line;
    std::getline(std::cin, line);

    server.stop();
    LOG_INFO("服务器已停止");

    return 0;
}