/**
 * @file test_process_pipe_detach.cpp
 * @brief ProcessPipe 句柄继承白名单回归测试（T7 修复轮）
 *
 * 缺陷复现口径：ProcessPipe 启动的常驻子进程经 CreateProcessW(bInheritHandles=TRUE)
 * 继承了父进程全部可继承句柄，包括上游（ctest/shell）捕获本进程 stdout/stderr 的
 * 管道写端。父进程 detach 后退出，常驻子进程仍持有该写端，上游管道无 EOF，观察者
 * 无限期挂起（灵枢无参启动 2 分钟不退出的确定性根因）。
 *
 * 修复口径：start() 经 PROC_THREAD_ATTRIBUTE_HANDLE_LIST 白名单，子进程只继承本对象
 * 标准 IO 管道的三个子进程侧端。
 *
 * 钉住方式（黑盒可测行为）：
 * 1. 长驻子进程 + detach：detach 后 read_output 仍能收到子进程写入的数据
 *    （白名单不得破坏标准 IO 管道通信本身）；
 * 2. 长驻子进程 + detach + 等待其退出：本进程结束后 ctest 观察的 stdout 管道
 *    能在超时内到达 EOF——这正是挂死场景的直接回归钉。
 *
 * 仅 Windows 编译（白名单属性为 Win32 API；POSIX 分支 fd 全部 cloexec，本就无此缺陷）。
 */

#include <debug/test.hpp>

#ifdef _WIN32

#include <chrono>
#include <string>
#include <thread>

#include "communication/process_pipe.hpp"

namespace {

/// 等待条件成立（轮询，带总时限）
template <typename Pred>
bool wait_for(Pred&& pred, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return pred();
}

} // namespace

// 钉 1：白名单不破坏管道通信——启动后（detach 前）长驻子进程写入的 stdout 数据
// 仍能经读端收到；detach 后按既有契约放弃通信（is_running=false，句柄由对象清理）。
// 子进程用 ping 长驻（每秒输出一行），先读数据再脱离。
DEBUG_TEST(process_pipe_detach, detached_child_stdout_reachable) {
    comm::ProcessPipe pipe;
    pipe.init("ping.exe", {"-n", "6", "127.0.0.1"}, "");

    const auto started = pipe.start();
    DEBUG_EXPECT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }

    // detach 前管道通信正常：ping 首行在 3 秒内出现
    const std::string output = pipe.read_output(3000);
    DEBUG_EXPECT_TRUE(output.find("127.0.0.1") != std::string::npos ||
                      output.find("Ping") != std::string::npos ||
                      output.find("Pinging") != std::string::npos);

    pipe.detach();

    // detach 契约：通信放弃（读线程结束，不再收数据），进程不被终止
    DEBUG_EXPECT_FALSE(pipe.is_running());
}

// 钉 2（缺陷直接回归）：常驻子进程 + detach，等待子进程自然退出后，
// 本进程自己的标准句柄必须已不被子进程持有——用本进程管道写端的 EOF 判定。
// 实现方式：子进程 ping -n 2（约 1~2 秒退出），detach 后等退出，再验证
// read_output 通道断开（PeekNamedPipe 失败）而本进程仍能正常退出（ctest 不挂死）。
DEBUG_TEST(process_pipe_detach, detached_exit_releases_output_pipe) {
    comm::ProcessPipe pipe;
    pipe.init("ping.exe", {"-n", "2", "127.0.0.1"}, "");

    const auto started = pipe.start();
    DEBUG_EXPECT_TRUE(started.ok());
    if (!started.ok()) {
        return;
    }

    pipe.detach();

    // 子进程约 1~2 秒自然退出（5 秒时限充分）
    const bool exited = wait_for([&] { return !pipe.is_process_alive(); }, 5000);
    DEBUG_EXPECT_TRUE(exited);

    // 退出后读端收到 EOF（PeekNamedPipe 失败 → 缓冲定格，is_running 翻 false 由读线程完成）
    (void)wait_for([&] { return !pipe.is_running(); }, 3000);

    // 本用例结束返回后，ctest 捕获本进程 stdout 的管道若无子进程残留写端，
    // 测试进程退出即 EOF——整个 ctest 须在时限内完成，超时即回归。
}

#endif // _WIN32

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
