#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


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
 *      正在执行的任务结束，避免「任务在 A 线程执行、上下文已绑到 B」的错位；
 *   5) T2-A 批尾 fence 化：执行线程发射 GL 后只登记 token + 0 超时探测回调，
 *      执行线程空闲时轮询推进，投递方阻塞在 wait_fence 上——批尾不再占执行线程
 *      做 glFinish，队列不被 GPU 节拍化。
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
#include "../types.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
#include "../../debug/env.hpp"
#include "../../debug/debug_config.hpp"

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// 本地兼容读取（别名区）：历史无前缀旧键 RHI_GL_SUBMIT_EXECUTOR（首字符 '0' 关闭语义）
namespace rhi {
namespace compat {
inline bool gl_submit_executor_env_enabled() {
    std::string v;
    bool have = dswy::debug::env_on(DSWY_RHI_GL_SUBMIT_EXECUTOR, v);
    if (!have) have = dswy::debug::env_on(RHI_GL_SUBMIT_EXECUTOR, v);
    return !(have && !v.empty() && v[0] == '0');
}
} // namespace compat
} // namespace rhi

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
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

        /// 无缓存的环境判定（测试/诊断用）：规范键优先，未设置时回退 RHI_GL_SUBMIT_EXECUTOR；
        /// 保持基线语义：值首字符为 '0' 即关闭。
        static bool env_enabled() {
            return ::rhi::compat::gl_submit_executor_env_enabled();
        }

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
            fail_in_flight_fences_locked();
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
            fail_in_flight_fences_locked();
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
                    if (!has_owner_ || owner_ != std::this_thread::get_id()) {
                        return executed;
                    }
                    if (queue_.empty()) {
                        // T2-A：队列空时 0 超时轮询在飞 fence（成功即唤醒投递方）；
                        // 没有在册 fence 时 poll_fences 立即空转返回，不阻塞队列。
                        // 先释放锁再调 poll_fences（它自己持锁），避免同锁重入。
                        lk.unlock();
                        poll_fences();
                        return executed;
                    }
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
                    // T2-A：1ms 等待窗口内也轮询在飞 fence（只有等待者才轮，
                    // 无在册 fence 时 poll_fences 立即返回），避免等待期饿死完成信号。
                    poll_fences();
                    if (done()) return true;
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

        // ==================== T2-A：fence 注册表 ====================
        // 设计要点：本头不 include 任何 GL 头、不持有 GLsync（避免破坏 glew 包含
        // 顺序）。token 是 uint64_t（GL 后端 = GLsync 指针位），探测由调用方提供的
        // 0 超时回调执行；回调只允许在执行线程上被调用，内部按需删除 sync 对象。
        // 探测回调返回 true = 该 fence 已完成（注册表会从在册表移除并唤醒等待者）；
        // 返回 false = 尚未完成或探测失败（保留在册，下轮再试）。
        using fence_probe = std::function<bool(uint64_t)>;

        /// 执行线程登记在飞 fence。返回 false 表示未启用 / 无执行线程 / 非执行线程 /
        /// token 无效，调用方须按同步兜底处理（GL 后端登记失败时立即 glFinish）。
        /// 探测回调不得重入本执行器的任何加锁方法（poll_fences 持锁调用它，见 R1 加固）。
        bool register_fence(uint64_t token, fence_probe probe) {
            if (!enabled_ || token == 0 || token == ~0ull || !probe) return false;
            std::lock_guard<std::mutex> lk(mutex_);
            if (!has_owner_ || owner_ != std::this_thread::get_id()) return false;
            fences_.push_back(fence_entry{token, std::move(probe), fence_pending});
            return true;
        }

        /// 投递方等待 fence 完成（带超时，µs 精度内部计投递方等待时长）。
        /// 返回 true = 完成；false = 超时 / 交接撤销 / 未登记（不消费句柄）。
        /// 成功或交接失败都会从在册表移除并唤醒后续等待者；超时保留在册供原 token 重试。
        bool wait_fence(uint64_t token, unsigned long long timeout_us = 5000000ull) {
            if (!enabled_) return true;  // 关闭态从未登记 fence，按「无 GPU 工作可等」放行
            if (token == 0) return false;
            if (token == ~0ull) return true;  // completed 哨兵
            std::unique_lock<std::mutex> lk(mutex_);
            auto it = find_fence_locked(token);
            if (it == fences_.end()) {
                // 未登记：可能已完成并消费（成功即删），或在册表从未登记。
                // 投递方契约「成功消费一次性」：此处按已完成放行，避免误报失败。
                return true;
            }
#if DSWY_PERF_FENCE_STATS
            const auto t0 = std::chrono::steady_clock::now();
            const fence_wait_kind kind = current_fence_wait_kind();
#endif
            const uint64_t failure_epoch_at_entry = fence_failure_epoch_;
            bool expired = false;
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::microseconds(timeout_us);
            for (;;) {
                if (fence_failure_epoch_ != failure_epoch_at_entry) {
                    expired = true;  // 交接/撤销期间本 fence 被失效
                    break;
                }
                auto cur = find_fence_locked(token);
                if (cur == fences_.end()) break;
                if (cur->state == fence_done) break;      // 轮询已完成：成功
                if (cur->state == fence_failed) { expired = true; break; }
                if (timeout_us != 0 && std::chrono::steady_clock::now() >= deadline) {
                    expired = true;  // 超时：保留在册供原 token 重试
                    break;
                }
                if (timeout_us != 0) {
                    fence_cv_.wait_until(lk, deadline);
                } else {
                    fence_cv_.wait(lk);
                }
            }
            if (expired) {
#if DSWY_PERF_FENCE_STATS
                add_fence_poster_wait_us(kind, elapsed_us(t0));
#endif
                return false;
            }
            auto cur = find_fence_locked(token);
            if (cur != fences_.end()) {
                cur->state = fence_consumed;  // 消费：后续同 token 直接放行（一次性）
                fences_.erase(cur);
            }
#if DSWY_PERF_FENCE_STATS
            add_fence_poster_wait_us(kind, elapsed_us(t0));
#endif
            return true;
        }

        /// 执行线程空闲轮询：只探测在册 fence，0 超时回调由调用方保证。
        /// 返回本次完成并唤醒的 fence 数（诊断 / 测试用）。
        size_t poll_fences() {
            if (!enabled_) return 0;
            std::unique_lock<std::mutex> lk(mutex_);
            if (!has_owner_ || owner_ != std::this_thread::get_id() || fences_.empty()) {
                return 0;
            }
            size_t completed = 0;
            for (auto it = fences_.begin(); it != fences_.end(); ) {
                auto probe = it->probe;
                const uint64_t token = it->token;
                // R1 加固：全程持 mutex_ 调用探测回调。unregister_fence 与析构线程的
                // glDeleteSync 都经同一把锁，回调返回前析构线程无法撤销注册或删同步
                // 对象，闭环原 unlock→probe 窗口的 UAF。探针对执行器无重入（只做
                // GL 0 超时等待/删除与自身成员更新），故持锁不会自死锁。
                bool done = false;
#if DSWY_PERF_FENCE_STATS
                const auto t0 = std::chrono::steady_clock::now();
#endif
                try { done = probe(token); } catch (...) { done = false; }
#if DSWY_PERF_FENCE_STATS
                add_fence_poll_sample(elapsed_us(t0));
#endif
                if (done) {
                    it->state = fence_done;  // 保留在册供 wait_fence 消费；轮询跳过
                    ++completed;
                }
                ++it;
            }
            if (completed) fence_cv_.notify_all();
            return completed;
        }

        /// 撤销在册 fence（对象析构时调用，避免探测回调访问已销毁的捕获对象）
        /// 返回是否确实撤销了一条在册项。
        bool unregister_fence(uint64_t token) {
            if (!enabled_) return false;
            std::lock_guard<std::mutex> lk(mutex_);
            auto it = find_fence_locked(token);
            if (it == fences_.end()) return false;
            fences_.erase(it);
            fence_cv_.notify_all();
            return true;
        }

        /// 在册 fence 数（诊断 / 测试断言用）
        size_t fence_count() const {
            std::lock_guard<std::mutex> lk(mutex_);
            return fences_.size();
        }

    private:
        gl_submit_executor() {
            // 规范键优先，未设置时回退历史旧键；语义见 env_enabled()
            enabled_ = env_enabled();
        }

        static constexpr int k_result_pending = 0;
        static constexpr int k_result_ok = 1;
        static constexpr int k_result_failed = 2;

        struct queued_task {
            uint64_t id = 0;
            std::function<void()> fn;
            bool wait = false;
        };

        enum fence_state { fence_pending = 0, fence_done = 1, fence_failed = 2, fence_consumed = 3 };
        struct fence_entry {
            uint64_t token = 0;
            fence_probe probe;
            fence_state state = fence_pending;
        };

        /// 调用方持锁：等正在执行的任务结束（交接 / 撤销的串行化点）
        void wait_idle_locked(std::unique_lock<std::mutex>& lk) {
            idle_cv_.wait(lk, [this] { return !executing_; });
        }

        /// steady_clock 起止差转 µs（B4 观测用；关闭态调用点被 #if 剔除）
        static uint64_t elapsed_us(std::chrono::steady_clock::time_point t0) {
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count();
            return us > 0 ? static_cast<uint64_t>(us) : 0ull;
        }

        /// 调用方持锁：查找在册 fence
        std::vector<fence_entry>::iterator find_fence_locked(uint64_t token) {
            for (auto it = fences_.begin(); it != fences_.end(); ++it) {
                if (it->token == token) return it;
            }
            return fences_.end();
        }

        /// 调用方持锁：交接 / 撤销时把在飞 fence 标失败并唤醒投递方（C6 不悬挂）
        void fail_in_flight_fences_locked() {
            ++fence_failure_epoch_;
            if (fences_.empty()) return;
            for (auto& f : fences_) f.state = fence_failed;
            fences_.clear();
            fence_cv_.notify_all();
        }

        mutable std::mutex mutex_;
        std::condition_variable cv_;       ///< 有新任务可泵
        std::condition_variable wait_cv_;  ///< 投递方等自己的任务完成
        std::condition_variable idle_cv_;  ///< 交接方等在执行任务结束
        std::condition_variable fence_cv_; ///< 投递方等 fence 完成 / 交接失效
        std::deque<queued_task> queue_;
        std::vector<fence_entry> fences_;  ///< 在飞 fence（执行线程登记、空闲轮询推进）
        std::unordered_map<uint64_t, int> result_;  ///< 等待任务的结果（投递方消费后删除）
        std::thread::id owner_{};
        bool has_owner_ = false;
        bool executing_ = false;
        uint64_t next_id_ = 1;
        uint64_t owner_epoch_ = 0;
        uint64_t executed_total_ = 0;
        uint64_t fence_failure_epoch_ = 0;  ///< 交接/撤销失效在飞 fence 的纪元
        bool enabled_ = true;
    };

} // namespace opengl
} // namespace rhi
