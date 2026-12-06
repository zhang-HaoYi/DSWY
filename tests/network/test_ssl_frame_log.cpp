/**
 * @file test_ssl_frame_log.cpp
 * @brief SSL 逐帧日志门控单测：默认关闭、get/set、懒求值、两态输出
 *
 * 覆盖门控开关本身与 NETWORK_SSL_FRAME_LOG 宏的两态行为。
 * 输出态通过 MES::set_output_callback 重定向 _log 行捕获验证。
 */

#include "network/core/http_connection.hpp"
#include "message/print.hpp"
#include <debug/test.hpp>

#include <string>
#include <vector>

namespace {

namespace ssl_frame_log = network::http::ssl_frame_log;

// 在任何用例执行前的静态初始化期取一次开关值，钉住「默认关闭」口径。
const bool k_initial_ssl_frame_log_state = ssl_frame_log::is_enabled();

// 带副作用的表达式：用于证明关闭态 expr 完全不求值（懒求值）。
std::string counted_expr(int& counter) {
    ++counter;
    return "<SSL> gated frame message";
}

// 捕获守卫：构造时开启 _log 可观测性并挂载回调，析构必还原全局状态。
struct log_capture_guard {
    std::vector<std::string> log_msgs;
    bool prev_log_enable = false;

    log_capture_guard() {
        prev_log_enable = MES::get_log_enable();
        MES::set_log_enable(true);
        MES::set_output_callback([this](MES::print_type type, const std::string& text) {
            if (type == MES::_log) {
                log_msgs.push_back(text);
            }
        });
    }

    log_capture_guard(const log_capture_guard&) = delete;
    log_capture_guard& operator=(const log_capture_guard&) = delete;

    ~log_capture_guard() {
        MES::set_output_callback({});
        MES::set_log_enable(prev_log_enable);
        ssl_frame_log::set_enabled(false);
    }
};

} // namespace

// 默认态：静态初始化期读取，必须为关闭。
DEBUG_TEST(ssl_frame_log_gate, default_is_off) {
    DEBUG_EXPECT_FALSE(k_initial_ssl_frame_log_state);
}

// get/set 往返一致。
DEBUG_TEST(ssl_frame_log_gate, set_and_get) {
    ssl_frame_log::set_enabled(false);
    DEBUG_EXPECT_FALSE(ssl_frame_log::is_enabled());
    ssl_frame_log::set_enabled(true);
    DEBUG_EXPECT_TRUE(ssl_frame_log::is_enabled());
    ssl_frame_log::set_enabled(false);
    DEBUG_EXPECT_FALSE(ssl_frame_log::is_enabled());
}

// 关闭态：expr 不求值（counter 为 0），且不产生任何 _log 输出。
DEBUG_TEST(ssl_frame_log_gate, off_skips_expr_and_emits_nothing) {
    log_capture_guard cap;
    ssl_frame_log::set_enabled(false);

    int counter = 0;
    NETWORK_SSL_FRAME_LOG(counted_expr(counter));

    DEBUG_EXPECT_EQ(counter, 0);
    size_t marker_count = 0;
    for (const auto& msg : cap.log_msgs) {
        if (msg.find("<SSL> gated frame message") != std::string::npos) {
            ++marker_count;
        }
    }
    DEBUG_EXPECT_EQ(marker_count, static_cast<std::size_t>(0));
}

// 开启态：expr 求值一次，且产生一条含目标文本的 _log 输出。
DEBUG_TEST(ssl_frame_log_gate, on_evaluates_expr_and_emits_log) {
    log_capture_guard cap;
    ssl_frame_log::set_enabled(true);

    int counter = 0;
    NETWORK_SSL_FRAME_LOG(counted_expr(counter));

    DEBUG_EXPECT_EQ(counter, 1);
    DEBUG_EXPECT_EQ(cap.log_msgs.size(), static_cast<std::size_t>(1));
    if (!cap.log_msgs.empty()) {
        DEBUG_EXPECT_TRUE(
            cap.log_msgs[0].find("<SSL> gated frame message") != std::string::npos);
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
