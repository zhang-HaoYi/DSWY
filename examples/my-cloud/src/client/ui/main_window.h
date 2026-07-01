#pragma once

#include <string>
#include <memory>
#include "client/network/api_client.h"

namespace mycloud {

class MainWindow {
public:
    MainWindow();
    ~MainWindow();
    
    // 初始化窗口
    bool initialize(const std::string& title);
    
    // 窗口操作
    void show();
    void hide();
    void set_title(const std::string& title);
    std::string get_title() const;
    
    // 网络客户端
    void set_api_client(std::shared_ptr<ApiClient> client);
    
private:
    std::string title_;
    std::shared_ptr<ApiClient> api_client_;
    bool initialized_ = false;
};

} // namespace mycloud