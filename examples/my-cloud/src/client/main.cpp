/**
 * my-cloud 客户端入口
 * 私有云存储客户端 - 仿百度网盘风格
 */

#include <memory>
#include <iostream>
#include "common/types.h"
#include "client/ui/main_window.h"
#include "client/network/api_client.h"
#include "file/path.hpp"
#include "message/api/message_api.h"
#include "network/network.hpp"

// 显示帮助信息
void show_help(const char* program_name) {
    std::cout << "my-cloud 私有云存储客户端 v2.0\n";
    std::cout << "使用方法: " << program_name << " [服务器地址]\n";
    std::cout << "\n参数:\n";
    std::cout << "  服务器地址  HTTP服务器URL (默认: http://localhost:8080)\n";
    std::cout << "\n示例:\n";
    std::cout << "  " << program_name << " http://192.168.1.100:8080\n";
    std::cout << "\n功能:\n";
    std::cout << "  - 文件浏览和导航\n";
    std::cout << "  - 文件上传/下载\n";
    std::cout << "  - 新建文件夹\n";
    std::cout << "  - 文件删除\n";
    std::cout << "  - 文件类型筛选 (图片/视频/文档/音乐)\n";
}

int main(int argc, char* argv[]) {
    // 初始化日志系统
    MES::set_log_enable(true);

    LOG_INFO("my-cloud 客户端 v2.0");
    LOG_INFO("程序路径: {EXE_PATH}");

    // 初始化网络模块（Windows 需要 Winsock 初始化）
    if (!network::init()) {
        LOG_ERROR("网络模块初始化失败");
        std::cout << "网络模块初始化失败\n";
        return 1;
    }

    // 解析命令行参数
    std::string server_url = "http://localhost:8080";

    if (argc > 1) {
        std::string arg = argv[1];
        if (arg == "--help" || arg == "-h") {
            show_help(argv[0]);
            return 0;
        }
        server_url = arg;
    }

    LOG_INFO("目标服务器: {}", server_url);

    // 初始化API客户端
    auto api_client = std::make_shared<mycloud::ApiClient>();
    if (!api_client->initialize(server_url)) {
        LOG_ERROR("连接服务器失败: {}", api_client->get_last_error());
        std::cout << "无法连接到服务器: " << server_url << "\n";
        std::cout << "请确认服务器已启动或检查网络连接。\n";
        return 1;
    }

    LOG_INFO("成功连接到服务器: {}", server_url);

    // 初始化主窗口
    mycloud::MainWindow window;
    if (!window.initialize("my-cloud 私有云存储")) {
        LOG_ERROR("初始化主窗口失败");
        return 1;
    }

    // 设置API客户端
    window.set_api_client(api_client);

    LOG_INFO("启动主循环...");

    // 运行主循环
    window.run();

    // 清理
    window.shutdown();

    LOG_INFO("客户端已退出");
    return 0;
}