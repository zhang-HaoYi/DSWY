#include <iostream>
#include <string>
#include "common/types.h"
#include "server/storage/storage_manager.h"
#include "server/api/api_server.h"

int main(int argc, char* argv[]) {
    std::cout << "my-cloud-server v1.0.0" << std::endl;
    std::cout << "========================" << std::endl;
    
    // 解析命令行参数
    uint16_t port = 8080;
    std::string storage_path = "./mycloud_data";
    
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = std::stoi(argv[++i]);
        } else if (arg == "--storage" && i + 1 < argc) {
            storage_path = argv[++i];
        } else if (arg == "--help") {
            std::cout << "用法: my-cloud-server [选项]" << std::endl;
            std::cout << "选项:" << std::endl;
            std::cout << "  --port <端口>      服务器端口 (默认: 8080)" << std::endl;
            std::cout << "  --storage <路径>   存储路径 (默认: ./mycloud_data)" << std::endl;
            std::cout << "  --help             显示帮助信息" << std::endl;
            return 0;
        }
    }
    
    // 初始化存储管理器
    mycloud::StorageManager storage;
    if (!storage.initialize(storage_path)) {
        std::cerr << "初始化存储管理器失败" << std::endl;
        return 1;
    }
    
    std::cout << "存储路径: " << storage_path << std::endl;
    std::cout << "文件数量: " << storage.get_file_count() << std::endl;
    std::cout << "总大小: " << storage.get_total_size() << " 字节" << std::endl;
    
    // 初始化API服务器
    mycloud::ApiServer server;
    if (!server.initialize(&storage, port)) {
        std::cerr << "初始化API服务器失败" << std::endl;
        return 1;
    }
    
    // 启动服务器
    std::cout << "\n启动服务器..." << std::endl;
    server.start();
    
    std::cout << "\n服务器运行中..." << std::endl;
    std::cout << "访问 http://localhost:" << port << " 使用WebUI" << std::endl;
    std::cout << "按 Enter 键停止服务器..." << std::endl;
    std::cin.get();
    
    server.stop();
    std::cout << "服务器已停止" << std::endl;
    
    return 0;
}