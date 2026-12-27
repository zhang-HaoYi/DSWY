/**
 * @file test_communication_entry.cpp
 * @brief communication 模块入口回归测试（原 demo 式打印测试整改）
 *
 * 钉住 shell 执行与 ProcessPipe 的基本往返行为；不再保留无断言纯打印用例。
 */

#include <debug/test.hpp>

#include <chrono>
#include <string>
#include <thread>

#include "communication/communication_module.hpp"
#include "communication/process_pipe.hpp"
#include "communication/shell.hpp"

DEBUG_TEST(communication_entry, shell_echo_returns_output) {
    const std::string result = comm::shell("echo 'Hello World'");
    DEBUG_EXPECT_TRUE(result.find("Hello World") != std::string::npos);
}

#if defined(_WIN32) || defined(_WIN64)
DEBUG_TEST(communication_entry, process_pipe_echo_roundtrip) {
    comm::ProcessPipe pipe;
    pipe.init("cmd.exe", {}, "");
    std::string collected;
    pipe.set_output_callback([&collected](const std::string& data) {
        collected += data;
    });

    const auto started = pipe.start();
    DEBUG_ASSERT_TRUE(started.ok());
    DEBUG_EXPECT_TRUE(pipe.write("echo Test from pipe\n") >= 0);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (collected.find("Test from pipe") == std::string::npos &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    DEBUG_EXPECT_TRUE(collected.find("Test from pipe") != std::string::npos);

    pipe.write("exit\n");
    pipe.stop();
}
#endif

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
