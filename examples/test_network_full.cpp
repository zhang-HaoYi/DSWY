// test_network_full.cpp — 网络模块全量功能测试
// 测试: ipv4_address, socket, tcp_client, tcp_server, udp_socket

#include "network/network.hpp"
#include "network/socket.hpp"
#include "network/tcp_client.hpp"
#include "network/tcp_server.hpp"
#include "network/udp_socket.hpp"
#include "thread/pool.hpp"
#include "message/print.hpp"
#include <thread>
#include <chrono>
#include <cstring>
#include <atomic>

static uint16_t test_port = 23001;

struct TestResult {
    int passed = 0, failed = 0;
    void ok(const std::string& name) {
        print(MES::_log, "  ✓ " + name);
        passed++;
    }
    void fail(const std::string& name, const std::string& detail = "") {
        if (!detail.empty())
            print(MES::_err, "  ✗ " + name + " (" + detail + ")");
        else
            print(MES::_err, "  ✗ " + name);
        failed++;
    }
};

// ============================================================
// ipv4_address 测试
// ============================================================
static void test_ipv4_address(TestResult& tr) {
    print(MES::_log, "--- ipv4_address ---");

    // 字符串构造 (to_string 包含端口: "127.0.0.1:8080")
    network::ipv4_address a1("127.0.0.1", 8080);
    if (a1.to_string().find("127.0.0.1") == 0 && a1.port == 8080)
        tr.ok("construct from string");
    else
        tr.fail("construct from string", a1.to_string().c_str());

    // uint32_t 构造
    network::ipv4_address a2(0x7F000001, 9090);
    if (a2.to_string().find("127.0.0.1") == 0 && a2.port == 9090)
        tr.ok("construct from uint32_t");
    else
        tr.fail("construct from uint32_t", a2.to_string().c_str());

    // to_uint32 字节序验证
    network::ipv4_address a3("1.2.3.4");
    if (a3.to_uint32() == 0x01020304)
        tr.ok("to_uint32 (1.2.3.4 -> 0x01020304)");
    else
        tr.fail("to_uint32 byte order");

    // 空构造
    network::ipv4_address a4;
    if (a4.port == 0)
        tr.ok("default construct (port=0)");
    else
        tr.fail("default construct", a4.to_string().c_str());
}

// ============================================================
// socket 基础操作
// ============================================================
static void test_socket_basic(TestResult& tr) {
    print(MES::_log, "--- socket basic ---");

    network::socket_config config{false, true, false, false, 0, 0, 0};
    network::socket sock(network::protocol_type::tcp, config);

    auto r_open = sock.open();
    if (!r_open.success) { tr.fail("open()", r_open.error_message.c_str()); return; }
    tr.ok("open()");

    if (sock.get_state() == network::socket_state::opened)
        tr.ok("state = opened");
    else
        tr.fail("state != opened");

    // 重复 open 应失败
    auto r_dup = sock.open();
    if (!r_dup.success)
        tr.ok("double open rejected");
    else
        tr.fail("double open not rejected");

    auto r_close = sock.close();
    if (r_close.success) tr.ok("close()");
    else tr.fail("close()", r_close.error_message.c_str());

    if (sock.get_state() == network::socket_state::closed)
        tr.ok("state = closed after close");
    else
        tr.fail("state != closed after close");
}

// ============================================================
// TCP 回环测试
// ============================================================
static void test_tcp_loopback(TestResult& tr) {
    print(MES::_log, "--- TCP loopback ---");

    uint16_t port = test_port++;
    network::tcp_server server;

    std::atomic<bool> server_got_data{false};
    std::string received_data;

    server.set_on_client_connected([](network::handle_type h,
                                       const network::address& addr) {
        print(MES::_log, "    server: client connected from {}:{}",
              addr.to_string(), addr.port);
    });

    server.set_on_data_received([&](network::handle_type h,
                                     const uint8_t* data, size_t len) {
        received_data.assign(reinterpret_cast<const char*>(data), len);
        server_got_data.store(true);
        // echo back
        ::send(static_cast<SOCKET>(h),
               reinterpret_cast<const char*>(data), (int)len, 0);
    });

    auto r_listen = server.listen(port, "127.0.0.1");
    if (!r_listen.success) {
        tr.fail("server listen", r_listen.error_message.c_str());
        return;
    }
    tr.ok("server listen");

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    network::tcp_client client;
    auto r_conn = client.connect("127.0.0.1", port);
    if (!r_conn.success) {
        tr.fail("client connect", r_conn.error_message.c_str());
        server.stop();
        return;
    }
    tr.ok("client connect");

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    std::string send_msg = "Hello TCP!";
    auto r_send = client.send_data(
        reinterpret_cast<const uint8_t*>(send_msg.data()),
        send_msg.size());
    if (r_send.success) tr.ok("client send");
    else { tr.fail("client send", r_send.error_message.c_str()); server.stop(); return; }

    // 等待 server 收到并验证
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    if (server_got_data.load() && received_data == send_msg)
        tr.ok("server received correct data");
    else
        tr.fail("server received data", received_data.c_str());

    client.disconnect();
    server.stop();
}

// ============================================================
// TCP 多客户端
// ============================================================
static void test_tcp_multi_client(TestResult& tr) {
    print(MES::_log, "--- TCP multi-client ---");

    uint16_t port = test_port++;
    network::tcp_server server;
    std::atomic<int> accept_count{0};

    server.set_on_client_connected([&](network::handle_type,
                                        const network::address&) {
        accept_count++;
    });

    auto r_listen = server.listen(port, "127.0.0.1");
    if (!r_listen.success) { tr.fail("server listen"); return; }
    tr.ok("server listen");

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    network::tcp_client c1, c2, c3;
    bool c1ok = c1.connect("127.0.0.1", port).success;
    bool c2ok = c2.connect("127.0.0.1", port).success;
    bool c3ok = c3.connect("127.0.0.1", port).success;

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    if (c1ok && c2ok && c3ok && accept_count.load() == 3)
        tr.ok("3 clients connected");
    else
        tr.fail("multi-client", std::to_string(accept_count.load()).c_str());

    c1.disconnect(); c2.disconnect(); c3.disconnect();
    server.stop();
}

// ============================================================
// UDP 回环测试
// ============================================================
static void test_udp_loopback(TestResult& tr) {
    print(MES::_log, "--- UDP loopback ---");

    uint16_t port_a = test_port++;
    uint16_t port_b = test_port++;

    network::udp_socket sock_a, sock_b;

    auto r_ba = sock_a.bind(port_a, "127.0.0.1");
    if (!r_ba.success) { tr.fail("bind A", r_ba.error_message.c_str()); return; }
    auto r_bb = sock_b.bind(port_b, "127.0.0.1");
    if (!r_bb.success) { tr.fail("bind B", r_bb.error_message.c_str()); sock_a.unbind(); return; }
    tr.ok("bind both");

    std::string msg = "Hello UDP!";
    network::ipv4_address dest_b("127.0.0.1", port_b);
    auto r_send = sock_a.send_to(dest_b,
                                  reinterpret_cast<const uint8_t*>(msg.data()),
                                  msg.size());
    if (r_send.success) tr.ok("send A -> B");
    else { tr.fail("send A -> B", r_send.error_message.c_str()); sock_a.unbind(); sock_b.unbind(); return; }

    uint8_t recv_buf[1024];
    size_t recv_len = 0;
    network::ipv4_address from_addr;
    auto r_recv = sock_b.receive_from(from_addr, recv_buf, sizeof(recv_buf), recv_len);
    if (r_recv.success && recv_len > 0) {
        std::string recv_msg(reinterpret_cast<char*>(recv_buf), recv_len);
        if (recv_msg == msg) tr.ok("receive at B");
        else tr.fail("receive mismatch", recv_msg.c_str());
    } else {
        tr.fail("receive at B", r_recv.error_message.c_str());
    }

    sock_a.unbind();
    sock_b.unbind();
}

// ============================================================
// main
// ============================================================
int main() {
    MES::get_console().set_console_utf8();
    network::network_init init;
    thread::get_pool().init();

    TestResult tr;
    print(MES::_log, "========== Network Module Full Test ==========");

    test_ipv4_address(tr);
    test_socket_basic(tr);
    test_tcp_loopback(tr);
    test_tcp_multi_client(tr);
    test_udp_loopback(tr);

    print(MES::_log, "========== " + std::to_string(tr.passed) + " passed, " +
          std::to_string(tr.failed) + " failed ==========");

    return (tr.failed == 0) ? 0 : 1;
}
