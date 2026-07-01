#include <iostream>
#include <cassert>
#include "client/network/api_client.h"

void test_api_client() {
    mycloud::ApiClient client;
    
    // 初始化客户端
    assert(client.initialize("http://localhost:8080"));
    
    // 测试连接
    std::cout << "API客户端初始化成功" << std::endl;
    std::cout << "服务器地址: " << client.get_server_url() << std::endl;
    
    // 测试文件列表请求（模拟）
    // 实际需要运行服务器才能测试
    
    std::cout << "客户端网络测试通过!" << std::endl;
}

int main() {
    test_api_client();
    return 0;
}