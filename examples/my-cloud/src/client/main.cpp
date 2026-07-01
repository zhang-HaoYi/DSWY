#include <iostream>
#include <memory>
#include "common/types.h"
#include "client/ui/main_window.h"
#include "client/network/api_client.h"

int main(int argc, char* argv[]) {
    std::cout << "my-cloud 客户端 v1.0.0" << std::endl;
    std::cout << "========================" << std::endl;
    
    // 解析命令行参数
    std::string server_url = "http://localhost:8080";
    if (argc > 1) {
        server_url = argv[1];
    }
    
    // 初始化网络客户端
    auto api_client = std::make_shared<mycloud::ApiClient>();
    if (!api_client->initialize(server_url)) {
        std::cerr << "初始化网络客户端失败" << std::endl;
        return 1;
    }
    
    // 初始化主窗口
    mycloud::MainWindow window;
    if (!window.initialize("my-cloud 客户端")) {
        std::cerr << "初始化主窗口失败" << std::endl;
        return 1;
    }
    
    window.set_api_client(api_client);
    
    // 显示窗口
    std::cout << "连接到服务器: " << server_url << std::endl;
    window.show();
    
    // 模拟运行
    std::cout << "\n客户端运行中..." << std::endl;
    std::cout << "按 Enter 键退出..." << std::endl;
    std::cin.get();
    
    window.hide();
    std::cout << "客户端已退出" << std::endl;
    
    return 0;
}