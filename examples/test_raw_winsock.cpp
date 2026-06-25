/**
 * @file test_raw_winsock.cpp
 * @brief 直接使用 Winsock2 API 测试
 */

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>

int main() {
    std::cout << "=== Raw Socket 测试 ===" << std::endl;

#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        std::cerr << "WSAStartup 失败" << std::endl;
        return 1;
    }
#endif

    // 创建服务器 socket
    int server_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server_sock < 0) {
        std::cerr << "创建服务器 socket 失败" << std::endl;
        return 1;
    }

    // 设置 SO_REUSEADDR
    int optval = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    // 绑定地址
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(18777);

    if (bind(server_sock, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        std::cerr << "绑定失败: " << std::endl;
#ifdef _WIN32
        std::cerr << "错误码: " << WSAGetLastError() << std::endl;
#endif
        return 1;
    }

    if (listen(server_sock, 5) < 0) {
        std::cerr << "监听失败" << std::endl;
        return 1;
    }

    std::cout << "服务器启动，端口 18777..." << std::endl;

    // 服务器线程
    std::thread server_thread([server_sock]() {
        struct sockaddr_in client_addr;
        int addr_len = sizeof(client_addr);

        int client_sock = accept(server_sock, (struct sockaddr*)&client_addr, &addr_len);
        if (client_sock < 0) {
            std::cerr << "接受连接失败" << std::endl;
            return;
        }

        std::cout << "服务器: 接受连接" << std::endl;

        char buf[256];
        int received = recv(client_sock, buf, sizeof(buf), 0);
        if (received > 0) {
            std::cout << "服务器收到: " << std::string(buf, received) << std::endl;
            send(client_sock, buf, received, 0);
        }

        closesocket(client_sock);
    });

    // 等待服务器就绪
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 创建客户端 socket
    int client_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (client_sock < 0) {
        std::cerr << "创建客户端 socket 失败" << std::endl;
        return 1;
    }

    struct sockaddr_in client_addr;
    memset(&client_addr, 0, sizeof(client_addr));
    client_addr.sin_family = AF_INET;
    client_addr.sin_port = htons(18777);
    client_addr.sin_addr.s_addr = inet_addr("127.0.0.1");

    std::cout << "客户端尝试连接..." << std::endl;
    if (connect(client_sock, (struct sockaddr*)&client_addr, sizeof(client_addr)) < 0) {
        std::cerr << "连接失败" << std::endl;
#ifdef _WIN32
        std::cerr << "错误码: " << WSAGetLastError() << std::endl;
#endif
        return 1;
    }

    std::cout << "客户端: 连接成功" << std::endl;

    const char* msg = "Hello Raw Socket!";
    send(client_sock, msg, strlen(msg), 0);

    char buf[256];
    int received = recv(client_sock, buf, sizeof(buf), 0);
    if (received > 0) {
        std::cout << "客户端收到回显: " << std::string(buf, received) << std::endl;
    }

    closesocket(client_sock);
    server_thread.join();
    closesocket(server_sock);

#ifdef _WIN32
    WSACleanup();
#endif

    std::cout << "=== 测试完成 ===" << std::endl;
    return 0;
}
