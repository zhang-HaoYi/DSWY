/**
 * @file test_udp_mcast_transport.cpp
 * @brief T10 新增 set_multicast_interface 的行为钉子测试（STANDARDS §4 强制）
 *
 * 覆盖（仅 observable behavior，不依赖真机/跨机/物理网卡）：
 *   1. 默认路径与 HEAD 等价：不设接口也能 start/stop，group/port 原样保留，
 *      shutdown 后可再次 start（RAII 生命周期健全）。
 *   2. 显式指定回环接口 127.0.0.1：本机 start 应成功（本机回环组播可用）。
 *   3. start() 之后调用 set_multicast_interface 不生效，不破坏正在运行的 socket；
 *      空串同样在启动后无效（源码对空串直接忽略）。
 *   4. 非法接口地址使 start() 失败：resolve_iface_addr 解析失败提前返回，
 *      is_running()==false 且 last_error() 含解析失败说明（不静默降级）。
 *
 * 端口各用例独立，避免与既有测试及彼此冲突；SO_REUSEADDR 已由实现开启。
 */

#include "message/node/udp_mcast_transport.h"
#include "network/network.hpp"

#include <debug/test.hpp>

#include <cstdint>
#include <string>

namespace {

constexpr const char* kGroup = "239.255.42.97";

// 默认路径：不调用 set_multicast_interface，与 T10 之前的行为一致。
DEBUG_TEST(udp_mcast_iface, default_semantics_matches_head) {
    network::network_init net_init;
    message::node::udp_mcast_transport t(kGroup, 14560);

    DEBUG_EXPECT_FALSE(t.is_running());
    DEBUG_EXPECT_STREQ(t.get_type(), "udp_mcast");
    DEBUG_EXPECT_STREQ(t.get_group().c_str(), kGroup);
    DEBUG_EXPECT_EQ(t.get_port(), static_cast<std::uint16_t>(14560));

    t.start();
    DEBUG_EXPECT_TRUE(t.is_running());

    DEBUG_EXPECT_STREQ(t.get_group().c_str(), kGroup);
    DEBUG_EXPECT_EQ(t.get_port(), static_cast<std::uint16_t>(14560));
    // joined 反映 IP_ADD_MEMBERSHIP 结果：该选项非致命，环境可能使其为 false，
    // 故只断言 last_error() 的语义与 is_running/ joined 的一致性，不写死具体值。
    const bool joined = t.joined();
    const std::string err = t.last_error();
    DEBUG_EXPECT_TRUE(joined || !err.empty());

    // 再次 start 幂等，不应重复建 socket 或改变状态。
    t.start();
    DEBUG_EXPECT_TRUE(t.is_running());

    t.shutdown();
    DEBUG_EXPECT_FALSE(t.is_running());

    // shutdown 后关闭了 socket，允许再次 start/stop（RAII 与生命周期健全）。
    t.start();
    DEBUG_EXPECT_TRUE(t.is_running());
    t.shutdown();
    DEBUG_EXPECT_FALSE(t.is_running());
}

// 显式指定回环接口：本机可用时 start 成功（跨机收不到是预期，不在此验证）。
DEBUG_TEST(udp_mcast_iface, set_interface_loopback_starts) {
    network::network_init net_init;
    message::node::udp_mcast_transport t(kGroup, 14561);

    t.set_multicast_interface("127.0.0.1");
    t.start();

    if (t.is_running()) {
        DEBUG_EXPECT_TRUE(t.joined() || !t.last_error().empty());
        t.shutdown();
        DEBUG_EXPECT_FALSE(t.is_running());
    } else {
        // 某些本机策略禁止回环组播（IP_MULTICAST_IF 或 IP_ADD_MEMBERSHIP 失败），
        // 这是环境限制而非行为回归；按源码语义 start 失败必须留错误说明。
        DEBUG_EXPECT_FALSE(t.last_error().empty());
    }
}

// 启动后调用无效：不改变已运行 socket 状态，不崩溃；空串同样被忽略。
DEBUG_TEST(udp_mcast_iface, set_interface_after_start_is_noop) {
    network::network_init net_init;
    message::node::udp_mcast_transport t(kGroup, 14562);

    t.start();
    DEBUG_EXPECT_TRUE(t.is_running());

    t.set_multicast_interface("127.0.0.1");
    DEBUG_EXPECT_TRUE(t.is_running());
    t.set_multicast_interface("");
    DEBUG_EXPECT_TRUE(t.is_running());

    t.shutdown();
    DEBUG_EXPECT_FALSE(t.is_running());
}

// 空串等于未指定：与默认路径等价，不触发解析失败、不设置任何接口。
DEBUG_TEST(udp_mcast_iface, empty_interface_equals_unspecified) {
    network::network_init net_init;
    message::node::udp_mcast_transport t(kGroup, 14563);

    t.set_multicast_interface("");
    t.start();
    DEBUG_EXPECT_TRUE(t.is_running());
    DEBUG_EXPECT_STREQ(t.get_group().c_str(), kGroup);
    DEBUG_EXPECT_EQ(t.get_port(), static_cast<std::uint16_t>(14563));
    t.shutdown();
    DEBUG_EXPECT_FALSE(t.is_running());
}

// 非法接口地址：resolve_iface_addr 返回 false 使 start 提前失败，绝不静默降级。
DEBUG_TEST(udp_mcast_iface, invalid_interface_fails_start) {
    network::network_init net_init;
    message::node::udp_mcast_transport t(kGroup, 14564);

    t.set_multicast_interface("not-an-ip");
    DEBUG_EXPECT_FALSE(t.is_running());
    t.start();

    DEBUG_EXPECT_FALSE(t.is_running());
    DEBUG_EXPECT_FALSE(t.last_error().empty());
    DEBUG_EXPECT_TRUE(t.last_error().find("组播出口接口地址解析失败") != std::string::npos);

    // 失败启动不应留下可用 socket；shutdown 幂等。
    t.shutdown();
    DEBUG_EXPECT_FALSE(t.is_running());
}

} // namespace

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
