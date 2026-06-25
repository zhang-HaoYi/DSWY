/**
 * @file test_tcpclient_no_print.cpp
 * @brief tcp_client 不打印调试信息
 */

#include "network/network.hpp"
#include "message/print.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <cstring>

// 自定义 tcp_client，不打印调试信息
class simple_tcp_client : public network::socket {
public:
    simple_tcp_client() : socket(network::protocol_type::tcp, network::socket_config{false, false, false, false, 0, 0, 0}) {}

    network::socket_result connect(const network::address& addr) {
        if (get_state() == network::socket_state::connected) {
            return network::socket_result::error(1, "Already connected");
        }

        if (get_state() == network::socket_state::closed) {
            auto open_result = open();
            if (!open_result.success) {
                return open_result;
            }
        }

        struct sockaddr_in sock_addr;
        std::memset(&sock_addr, 0, sizeof(sock_addr));
        sock_addr.sin_family = AF_INET;
        sock_addr.sin_port = htons(addr.port);
        sock_addr.sin_addr.s_addr = htonl(addr.to_uint32());

        // 直接调用 ::connect() 而不是 platform::detail::connect_socket()
        SOCKET handle = static_cast<SOCKET>(get_handle());
        int connect_result = ::connect(handle, (sockaddr*)&sock_addr, sizeof(sock_addr));

        if (connect_result != 0) {
            int error_code = WSAGetLastError();
            set_state(network::socket_state::error);
            return network::socket_result::error(error_code, "Failed to connect socket");
        }

        set_state(network::socket_state::connected);
        return network::socket_result::ok();
    }
};

int main() {
    MES::get_console().set_console_utf8();
    print(MES::_inf, "=== tcp_client 不打印调试信息测试 ===");

    network::network_init init;

    // 创建服务器
    SOCKET server_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int optval = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&optval, sizeof(optval));

    struct sockaddr_in saddr;
    std::memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_addr.s_addr = htonl(INADDR_ANY);
    saddr.sin_port = htons(20007);

    ::bind(server_sock, (sockaddr*)&saddr, sizeof(saddr));
    ::listen(server_sock, 5);
    print(MES::_inf, "服务器启动，端口 20007");

    // 第一个客户端（原始 Winsock API）
    print(MES::_inf, "\n--- 第一个客户端 ---");
    SOCKET client1_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in target1;
    std::memset(&target1, 0, sizeof(target1));
    target1.sin_family = AF_INET;
    target1.sin_port = htons(20007);
    target1.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int connect_result1 = ::connect(client1_sock, (sockaddr*)&target1, sizeof(target1));
    print(MES::_inf, "客户端1 connect 结果=" + std::to_string(connect_result1));

    if (connect_result1 == 0) {
        struct sockaddr_in caddr1;
        int len1 = sizeof(caddr1);
        SOCKET server_client1 = ::accept(server_sock, (sockaddr*)&caddr1, &len1);
        print(MES::_inf, "服务器 accept 1 结果=" + std::to_string(server_client1));

        const char* msg = "Hello from client1!";
        ::send(client1_sock, msg, strlen(msg), 0);
        char buf[256];
        int n = ::recv(server_client1, buf, sizeof(buf), 0);
        if (n > 0) {
            ::send(server_client1, buf, n, 0);
        }
        n = ::recv(client1_sock, buf, sizeof(buf), 0);

        closesocket(server_client1);
        closesocket(client1_sock);
        print(MES::_inf, "客户端1 关闭 socket");
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(1000));

    // 第二个客户端：simple_tcp_client（不打印调试信息）
    print(MES::_inf, "\n--- 第二个客户端（simple_tcp_client，不打印调试信息）---");
    simple_tcp_client client2;
    print(MES::_inf, "simple_tcp_client 构造完成");

    // 打印 socket handle（在 connect 之前）
    print(MES::_inf, "simple_tcp_client socket handle（构造后）=" + std::to_string(client2.get_handle()));
    print(MES::_inf, "simple_tcp_client state（构造后）=" + std::to_string(static_cast<int>(client2.get_state())));

    print(MES::_inf, "准备连接...");
    network::ipv4_address addr("127.0.0.1", 20007);
    auto r2 = client2.connect(addr);

    // 打印 socket handle（在 connect 之后）
    print(MES::_inf, "simple_tcp_client socket handle（connect后）=" + std::to_string(client2.get_handle()));
    print(MES::_inf, "simple_tcp_client state（connect后）=" + std::to_string(static_cast<int>(client2.get_state())));

    print(MES::_inf, "客户端2 connect 结果: " + std::string(r2.success ? "成功" : "失败: " + r2.error_message));

    if (r2.success) {
        print(MES::_inf, "第二个客户端连接成功！");

        struct sockaddr_in caddr2;
        int len2 = sizeof(caddr2);
        SOCKET server_client2 = ::accept(server_sock, (sockaddr*)&caddr2, &len2);
        print(MES::_inf, "服务器 accept 2 结果=" + std::to_string(server_client2));
        closesocket(server_client2);
    } else {
        print(MES::_err, "第二个客户端连接失败！");
    }

    client2.close();
    closesocket(server_sock);

    print(MES::_inf, "\n=== 测试完成 ===");
    return 0;
}