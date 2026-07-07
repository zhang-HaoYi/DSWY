#include <iostream>
#include <cassert>
#include "client/ui/main_window.h"

void test_main_window() {
    mycloud::MainWindow window;
    
    // 初始化窗口
    assert(window.initialize("my-cloud 客户端"));
    
    std::cout << "主窗口初始化成功" << std::endl;
    std::cout << "窗口标题: " << window.get_title() << std::endl;
    
    // 测试窗口操作
    window.set_title("my-cloud - 已连接");
    assert(window.get_title() == "my-cloud - 已连接");
    
    std::cout << "客户端UI测试通过!" << std::endl;
}

int main() {
    test_main_window();
    return 0;
}