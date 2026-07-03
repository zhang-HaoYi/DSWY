/**
 * @file test_network.cpp
 * @brief 网络模块全量测试与压力测试
 *
 * 覆盖范围：
 *   1. 网络初始化
 *   2. ipv4_address 构造/字节序/工厂方法
 *   3. socket 基础操作（open/close/状态机）
 *   4. TCP 回环收发（单客户端）
 *   5. TCP 多客户端并发连接
 *   6. TCP 大数据量收发
 *   7. UDP 回环收发
 *   8. 压力测试：高并发 TCP 连接
 *   9. 压力测试：高频 UDP 收发
 */

#include "network/network.hpp"
#include "network/socket.hpp"
#include "network/tcp_client.hpp"
#include "network/tcp_server.hpp"
#include "network/udp_socket.hpp"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include <thread>
#include <chrono>
#include <cstring>
#include <atomic>
#include <vector>
#include <string>
#include <iostream>

static uint16_t test_port = 23001;

// ============================================================
// 测试结果统计
// ============================================================
struct TestResult {
    int passed = 0, failed = 0;
    void ok(const std::string& name) {
        print(MES::_inf, "  ✓ " + name);
        passed++;
    }
    void fail(const std::string& name, const std::string& detail = "") {
        if (!detail.empty())
            print(MES::_inf, "  ✗ " + name + " (" + detail + ")");
        else
            print(MES::_inf, "  ✗ " + name);
        failed++;
    }
};

// ============================================================
// 1. 网络初始化
// ============================================================
static void test_network_init(TestResult& tr) {
    print(MES::_inf, "--- network_init ---");

    if (network::network_init::is_initialized())
        tr.ok("network_init::is_initialized");
    else
        tr.fail("network_init::is_initialized");
}

// ============================================================
// 2. ipv4_address 测试
// ============================================================
static void test_ipv4_address(TestResult& tr) {
    print(MES::_inf, "--- ipv4_address ---");

    // 字符串构造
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

    // 默认构造
    network::ipv4_address a4;
    if (a4.port == 0)
        tr.ok("default construct (port=0)");
    else
        tr.fail("default construct", a4.to_string().c_str());

    // 静态工厂方法
    auto any_addr = network::ipv4_address::any(12345);
    if (any_addr.port == 12345)
        tr.ok("ipv4_address::any()");
    else
        tr.fail("ipv4_address::any()");

    auto loopback = network::ipv4_address::loopback(80);
    if (loopback.to_string().find("127.0.0.1") == 0)
        tr.ok("ipv4_address::loopback()");
    else
        tr.fail("ipv4_address::loopback()", loopback.to_string().c_str());

    auto broadcast = network::ipv4_address::broadcast(9999);
    if (broadcast.port == 9999)
        tr.ok("ipv4_address::broadcast()");
    else
        tr.fail("ipv4_address::broadcast()");
}

// ============================================================
// 3. socket 基础操作
// ============================================================
static void test_socket_basic(TestResult& tr) {
    print(MES::_inf, "--- socket basic ---");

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
// 4. TCP 回环测试（单客户端）
// ============================================================
static void test_tcp_loopback(TestResult& tr) {
    print(MES::_inf, "--- TCP loopback ---");

    uint16_t port = test_port++;
    network::tcp_server server;

    std::atomic<bool> server_got_data{false};
    std::string received_data;

    server.set_on_client_connected([](network::handle_type, const network::address& addr) {
        print(MES::_inf, "    server: client connected from " + addr.to_string());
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

    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    if (server_got_data.load() && received_data == send_msg)
        tr.ok("server received correct data");
    else
        tr.fail("server received data", received_data.c_str());

    client.disconnect();
    server.stop();
}

// ============================================================
// 5. TCP 多客户端
// ============================================================
static void test_tcp_multi_client(TestResult& tr) {
    print(MES::_inf, "--- TCP multi-client ---");

    uint16_t port = test_port++;
    network::tcp_server server;
    std::atomic<int> accept_count{0};

    server.set_on_client_connected([&](network::handle_type, const network::address&) {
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
// 6. TCP 大数据量收发
// ============================================================
static void test_tcp_large_transfer(TestResult& tr) {
    print(MES::_inf, "--- TCP large transfer ---");

    uint16_t port = test_port++;
    network::tcp_server server;

    std::atomic<bool> got_data{false};
    std::string received;
    std::mutex recv_mutex;

    server.set_on_data_received([&](network::handle_type h,
                                     const uint8_t* data, size_t len) {
        {
            std::lock_guard<std::mutex> lock(recv_mutex);
            received.append(reinterpret_cast<const char*>(data), len);
        }
        // echo back
        ::send(static_cast<SOCKET>(h),
               reinterpret_cast<const char*>(data), (int)len, 0);
    });

    auto r_listen = server.listen(port, "127.0.0.1");
    if (!r_listen.success) { tr.fail("server listen"); return; }

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    network::tcp_client client;
    if (!client.connect("127.0.0.1", port).success) {
        tr.fail("client connect"); server.stop(); return;
    }

    // 64KB 数据
    std::string large_msg(65536, 'A');
    for (size_t i = 0; i < large_msg.size(); ++i)
        large_msg[i] = 'A' + (i % 26);

    auto r_send = client.send_data(
        reinterpret_cast<const uint8_t*>(large_msg.data()), large_msg.size());
    if (!r_send.success) {
        tr.fail("send large data", r_send.error_message.c_str());
        client.disconnect(); server.stop(); return;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(1500));

    {
        std::lock_guard<std::mutex> lock(recv_mutex);
        if (received == large_msg)
            tr.ok("64KB echo verified");
        else
            tr.fail("64KB echo", "size=" + std::to_string(received.size()));
    }

    client.disconnect();
    server.stop();
}

// ============================================================
// 7. UDP 回环测试
// ============================================================
static void test_udp_loopback(TestResult& tr) {
    print(MES::_inf, "--- UDP loopback ---");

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
// 8. 压力测试：高并发 TCP 连接
// ============================================================
static void test_stress_tcp_concurrent(TestResult& tr) {
    print(MES::_inf, "--- stress: TCP concurrent connections ---");

    const int kClients = 20;
    uint16_t port = test_port++;
    network::tcp_server server;
    std::atomic<int> connected{0};

    server.set_on_client_connected([&](network::handle_type, const network::address&) {
        connected++;
    });

    auto r_listen = server.listen(port, "127.0.0.1");
    if (!r_listen.success) { tr.fail("server listen"); return; }

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    std::vector<std::unique_ptr<network::tcp_client>> clients;
    std::atomic<int> success{0};

    for (int i = 0; i < kClients; ++i) {
        auto c = std::make_unique<network::tcp_client>();
        auto r = c->connect("127.0.0.1", port);
        if (r.success) success++;
        clients.push_back(std::move(c));
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    int expected = kClients;
    int actual_connected = connected.load();
    int actual_success = success.load();

    if (actual_success == kClients && actual_connected == kClients)
        tr.ok(std::to_string(kClients) + "/" + std::to_string(kClients) + " connected");
    else
        tr.fail("concurrent connect",
                "success=" + std::to_string(actual_success) +
                " connected=" + std::to_string(actual_connected));

    for (auto& c : clients) c->disconnect();
    server.stop();
}

// ============================================================
// 9. 压力测试：高频 UDP 收发
// ============================================================
static void test_stress_udp_throughput(TestResult& tr) {
    print(MES::_inf, "--- stress: UDP throughput ---");

    uint16_t port_a = test_port++;
    uint16_t port_b = test_port++;

    network::udp_socket sock_a, sock_b;
    sock_a.bind(port_a, "127.0.0.1");
    sock_b.bind(port_b, "127.0.0.1");

    network::ipv4_address dest_b("127.0.0.1", port_b);

    const int kMessages = 1000;
    const std::string msg = "UDP stress test payload";

    auto start = std::chrono::steady_clock::now();

    for (int i = 0; i < kMessages; ++i) {
        sock_a.send_to(dest_b,
                       reinterpret_cast<const uint8_t*>(msg.data()),
                       msg.size());
    }

    int received = 0;
    uint8_t buf[256];
    size_t recv_len = 0;
    network::ipv4_address from;

    // 非阻塞读取已到达的数据
    for (int i = 0; i < kMessages; ++i) {
        auto r = sock_b.receive_from(from, buf, sizeof(buf), recv_len);
        if (r.success && recv_len > 0) received++;
        else break;
    }

    auto end = std::chrono::steady_clock::now();
    double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();

    if (received > 0) {
        double rate = received * 1000.0 / elapsed_ms;
        tr.ok("sent=" + std::to_string(kMessages) +
              " recv=" + std::to_string(received) +
              " rate=" + std::to_string(static_cast<int>(rate)) + "/s");
    } else {
        tr.fail("UDP throughput", "received=0");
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
    print(MES::_inf, "========================================");
    print(MES::_inf, "  Network Module Full Test + Stress Test");
    print(MES::_inf, "========================================");

    // 功能测试
    test_network_init(tr);
    test_ipv4_address(tr);
    test_socket_basic(tr);
    test_tcp_loopback(tr);
    test_tcp_multi_client(tr);
    test_tcp_large_transfer(tr);
    test_udp_loopback(tr);

    // 压力测试
    print(MES::_inf, "");
    print(MES::_inf, "--- Stress Tests ---");
    test_stress_tcp_concurrent(tr);
    test_stress_udp_throughput(tr);

    // 汇总
    print(MES::_inf, "");
    print(MES::_inf, "========================================");
    print(MES::_inf, "  " + std::to_string(tr.passed) + " passed, " +
          std::to_string(tr.failed) + " failed");
    print(MES::_inf, "========================================");

    return (tr.failed == 0) ? 0 : 1;
}
