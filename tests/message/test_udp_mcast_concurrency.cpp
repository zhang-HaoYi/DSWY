// test_udp_mcast_concurrency.cpp
// T1 发送链加固：四定时器并发 publish 的 seq 原子安全、SO_SNDTIMEO 设置成功、
// shutdown 与发送线程并发时 close_sockets 不产生竞态。
#include "message/node/udp_mcast_transport.h"
#include "network/network.hpp"

#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

// STANDARDS §1.4/§7：message::node 视为笔误，本 TU 统一用 MES::node；
// 头文件仍声明历史命名空间，故以嵌套命名空间别名保持符号一致（§0 渐进整改）。
namespace MES { namespace node = message::node; }

namespace {

constexpr const char* kGroup = "239.255.42.97";

std::uint64_t total_tx_fragments(MES::node::udp_mcast_transport& transport) {
    std::uint64_t sum = 0;
    for (const auto& s : transport.stats().snapshot()) sum += s.tx_fragments;
    return sum;
}

} // namespace

DEBUG_TEST(udp_mcast_concurrency, parallel_publish_and_shutdown) {
    network::network_init net_init;
    MES::node::udp_mcast_transport t(kGroup, 14571);
    t.start();
    DEBUG_ASSERT_TRUE(t.is_running());
    DEBUG_EXPECT_TRUE(t.last_error().find("SO_SNDTIMEO") == std::string::npos);

    // 模拟四个定时器并发发送：seq 自增与发送 socket 访问均须线程安全
    std::vector<std::thread> workers;
    for (int w = 0; w < 4; ++w) {
        workers.emplace_back([&t, w]() {
            for (int i = 0; i < 24; ++i) {
                const std::string topic = "/t1/topic_" + std::to_string(w);
                t.publish_binary(topic, std::vector<std::uint8_t>(64, static_cast<std::uint8_t>(i)));
            }
        });
    }
    for (auto& th : workers) th.join();
    DEBUG_EXPECT_GE(total_tx_fragments(t), static_cast<std::uint64_t>(96));

    // 发送进行中同时 shutdown：close_sockets 必须等发送在途结束，不崩不挂
    std::atomic<bool> stop_pub{false};
    workers.clear();
    for (int w = 0; w < 2; ++w) {
        workers.emplace_back([&t, &stop_pub]() {
            while (!stop_pub.load()) {
                t.publish_binary("/t1/shutdown_race",
                                 std::vector<std::uint8_t>(128, 0x5Au));
            }
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const auto t0 = std::chrono::steady_clock::now();
    t.shutdown();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    stop_pub.store(true);
    for (auto& th : workers) th.join();
    DEBUG_EXPECT_LT(elapsed_ms, 3000);
    DEBUG_EXPECT_FALSE(t.is_running());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
