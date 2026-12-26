// test_periodic_timer_exception.cpp
// T1 取证加固：periodic_timer 回调异常计入 errors 并打可读日志，线程不死。
#include "runtime/periodic_timer.hpp"
#include "debug/test.hpp"
#include "message/print.hpp"

#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

DEBUG_TEST(periodic_timer_exception, callback_error_logged_and_thread_survives) {
    std::vector<std::string> logs;
    std::mutex log_mtx;
    auto prev_cb = MES::get_output_callback();
    MES::set_output_callback([&](MES::print_type, const std::string& text) {
        std::lock_guard<std::mutex> lock(log_mtx);
        logs.push_back(text);
    });

    std::atomic<int> calls{0};
    runtime::periodic_timer timer(std::chrono::milliseconds(5), [&]() {
        const int n = calls.fetch_add(1) + 1;
        if (n <= 2) throw std::runtime_error("T1_TIMER_INJECTED_FAILURE");
    }, "t1_probe");

    DEBUG_ASSERT_TRUE(timer.start());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (timer.trigger_count() < 8 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DEBUG_EXPECT_GE(timer.trigger_count(), static_cast<std::uint64_t>(8));
    DEBUG_EXPECT_EQ(timer.stats().errors, static_cast<std::uint64_t>(2));
    DEBUG_EXPECT_TRUE(timer.is_running());

    const auto t0 = std::chrono::steady_clock::now();
    timer.stop();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    DEBUG_EXPECT_LT(elapsed_ms, 1000);
    DEBUG_EXPECT_FALSE(timer.is_running());

    bool found = false;
    {
        std::lock_guard<std::mutex> lock(log_mtx);
        for (const auto& line : logs) {
            if (line.find("T1_TIMER_INJECTED_FAILURE") != std::string::npos &&
                line.find("t1_probe") != std::string::npos) {
                found = true;
            }
        }
    }
    DEBUG_EXPECT_TRUE(found);
    MES::set_output_callback(prev_cb);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
