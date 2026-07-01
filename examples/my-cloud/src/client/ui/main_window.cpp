#include "main_window.h"
#include <iostream>

namespace mycloud {

MainWindow::MainWindow() = default;

MainWindow::~MainWindow() = default;

bool MainWindow::initialize(const std::string& title) {
    title_ = title;
    initialized_ = true;
    
    std::cout << "初始化主窗口: " << title_ << std::endl;
    std::cout << "布局:" << std::endl;
    std::cout << "  - 顶部: Logo, 搜索框, 用户头像, 设置" << std::endl;
    std::cout << "  - 左侧: 导航栏 (全部/图片/视频/文档/音乐)" << std::endl;
    std::cout << "  - 中间: 工具栏 + 文件列表" << std::endl;
    std::cout << "  - 底部: 状态栏" << std::endl;
    
    return true;
}

void MainWindow::show() {
    std::cout << "显示窗口: " << title_ << std::endl;
}

void MainWindow::hide() {
    std::cout << "隐藏窗口: " << title_ << std::endl;
}

void MainWindow::set_title(const std::string& title) {
    title_ = title;
    std::cout << "更新窗口标题: " << title_ << std::endl;
}

std::string MainWindow::get_title() const {
    return title_;
}

void MainWindow::set_api_client(std::shared_ptr<ApiClient> client) {
    api_client_ = client;
    std::cout << "设置API客户端" << std::endl;
}

} // namespace mycloud