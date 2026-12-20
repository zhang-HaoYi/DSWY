#pragma once

/**
 * @file gl_submit_executor.h
 * @brief GL 唯一执行线程（提交执行器）
 *
 * 背景：OpenGL 上下文在任一时刻只能绑定一个线程（tests/engine/test_context_spike.cpp
 * GL-③ 实测：他线程抢占失败）。多线程各自 make_current_on_thread 抢占会带来切换
 * 开销与「当前谁持有上下文」的复杂状态，也让绑定状态镜像（gl_bind_state）与线程
 * 局部错误归属（gl_take_error_text）必须在多个发射线程之间保持一致。
 *
 * 本设施把「谁执行 GL」收敛为一条纪律：
 *
 *   1) 上下文初始化的线程登记为执行线程（owner）；
 *   2) 执行线程上提交的任务原地执行——单线程用法与旧路径逐位一致，零额外开销；
 *   3) 其它线程经 post 投递，由执行线程在泵（pump）时执行，投递方阻塞等待；
 *   4) 线程交接（make_current_on_thread / done_current）经本设施串行化：交接会等
 *      正在执行的任务结束，避免「任务在 A 线程执行、上下文已绑到 B」的错位。
 *
 * 调用方契约：
 *   - 执行线程在阻塞等待点必须调用 pump 或 pump_until，否则其它线程的投递无法
 *     推进（GL 等待路径已接入；上层等待点见开发手册接入清单）。
 *   - 未登记执行线程时 post 直接返回 false，不隐式在无上下文的线程上执行。
 *   - 关闭态（RHI_GL_SUBMIT_EXECUTOR=0）所有 post 原地执行，行为回到旧路径；
 *     旧路径本就无跨线程安全保障，关闭态不新增也不修复该问题。
 *
 * 开关：RHI_GL_SUBMIT_EXECUTOR（缺省 1；置 0 关闭）。全集登记见
 * docs/开发手册/rhi/debug/README.md 统一映射表。
 */

#include "../../message/print.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace rhi {
namespace opengl {

    class gl_submit_executor {
    public:
        /// 进程级单例（故意不销毁：线程退出期可能仍有投递方在等待）
        static gl_submit_executor& instance() {
            static gl_submit_executor inst;
            return inst;
        }

        /// 开关（进程启动时读一次；运行期改环境变量不生效）
        bool enabled() const { return enabled_; }

        // ==================== 执行线程登记 / 交接 ====================

        /// 当前线程登记为执行线程（上下文 initialize 成功后调用）
        void register_owner() {
            if (!enabled_) return;
            std::lock_guard<std::mutex> lk(mutex_);
            owner_ = std::this_thread::get_id();
            has_owner_ = true;
            ++owner_epoch_;
            idle_cv_.notify_all();
        }

        /// 当前线程接管执行权（make_current_on_thread 成功后调用）。
        /// 串行化：等正在执行的任务结束再改写，防止任务执行中途上下文被换绑。
        void assume_ownership() {
            if (!enabled_) return;
            std::unique_lock<std::mutex> lk(mutex_);
            wait_idle_locked(lk);
            owner_ = std::this_thread::get_id();
            has_owner_ = true;
            ++owner_epoch_;
            idle_cv_.notify_all();
        }

        /// 当前线程释放执行权（done_current 路径）；非执行线程调用为 no-op
        void release_ownership() {
            if (!enabled_) return;
            std::unique_lock<std::mutex> lk(mutex_);
            if (!has_owner_ || owner_ != std::this_thread::get_id()) return;
            wait_idle_locked(lk);
            has_owner_ = false;
            owner_ = std::thread::id{};
            ++owner_epoch_;
            idle_cv_.notify_all();
            // 无主期间排队的任务保持排队：下一位执行线程登记后由其泵执行
        }

        /// 上下文 shutdown：撤销执行权并把在队任务标记失败，避免投递方永久悬挂
        void unregister_owner() {
            if (!enabled_) return;
            std::unique_lock<std::mutex> lk(mutex_);
            wait_idle_locked(lk);
            has_owner_ = false;
            owner_ = std::thread::id{};
            ++owner_epoch_;
            for (const auto& q : queue_) {
                if (q.wait) result_[q.id] = k_result_failed;
            }
            queue_.clear();
            wait_cv_.notify_all();
            idle_cv_.notify_all();
        }

        bool has_owner() const {
            std::lock_guard<std::mutex> lk(mutex_);
            return has_owner_;
        }

        /// 当前线程是否为执行线程
        bool is_owner_thread() const {
            std::lock_guard<std::mutex> lk(mutex_);
            return has_owner_ && owner_ == std::this_thread::get_id();
        }

        // ==================== 投递 / 泵 ====================

        /**
         * @brief 投递任务到执行线程
         * @param task 任务体（在执行线程上执行，执行前保证上下文已绑该线程）
         * @param wait true = 阻塞至任务完成并回传其成败；false = 只入队
         * @return true  执行完成 / 关闭态原地执行完成 / 非等待投递已入队
         * @return false 未登记执行线程（不隐式在无上下文线程执行）、任务失败、
         *               执行线程已撤销
         *
         * 执行线程上调用时原地执行（可重入：任务体内再投递不会自锁）。
         */
        bool post(std::function<void()> task, bool wait = true) {
            if (!task) return false;
            if (!enabled_) {
                task();  // 关闭态：原地执行，行为回到旧路径
                return true;
            }
            uint64_t id = 0;
            {
                std::unique_lock<std::mutex> lk(mutex_);
                if (has_owner_ && owner_ == std::this_thread::get_id()) {
                    lk.unlock();
                    task();
                    // 原地执行同样计入累计执行数（诊断口径：投递被执行了多少次）
                    std::lock_guard<std::mutex> done_lk(mutex_);
                    ++executed_total_;
                    return true;
                }
                if (!has_owner_) {
                    print(MES::_war,
                          "<GL_SubmitExecutor> 无执行线程登记，投递被拒绝（上下文未初始化或已关闭）");
                    return false;
                }
                id = next_id_++;
                queue_.push_back(queued_task{id, std::move(task), wait});
                cv_.notify_all();
                if (!wait) return true;

                wait_cv_.wait(lk, [this, id] {
                    auto it = result_.find(id);
                    return it != result_.end() && it->second != k_result_pending;
                });
                auto it = result_.find(id);
                const bool ok = it != result_.end() && it->second == k_result_ok;
                result_.erase(it);
                return ok;
            }
        }

        /**
         * @brief 执行线程泵：排空队列中的任务
         * @param max_tasks 0 = 全部；>0 = 至多执行这么多条
         * @return 本次实际执行的任务数
         *
         * 仅执行线程可调用；非执行线程或无执行线程时返回 0。任务体异常被捕获并按
         * 失败回传，不会从泵里逃逸到执行线程的主循环之外。
         */
        size_t pump(size_t max_tasks = 0) {
            if (!enabled_) return 0;
            size_t executed = 0;
            for (;;) {
                std::function<void()> task;
                uint64_t id = 0;
                bool wait_flag = false;
                {
                    std::unique_lock<std::mutex> lk(mutex_);
                    if (!has_owner_ || owner_ != std::this_thread::get_id()) return executed;
                    if (queue_.empty()) return executed;
                    queued_task q = std::move(queue_.front());
                    queue_.pop_front();
                    task = std::move(q.fn);
                    id = q.id;
                    wait_flag = q.wait;
                    executing_ = true;
                    ++executed_total_;
                }
                bool ok = true;
                try {
                    task();
                } catch (const std::exception& e) {
                    ok = false;
                    print(MES::_err, "<GL_SubmitExecutor> 任务异常: {}", e.what());
                } catch (...) {
                    ok = false;
                    print(MES::_err, "<GL_SubmitExecutor> 任务异常(未知类型)");
                }
                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    executing_ = false;
                    if (wait_flag) {
                        result_[id] = ok ? k_result_ok : k_result_failed;
                    }
                }
                wait_cv_.notify_all();
                idle_cv_.notify_all();
                ++executed;
                if (max_tasks != 0 && executed >= max_tasks) return executed;
            }
        }

        /**
         * @brief 阻塞推进：反复泵 + 检查条件
         * @param done       完成谓词（每次泵后检查）
         * @param timeout_ms 总超时；0 = 不限
         * @return true 谓词满足；false 超时
         *
         * 执行线程调用时边等边泵（自己的等待点不饿死别人的投递）；
         * 非执行线程调用时只等，靠执行线程泵。
         */
        bool pump_until(const std::function<bool()>& done, uint64_t timeout_ms = 0) {
            if (!enabled_) return done();
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(timeout_ms);
            for (;;) {
                if (done()) return true;
                if (is_owner_thread()) {
                    pump(0);
                    if (done()) return true;
                    if (timeout_ms != 0 &&
                        std::chrono::steady_clock::now() >= deadline) {
                        return false;
                    }
                    std::unique_lock<std::mutex> lk(mutex_);
                    cv_.wait_for(lk, std::chrono::milliseconds(1));
                } else {
                    std::unique_lock<std::mutex> lk(mutex_);
                    if (!has_owner_) return done();
                    if (timeout_ms != 0 &&
                        std::chrono::steady_clock::now() >= deadline) {
                        return false;
                    }
                    wait_cv_.wait_for(lk, std::chrono::milliseconds(1),
                                      [this] { return !queue_.empty(); });
                }
            }
        }

        /// 队列中待执行任务数（诊断）
        size_t pending_count() const {
            std::lock_guard<std::mutex> lk(mutex_);
            return queue_.size();
        }

        /// 累计执行任务数（诊断 / 测试断言）
        uint64_t executed_count() const {
            std::lock_guard<std::mutex> lk(mutex_);
            return executed_total_;
        }

        /// 执行权纪元（每次登记/交接递增；测试用于断言交接确实发生）
        uint64_t owner_epoch() const {
            std::lock_guard<std::mutex> lk(mutex_);
            return owner_epoch_;
        }

    private:
        gl_submit_executor() {
            const char* v = std::getenv("RHI_GL_SUBMIT_EXECUTOR");
            enabled_ = !(v != nullptr && v[0] == '0');
        }

        static constexpr int k_result_pending = 0;
        static constexpr int k_result_ok = 1;
        static constexpr int k_result_failed = 2;

        struct queued_task {
            uint64_t id = 0;
            std::function<void()> fn;
            bool wait = false;
        };

        /// 调用方持锁：等正在执行的任务结束（交接 / 撤销的串行化点）
        void wait_idle_locked(std::unique_lock<std::mutex>& lk) {
            idle_cv_.wait(lk, [this] { return !executing_; });
        }

        mutable std::mutex mutex_;
        std::condition_variable cv_;       ///< 有新任务可泵
        std::condition_variable wait_cv_;  ///< 投递方等自己的任务完成
        std::condition_variable idle_cv_;  ///< 交接方等在执行任务结束
        std::deque<queued_task> queue_;
        std::unordered_map<uint64_t, int> result_;  ///< 等待任务的结果（投递方消费后删除）
        std::thread::id owner_{};
        bool has_owner_ = false;
        bool executing_ = false;
        uint64_t next_id_ = 1;
        uint64_t owner_epoch_ = 0;
        uint64_t executed_total_ = 0;
        bool enabled_ = true;
    };

} // namespace opengl
} // namespace rhi
