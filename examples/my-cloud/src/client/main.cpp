#include <memory>
#include "common/types.h"
#include "client/ui/main_window.h"
#include "client/network/api_client.h"
#include "file/path.hpp"
#include "message/api/message_api.h"

int main(int argc, char* argv[]) {
    MES::set_log_enable(true);

    LOG_INFO("my-cloud 客户端 v1.0.0");
    LOG_INFO("程序路径: {EXE_PATH}");

    std::string server_url = "http://localhost:8080";
    if (argc > 1) {
        server_url = argv[1];
    }

    auto api_client = std::make_shared<mycloud::ApiClient>();
    if (!api_client->initialize(server_url)) {
        LOG_ERROR("初始化网络客户端失败");
        return 1;
    }
    LOG_INFO("连接到服务器: {}", server_url);

    mycloud::MainWindow window;
    if (!window.initialize("my-cloud 私有云")) {
        LOG_ERROR("初始化主窗口失败");
        return 1;
    }

    window.set_api_client(api_client);
    window.run();
    window.shutdown();

    LOG_INFO("客户端已退出");
    return 0;
}