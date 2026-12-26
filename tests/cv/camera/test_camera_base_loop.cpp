// test_camera_base_loop.cpp
// T1 取证加固：CameraBase 采集线程异常不静默、异常路径清 m_loop_active 防 stop() 自旋。
#include "CV/camera/camera_base.h"
#include "debug/test.hpp"
#include "message/print.hpp"
#include "thread/pool.hpp"

#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

class ThrowingCamera : public CV::CameraBase {
public:
    bool init(int, int, bool) override {
        m_is_initialized = true;
        return true;
    }
    void request_throw() { should_throw_.store(true); }
    bool loop_active() const { return m_loop_active.load(); }
    int cap_calls() const { return cap_calls_.load(); }

protected:
    bool cap_ture_frame(cv::Mat&, cv::Mat&) override {
        cap_calls_.fetch_add(1);
        if (should_throw_.load()) {
            throw std::runtime_error("T1_INJECTED_FRAME_FAILURE");
        }
        return false;
    }

private:
    std::atomic<bool> should_throw_{false};
    std::atomic<int> cap_calls_{0};
};

class BlockingCamera : public CV::CameraBase {
public:
    bool init(int, int, bool) override {
        m_is_initialized = true;
        return true;
    }
    bool loop_active() const { return m_loop_active.load(); }
    int cap_calls() const { return cap_calls_.load(); }
    void release() { release_.store(true); }

protected:
    bool cap_ture_frame(cv::Mat&, cv::Mat&) override {
        cap_calls_.fetch_add(1);
        // 模拟采集线程卡在 SDK/驱动：stop() 超时后必须保持线程存活，不得 detach
        while (!release_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    }

private:
    std::atomic<bool> release_{false};
    std::atomic<int> cap_calls_{0};
};

} // namespace

DEBUG_TEST(camera_base_loop, exception_logged_and_stop_exits) {
    thread::get_pool().init(4);

    std::vector<std::string> logs;
    std::mutex log_mtx;
    auto prev_cb = MES::get_output_callback();
    MES::set_output_callback([&](MES::print_type, const std::string& text) {
        std::lock_guard<std::mutex> lock(log_mtx);
        logs.push_back(text);
    });

    ThrowingCamera cam;
    DEBUG_ASSERT_TRUE(cam.init(0, 30, false));
    DEBUG_ASSERT_TRUE(cam.start());
    DEBUG_EXPECT_TRUE(cam.loop_active());
    cam.request_throw();

    // 等采集线程捕获异常并退出（含 m_loop_active 清零）
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (cam.is_running() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    DEBUG_EXPECT_FALSE(cam.is_running());
    DEBUG_EXPECT_FALSE(cam.loop_active());
    DEBUG_EXPECT_GT(cam.cap_calls(), 0);

    // stop() 必须能退出，不得在 m_loop_active 上永久自旋
    const auto t0 = std::chrono::steady_clock::now();
    cam.stop();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    DEBUG_EXPECT_LT(elapsed_ms, 1000);

    // 异常文本可读，且带阶段名与帧计数
    bool found_stage = false;
    bool found_frames = false;
    {
        std::lock_guard<std::mutex> lock(log_mtx);
        for (const auto& line : logs) {
            if (line.find("T1_INJECTED_FRAME_FAILURE") != std::string::npos &&
                line.find("cap_ture_frame") != std::string::npos) {
                found_stage = true;
            }
            if (line.find("frames=") != std::string::npos &&
                line.find("采集线程异常") != std::string::npos) {
                found_frames = true;
            }
        }
    }
    DEBUG_EXPECT_TRUE(found_stage);
    DEBUG_EXPECT_TRUE(found_frames);

    MES::set_output_callback(prev_cb);
    thread::get_pool().shut_down();
}

DEBUG_TEST(camera_base_loop, stop_timeout_bounded_no_detach) {
    thread::get_pool().init(4);

    std::vector<std::string> logs;
    std::mutex log_mtx;
    auto prev_cb = MES::get_output_callback();
    MES::set_output_callback([&](MES::print_type, const std::string& text) {
        std::lock_guard<std::mutex> lock(log_mtx);
        logs.push_back(text);
    });

    // 缩短有界等待上限，使超时路径可在单测中快速取证
    const int prev_timeout = CV::k_stop_timeout_ms;
    CV::k_stop_timeout_ms = 150;

    BlockingCamera cam;
    DEBUG_ASSERT_TRUE(cam.init(0, 30, false));
    DEBUG_ASSERT_TRUE(cam.start());
    const auto enter_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (cam.cap_calls() == 0 && std::chrono::steady_clock::now() < enter_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    DEBUG_ASSERT_GT(cam.cap_calls(), 0);

    const auto t0 = std::chrono::steady_clock::now();
    cam.stop();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    DEBUG_EXPECT_GE(elapsed_ms, 100);
    DEBUG_EXPECT_LT(elapsed_ms, 1500);
    DEBUG_EXPECT_FALSE(cam.is_running());
    DEBUG_EXPECT_TRUE(cam.loop_active());   // 未伪装成"已退出"，禁止析构

    bool found_err = false;
    {
        std::lock_guard<std::mutex> lock(log_mtx);
        for (const auto& line : logs) {
            if (line.find("[ERR] stop() 等待采集循环退出超时") != std::string::npos &&
                line.find("150ms") != std::string::npos &&
                line.find("严禁 detach 或析构") != std::string::npos) {
                found_err = true;
            }
        }
    }
    DEBUG_EXPECT_TRUE(found_err);

    // 释放采集线程并等其自然退出后再析构相机，避免测试自身引入 UAF
    cam.release();
    const auto exit_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (cam.loop_active() && std::chrono::steady_clock::now() < exit_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    DEBUG_EXPECT_FALSE(cam.loop_active());

    CV::k_stop_timeout_ms = prev_timeout;
    MES::set_output_callback(prev_cb);
    thread::get_pool().shut_down();
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
