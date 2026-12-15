/**
 * @file test_http_server_stream.cpp
 * @brief http_server 附加流式 API 回归：SSE 分块写出、Content-Type、既有响应不变
 */

#include "network/api/http_server.hpp"
#include "network/network.hpp"
#include "network/tcp_client.hpp"
#include "thread/pool.hpp"
#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr uint16_t kStreamPort = 24481;
constexpr uint16_t kPlainPort = 24482;
constexpr uint16_t kFinishTwicePort = 24483;
constexpr uint16_t kBlockingStopPort = 24484;

bool receive_until(network::tcp_client& client,
                   const std::string& marker,
                   std::string& buffer,
                   uint32_t timeout_ms = 3000) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    std::vector<uint8_t> chunk(8192);
    while (std::chrono::steady_clock::now() < deadline) {
        if (buffer.find(marker) != std::string::npos) {
            return true;
        }
        size_t received = 0;
        auto result = client.receive_data(chunk.data(), chunk.size(), received);
        if (!result.ok() || received == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        buffer.append(reinterpret_cast<const char*>(chunk.data()), received);
    }
    return buffer.find(marker) != std::string::npos;
}

// 等待 http_server 交由线程池执行的连接处理任务收尾（tcp_server 活跃连接计数归零）。
// 该任务的断开回调会访问 http_server 成员；若用例在任务收尾前就析构服务器，
// 任务晚到时会在进程退出阶段访问已销毁对象，触发 0xC0000005。
bool wait_connections_drained(network::api::http_server& server,
                              uint32_t timeout_ms = 5000) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (server.active_connections() != 0 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return server.active_connections() == 0;
}

} // namespace

DEBUG_TEST(http_server_stream, sse_written_chunk_by_chunk) {
    network::api::http_server_config config;
    config.host = "127.0.0.1";
    config.port = kStreamPort;
    network::api::http_server server(config);

    // 用原子计数把事件逐个唤醒：只有客户端确实收到前一块后，才写下一块，
    // 从而验证响应是逐块到达而非一次性缓冲发送。
    std::atomic<int> received_events{ 0 };
    network::api::stream_response response;
    response.content_type = "text/event-stream";
    response.headers["Cache-Control"] = "no-cache";
    response.handler = [&received_events](const network::http::request&,
                                          network::api::stream_writer& writer) {
        writer.write(std::string("data: first\n\n"));
        for (int i = 0; i < 1000 && received_events.load() < 1; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        writer.write(std::string("data: second\n\n"));
        for (int i = 0; i < 1000 && received_events.load() < 2; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        writer.write(std::string("data: third\n\n"));
    };
    server.stream_get("/sse", response);

    DEBUG_EXPECT_TRUE(server.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    network::tcp_client client;
    auto connect_result = client.connect("127.0.0.1", kStreamPort);
    DEBUG_EXPECT_TRUE(connect_result.ok());
    if (!connect_result.ok()) {
        server.stop();
        return;
    }

    const std::string request =
        "GET /sse HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    auto send_result = client.send_data(
        reinterpret_cast<const uint8_t*>(request.data()), request.size());
    DEBUG_EXPECT_TRUE(send_result.ok());

    std::string wire;
    bool first_ok = receive_until(client, "data: first\n\n", wire);
    DEBUG_EXPECT_TRUE(first_ok);
    received_events.store(1);
    bool second_ok = receive_until(client, "data: second\n\n", wire);
    DEBUG_EXPECT_TRUE(second_ok);
    received_events.store(2);
    bool third_ok = receive_until(client, "data: third\n\n", wire);
    DEBUG_EXPECT_TRUE(third_ok);
    bool end_ok = receive_until(client, "0\r\n\r\n", wire);
    DEBUG_EXPECT_TRUE(end_ok);

    DEBUG_EXPECT_TRUE(wire.find("HTTP/1.1 200 OK\r\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(wire.find("Content-Type: text/event-stream\r\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(wire.find("Transfer-Encoding: chunked\r\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(wire.find("Content-Length") == std::string::npos);
    // "d\r\n" 是 "data: first\n\n"（13 字节）的 chunked 长度行。
    DEBUG_EXPECT_TRUE(wire.find("d\r\ndata: first\n\n\r\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(wire.find("e\r\ndata: second\n\n\r\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(wire.find("d\r\ndata: third\n\n\r\n") != std::string::npos);

    client.disconnect();
    server.stop();
}

DEBUG_TEST(http_server_stream, legacy_handler_unchanged) {
    network::api::http_server_config config;
    config.host = "127.0.0.1";
    config.port = kPlainPort;
    network::api::http_server server(config);
    server.get("/hello", [](const network::http::request&) {
        network::http::response resp;
        resp.status_code = 200;
        resp.reason_phrase = "OK";
        resp.body = "Hello World!";
        resp.headers["Content-Type"] = "text/plain";
        return resp;
    });

    DEBUG_EXPECT_TRUE(server.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    network::tcp_client client;
    auto connect_result = client.connect("127.0.0.1", kPlainPort);
    DEBUG_EXPECT_TRUE(connect_result.ok());
    if (!connect_result.ok()) {
        server.stop();
        return;
    }

    const std::string request =
        "GET /hello HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    auto send_result = client.send_data(
        reinterpret_cast<const uint8_t*>(request.data()), request.size());
    DEBUG_EXPECT_TRUE(send_result.ok());

    std::string wire;
    bool got = receive_until(client, "Hello World!", wire, 3000);
    DEBUG_EXPECT_TRUE(got);
    DEBUG_EXPECT_TRUE(wire.find("Content-Length: 12\r\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(wire.find("Transfer-Encoding") == std::string::npos);
    DEBUG_EXPECT_TRUE(wire.find("HTTP/1.1 200 OK\r\n") != std::string::npos);

    client.disconnect();
    server.stop();
}

DEBUG_TEST(http_server_stream, handler_finish_writes_single_terminator) {
    network::api::http_server_config config;
    config.host = "127.0.0.1";
    config.port = kFinishTwicePort;
    network::api::http_server server(config);

    network::api::stream_response response;
    response.content_type = "text/event-stream";
    response.handler = [](const network::http::request&,
                          network::api::stream_writer& writer) {
        writer.write(std::string("data: once\n\n"));
        // 处理器自行写出结束分帧；服务器不得再补写一个。
        DEBUG_EXPECT_TRUE(writer.finish());
        DEBUG_EXPECT_TRUE(writer.finish());  // 幂等：重复调用仍成功
    };
    server.stream_get("/once", response);

    DEBUG_EXPECT_TRUE(server.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    network::tcp_client client;
    auto connect_result = client.connect("127.0.0.1", kFinishTwicePort);
    DEBUG_EXPECT_TRUE(connect_result.ok());
    if (!connect_result.ok()) {
        server.stop();
        return;
    }

    const std::string request =
        "GET /once HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    auto send_result = client.send_data(
        reinterpret_cast<const uint8_t*>(request.data()), request.size());
    DEBUG_EXPECT_TRUE(send_result.ok());

    std::string wire;
    DEBUG_EXPECT_TRUE(receive_until(client, "0\r\n\r\n", wire));
    // 再读取一段：接收缓冲可能已含服务器补写的第二个终止帧，直接核查。
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::vector<uint8_t> extra(4096);
    size_t received = 0;
    auto result = client.receive_data(extra.data(), extra.size(), received);
    if (result.ok() && received > 0) {
        wire.append(reinterpret_cast<const char*>(extra.data()), received);
    }

    size_t first = wire.find("0\r\n\r\n");
    DEBUG_EXPECT_TRUE(first != std::string::npos);
    if (first != std::string::npos) {
        DEBUG_EXPECT_TRUE(wire.find("0\r\n\r\n", first + 5) == std::string::npos);
    }
    DEBUG_EXPECT_TRUE(wire.find("data: once\n\n") != std::string::npos);

    client.disconnect();
    server.stop();
}

DEBUG_TEST(http_server_stream, stop_returns_with_blocked_stream_handler) {
    network::api::http_server_config config;
    config.host = "127.0.0.1";
    config.port = kBlockingStopPort;
    auto server = std::make_unique<network::api::http_server>(config);

    std::atomic<bool> handler_started{ false };
    std::atomic<bool> handler_released{ false };
    std::atomic<bool> handler_finished{ false };
    network::api::stream_response response;
    response.content_type = "text/event-stream";
    response.handler = [&handler_started, &handler_released,
                        &handler_finished](const network::http::request&,
                                           network::api::stream_writer& writer) {
        handler_started.store(true);
        while (!handler_released.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        writer.write(std::string("data: late\n\n"));
        handler_finished.store(true);
    };
    server->stream_get("/block", response);

    DEBUG_EXPECT_TRUE(server->start());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    network::tcp_client client;
    auto connect_result = client.connect("127.0.0.1", kBlockingStopPort);
    DEBUG_EXPECT_TRUE(connect_result.ok());
    if (!connect_result.ok()) {
        server->stop();
        return;
    }
    const std::string request =
        "GET /block HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    auto send_result = client.send_data(
        reinterpret_cast<const uint8_t*>(request.data()), request.size());
    DEBUG_EXPECT_TRUE(send_result.ok());

    for (int i = 0; i < 200 && !handler_started.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DEBUG_EXPECT_TRUE(handler_started.load());

    // 先断开客户端并等连接处理任务收尾，再进入 stop 返回断言：
    // 连接处理任务跑在线程池上，其断开回调要访问本服务器对象；必须让它在
    // 用例仍持有服务器期间执行完，否则任务晚到会在退出阶段踩到已销毁对象。
    client.disconnect();
    DEBUG_EXPECT_TRUE(wait_connections_drained(*server));

    std::atomic<bool> stop_done{ false };
    std::thread stopper([&]() {
        server->stop();
        stop_done.store(true);
    });
    for (int i = 0; i < 800 && !stop_done.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DEBUG_EXPECT_TRUE(stop_done.load());

    handler_released.store(true);
    // 等被 detach 的流式 handler 线程写完最后一块再收尾：它在释放后最多再睡
    // 10ms 才写出并触发 Winsock 调用，用例若先返回，这些调用可能落在进程退出
    // 的 WSACleanup 之后（0xC0000005）。
    for (int i = 0; i < 1000 && !handler_finished.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DEBUG_EXPECT_TRUE(handler_finished.load());
    if (stopper.joinable()) {
        stopper.join();
    }
}

int main(int argc, char** argv) {
    network::network_init net_init;
    thread::get_pool().init();
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
