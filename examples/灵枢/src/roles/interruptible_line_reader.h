/**
 * @file interruptible_line_reader.h
 * @brief 可被 Ctrl+C 标志打断的「读一行」（T8 修掉 T7 遗留④）
 *
 * 要解决的问题：
 *   ConsoleCtrlHandler 只能把 g_run_interrupted 置位，而主线程若正阻塞在同步的
 *   std::getline(std::cin, line) 上，标志变化**不会**让这个阻塞读返回——用户按
 *   Ctrl+C 之后还得再敲一次回车，循环才有机会看到标志并退出会话。
 *
 * 做法（不改控制台读的编码口径，仍用 std::getline 读原始字节流）：
 *   - 一个**一次性后台读取线程**循环调用注入的阻塞读 source(line)，每读到一行就
 *     push 进 mutex + condition_variable 保护的队列；source 返回 false（EOF）时
 *     置 eof 哨兵并 notify；
 *   - 调用方的 read_line 以 kPollIntervalMs（50ms）粒度 wait_for 轮询，
 *     依次判定：中断标志 → 有行出队 → EOF → 继续等。因此 Ctrl+C 后约
 *     50–100ms 内即返回 false（对应「本次读被中断终止」）；
 *   - 读取线程 detach，**绝不 join**（join 一个仍阻塞在 stdin 上的线程会让退出
 *     又卡住）。代价是进程退出时可能残留一个阻塞在 stdin 上的 detach 线程：
 *     可接受，因为它不写任何输出、不碰 registry / llama-server / 闸门记账。
 *   - 队列状态由 shared_ptr 持有、读取线程自己留一份强引用：即使读取器对象已
 *     析构、run_session 已返回，迟到的读结果也只写进这块仍存活的堆内存，
 *     不会触碰已析构的栈对象。
 *
 * 为什么不做成 WaitForMultipleObjects + ReadConsoleW 自读一行：那要把标准输入的
 * 缓冲 / 回显 / 编码（UTF-16 → UTF-8）整条链路自己实现，与 std::getline 混用会
 * 产生行为差异（提示串、逐 token flush 时序、EOF 语义），风险大于收益；
 * 本实现只是给现有 getline 套了一层「可被标志打断的等待」，字节流口径完全不变。
 *
 * 依赖注入：构造时传入阻塞读 source 与中断标志指针，因此本头可在测试里换成
 * 内存假 stdin（真实 stdin/Ctrl+C 无法在无终端环境复现）。
 */

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace lingshu {

/**
 * @brief 可中断的一行读
 *
 * 线程安全：read_line 可被单个调用线程反复调用；后台读取线程只写队列。
 * 生命周期：析构不 join、不阻塞；析构后后台线程仍安全（共享状态由 shared_ptr 持有）。
 */
class InterruptibleLineReader {
public:
    /// 阻塞读一行：true = 读到一行（写入 line）；false = EOF / 读取失败
    using BlockingRead = std::function<bool(std::string& line)>;

    /// 轮询粒度：决定 Ctrl+C 的响应延迟上限量级（50ms → 实测 50–100ms 内返回）
    static constexpr int kPollIntervalMs = 50;

    /**
     * @brief 启动后台读取线程
     * @param source 阻塞读；生产传 `std::getline(std::cin, ...)` 的包装，
     *               测试传内存假 stdin。留空 = 立即 EOF
     * @param interrupted 中断标志；置位后 read_line 尽快返回 false。nullptr = 不支持中断
     */
    InterruptibleLineReader(BlockingRead source, const std::atomic<bool>* interrupted)
        : interrupted_(interrupted) {
        auto shared = std::make_shared<Shared>();
        shared_ = shared;
        std::thread([shared, src = std::move(source)]() {
            std::string line;
            while (src && src(line)) {
                {
                    std::lock_guard<std::mutex> lock(shared->mtx);
                    if (shared->stop) break;  // 已析构：丢弃迟到结果，不写队列
                    shared->lines.push_back(line);
                }
                shared->cv.notify_all();
                line.clear();
            }
            {
                std::lock_guard<std::mutex> lock(shared->mtx);
                shared->eof = true;  // 哨兵：之后不会再有行
            }
            shared->cv.notify_all();
        }).detach();
    }

    /// 不可拷贝（内部持有后台线程共享状态）
    InterruptibleLineReader(const InterruptibleLineReader&) = delete;
    InterruptibleLineReader& operator=(const InterruptibleLineReader&) = delete;

    /// 不 join、不等待：只置 stop 让「能返回的」读取线程尽早收手（阻塞在 stdin 上的
    /// 线程会一直留在 getline 里，直到进程退出——这是刻意接受的代价）
    ~InterruptibleLineReader() {
        {
            std::lock_guard<std::mutex> lock(shared_->mtx);
            shared_->stop = true;
        }
        shared_->cv.notify_all();
    }

    /**
     * @brief 取一行，或被告知结束
     * @param line 出参：读到的一行（不含换行符，与 std::getline 一致）
     * @return true = 取到一行；false = EOF，或中断标志已置位（本次读被终止）
     */
    bool read_line(std::string& line) {
        std::unique_lock<std::mutex> lock(shared_->mtx);
        for (;;) {
            // 中断优先：已置位就不再消费队列（会话要退出，剩余行已无意义）
            if (interrupted_ != nullptr && interrupted_->load()) {
                return false;
            }
            if (!shared_->lines.empty()) {
                line = std::move(shared_->lines.front());
                shared_->lines.pop_front();
                return true;
            }
            if (shared_->eof) {
                return false;
            }
            shared_->cv.wait_for(lock, std::chrono::milliseconds(kPollIntervalMs));
        }
    }

private:
    /// 后台线程与调用方共享的状态（shared_ptr 保证后台线程始终有活着的目标）
    struct Shared {
        std::mutex mtx;
        std::condition_variable cv;
        std::deque<std::string> lines;
        bool eof = false;
        bool stop = false;
    };

    std::shared_ptr<Shared> shared_;
    const std::atomic<bool>* interrupted_ = nullptr;
};

}  // namespace lingshu
