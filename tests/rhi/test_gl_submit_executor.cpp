// ==============================================================================
// test_gl_submit_executor.cpp —— GL 唯一执行线程（提交执行器）行为测试
//
// 被测对象：include/rhi/opengl/gl_submit_executor.h + 它在 gl_context /
// gl_command_buffer / gl_device / compute_shader 上的接线。
//
// 钉住的行为（每条都有独立用例）：
//   ① 执行线程上投递 = 原地执行（单线程用法与旧路径逐位一致，零额外跳转）
//   ② 其它线程投递 = 由执行线程执行（任务体内的 GL 调用真跑在执行线程上）
//   ③ 设备级创建（create_buffer）跨线程投递后仍在执行线程执行且产物有效
//   ④ 执行权交接（make_current_on_thread / done_current）经执行器串行化，
//      交接后执行权纪元递增、归属线程随之改变，交还可被原线程收回
//   ⑤ 无执行线程登记时投递被拒绝（不隐式在无上下文线程执行）
//   ⑥ 压力：4 线程 x 250 次并发投递，串行不变量 + 计数守恒 + 限时不死锁
//   ⑦ 压力：执行权 15 轮反复交接，每轮限时完成、纪元单调、主线程可收回
//   ⑧ B5 压力：多生产者投递 + 在飞 fence 未完成时执行线程仍能执行后续批次
//      （提交执行器不再被 GPU 等待节拍化；fence 探测回调模拟 GPU 忙窗口）
//   ⑨ R1 加固：探测回调执行期间析构线程无法撤销注册/删同步对象（持锁探测闭环 UAF）
//
// 口径：无可用 GL 上下文时用例提前返回 = debug::test 记 PASS 但不构成覆盖，
// main 末尾打印自描述汇总行（判覆盖须连它一起读，N=0 才是真跑）。
// ==============================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// 顺序约束：glew_init.h 必须先于其它 GL 头；标准头须在其之前
#include "rhi/opengl/glew_init.h"
#include "rhi/opengl/gl_device.h"
#include "rhi/opengl/gl_submit_executor.h"

#include "debug/test.hpp"

using namespace rhi;
using namespace rhi::opengl;

namespace {

    constexpr int k_case_total = 9;
    int g_vacuous_case_count = 0;

} // namespace

// ==============================================================================
// 夹具：真实 GL 上下文 + 真实 gl_device（上下文初始化线程即执行线程）
// ==============================================================================
class gl_submit_executor_fixture : public ::debug::test::test_fixture {
protected:
    void set_up() override {
        context_ = std::make_unique<gl_context>();
        ready_ = false;
        try {
            ready_ = context_->initialize();
            if (ready_) {
                device_ = context_->get_device();
                ready_ = (device_ != nullptr);
            }
        } catch (const std::exception& e) {
            std::cout << "[提交执行器] GL 上下文初始化抛出异常: " << e.what() << std::endl;
            ready_ = false;
        }
        if (!ready_) {
            std::cout << "[提交执行器] 未初始化，跳过（真空跑）" << std::endl;
            return;
        }
        // 本线程（夹具建立线程）应即执行线程；开关关闭时用例按真空跑处理
        auto& ex = gl_submit_executor::instance();
        if (!ex.enabled()) {
            std::cout << "[提交执行器] RHI_GL_SUBMIT_EXECUTOR=0，跳过（真空跑）" << std::endl;
            ready_ = false;
        }
    }

    void tear_down() override {
        device_.reset();
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
    }

    bool ready(const char* case_name) {
        if (!ready_) {
            ++g_vacuous_case_count;
            std::cout << "[提交执行器] " << case_name
                      << " 未就绪，跳过（真空跑）" << std::endl;
            return false;
        }
        return true;
    }

    std::unique_ptr<gl_context> context_;
    std::unique_ptr<device>     device_;
    bool                        ready_ = false;
};

// ==============================================================================
// ① 执行线程上投递 = 原地执行（零跳转，语义与旧路径一致）
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, owner_post_runs_inline) {
    if (!ready("owner_post_runs_inline")) return;

    auto& ex = gl_submit_executor::instance();
    DEBUG_EXPECT_TRUE(ex.has_owner());
    DEBUG_EXPECT_TRUE(ex.is_owner_thread());

    const uint64_t before = ex.executed_count();
    std::thread::id ran_on{};
    bool ok = ex.post([&] {
        ran_on = std::this_thread::get_id();
        glFinish();   // 真 GL 调用：执行线程持有上下文
    });
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(ran_on == std::this_thread::get_id());
    DEBUG_EXPECT_EQ(ex.executed_count(), before + 1);
    DEBUG_EXPECT_EQ(ex.pending_count(), static_cast<size_t>(0));
}

// ==============================================================================
// ② 其它线程投递 = 由执行线程执行（任务体里的 GL 真跑在执行线程上）
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, worker_post_runs_on_owner_thread) {
    if (!ready("worker_post_runs_on_owner_thread")) return;

    auto& ex = gl_submit_executor::instance();
    const std::thread::id owner_id = std::this_thread::get_id();

    std::atomic<bool> ran{false};
    std::atomic<bool> post_ok{false};
    std::thread::id ran_on{};

    std::thread worker([&] {
        // 投递线程不是执行线程（本用例的关键前提）
        DEBUG_EXPECT_FALSE(ex.is_owner_thread());
        post_ok = ex.post([&] {
            ran_on = std::this_thread::get_id();
            glFinish();   // 无当前上下文的线程直接调 GL 是未定义行为，此处必须已投递
            ran = true;
        });
    });

    // 执行线程泵到任务完成；投递方阻塞等待，靠本线程泵推进
    const bool done = ex.pump_until([&] { return ran.load(); }, 5000);
    worker.join();

    DEBUG_EXPECT_TRUE(done);
    DEBUG_EXPECT_TRUE(post_ok.load());
    DEBUG_EXPECT_TRUE(ran.load());
    DEBUG_EXPECT_TRUE(ran_on == owner_id);
}

// ==============================================================================
// ③ 设备级创建跨线程投递：产物有效且创建发生在执行线程
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, cross_thread_device_create_buffer) {
    if (!ready("cross_thread_device_create_buffer")) return;

    DEBUG_EXPECT_TRUE(device_->has_submit_executor());

    std::unique_ptr<buffer> buf;
    std::thread::id created_on{};
    std::atomic<bool> ok{false};

    std::thread worker([&] {
        DEBUG_EXPECT_FALSE(device_->is_executor_thread());
        ok = device_->run_on_submit_executor([&] {
            created_on = std::this_thread::get_id();
            buf = device_->create_buffer(4096, buffer_type::vertex,
                                         buffer_usage::vertex_buffer,
                                         memory_property::host_visible);
        });
    });

    auto& ex = gl_submit_executor::instance();
    const bool done = ex.pump_until([&] { return buf != nullptr; }, 5000);
    worker.join();

    DEBUG_EXPECT_TRUE(done);
    DEBUG_EXPECT_TRUE(ok.load());
    DEBUG_EXPECT_TRUE(buf != nullptr);
    DEBUG_EXPECT_TRUE(created_on == std::this_thread::get_id());
    // 产物可用：映射写入走同一执行线程（map 亦为触达 GL 的设备调用）
    if (buf) {
        void* mapped = buf->map();
        DEBUG_EXPECT_TRUE(mapped != nullptr);
        if (mapped) {
            static_cast<unsigned char*>(mapped)[0] = 0x5A;
            buf->unmap();
        }
    }
}

// ==============================================================================
// ④ 执行权交接经执行器串行化：纪元递增、归属随线程改变、可交还收回
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, ownership_transfer_is_serialized) {
    if (!ready("ownership_transfer_is_serialized")) return;

    auto& ex = gl_submit_executor::instance();
    const uint64_t epoch_before = ex.owner_epoch();
    DEBUG_EXPECT_TRUE(ex.is_owner_thread());

    std::atomic<bool> worker_took{false};
    std::atomic<bool> worker_released{false};
    std::thread worker([&] {
        worker_took = context_->make_current_on_thread() && ex.is_owner_thread();
        // 交还执行权（排队任务保持排队，等待下一位执行线程）
        context_->done_current();
        worker_released = !ex.is_owner_thread();
    });
    worker.join();

    DEBUG_EXPECT_TRUE(worker_took.load());
    DEBUG_EXPECT_TRUE(worker_released.load());
    DEBUG_EXPECT_TRUE(ex.owner_epoch() > epoch_before);
    // 交接后本线程不再是执行线程
    DEBUG_EXPECT_FALSE(ex.is_owner_thread());

    // 原线程收回执行权：后续用例仍在夹具线程上执行 GL
    DEBUG_EXPECT_TRUE(context_->make_current_on_thread());
    DEBUG_EXPECT_TRUE(ex.is_owner_thread());
    DEBUG_EXPECT_TRUE(ex.owner_epoch() > epoch_before + 1);
}

// ==============================================================================
// ⑤ 无执行线程登记时投递被拒绝（不隐式在无上下文线程执行）
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, post_rejected_without_owner) {
    if (!ready("post_rejected_without_owner")) return;

    auto& ex = gl_submit_executor::instance();
    DEBUG_EXPECT_TRUE(ex.has_owner());

    // 先释放设备（其析构可能触达 GL），再关闭上下文撤销执行权
    device_.reset();
    context_->shutdown();
    DEBUG_EXPECT_FALSE(ex.has_owner());

    std::atomic<bool> ok{true};
    std::thread worker([&] { ok = ex.post([] {}); });
    worker.join();

    DEBUG_EXPECT_FALSE(ok.load());
}

// ==============================================================================
// ⑥ 压力：多线程并发投递 + 执行线程泵
//    钉住三件事：串行不变量（任一时刻至多一个任务在执行）、计数守恒
//    （投递数 = 执行数，零失败）、限时完成（限时是不死锁的判据）
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, stress_concurrent_posters_serialized) {
    if (!ready("stress_concurrent_posters_serialized")) return;

    auto& ex = gl_submit_executor::instance();
    constexpr int k_workers = 4;
    constexpr int k_posts_per_worker = 250;
    constexpr int k_total = k_workers * k_posts_per_worker;

    const std::thread::id owner_id = std::this_thread::get_id();
    std::atomic<int> executing{0};
    std::atomic<int> max_concurrent{0};
    std::atomic<int> finished{0};
    std::atomic<int> failed{0};

    std::vector<std::thread> workers;
    workers.reserve(k_workers);
    for (int w = 0; w < k_workers; ++w) {
        workers.emplace_back([&] {
            for (int i = 0; i < k_posts_per_worker; ++i) {
                const bool ok = ex.post([&, i] {
                    // 串行不变量：执行器任一时刻至多执行一个任务
                    const int cur = executing.fetch_add(1) + 1;
                    int prev_max = max_concurrent.load();
                    while (cur > prev_max &&
                           !max_concurrent.compare_exchange_weak(prev_max, cur)) {
                    }
                    // 执行线程归属：任务必须跑在登记的执行线程上
                    if (std::this_thread::get_id() != owner_id) failed.fetch_add(1);
                    // 每 16 条穿插一次真 GL 调用（压力下驱动路径同样要在执行线程上）
                    if ((i & 15) == 0) glFinish();
                    executing.fetch_sub(1);
                    finished.fetch_add(1);
                });
                if (!ok) failed.fetch_add(1);
            }
        });
    }

    // 执行线程限时泵到全部完成：超时即视为挂死（用例红）
    const bool done = ex.pump_until([&] { return finished.load() >= k_total; }, 30000);
    for (auto& t : workers) t.join();

    DEBUG_EXPECT_TRUE(done);
    DEBUG_EXPECT_EQ(finished.load(), k_total);
    DEBUG_EXPECT_EQ(failed.load(), 0);
    DEBUG_EXPECT_EQ(max_concurrent.load(), 1);
    DEBUG_EXPECT_EQ(executing.load(), 0);
    DEBUG_EXPECT_EQ(ex.pending_count(), static_cast<size_t>(0));
}

// ==============================================================================
// ⑦ 压力：执行权反复交接 + 交接窗口内的投递
//    钉住三件事：每轮限时完成（交接不挂死）、交接后计数守恒、
//    主线程在每轮末尾都能收回执行权（纪元单调递增）
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, stress_ownership_churn_no_hang) {
    if (!ready("stress_ownership_churn_no_hang")) return;

    auto& ex = gl_submit_executor::instance();
    constexpr int k_rounds = 15;
    constexpr int k_posts_per_round = 10;
    const uint64_t epoch_before = ex.owner_epoch();

    std::atomic<int> finished{0};
    std::atomic<int> rejected{0};
    std::atomic<int> transfer_ok{0};
    bool all_rounds_done = true;

    for (int r = 0; r < k_rounds; ++r) {
        finished.store(0);
        std::thread worker([&] {
            for (int i = 0; i < k_posts_per_round; ++i) {
                // 任务体不触达 GL：本用例只验交接与计数，绑定真伪不在其断言面内
                if (!ex.post([&] { finished.fetch_add(1); })) {
                    rejected.fetch_add(1);
                }
            }
            // 交接：worker 接管执行权后立即交还（本线程持有上下文才交得掉）
            if (context_->make_current_on_thread() && ex.is_owner_thread()) {
                transfer_ok.fetch_add(1);
            }
            context_->done_current();
        });

        // 执行线程限时泵完本轮投递（限时 = 不挂死判据）
        const bool ok = ex.pump_until(
            [&] { return finished.load() >= k_posts_per_round; }, 10000);
        worker.join();
        if (!ok) all_rounds_done = false;
        if (finished.load() != k_posts_per_round) all_rounds_done = false;

        // 交接窗口结束后主线程收回执行权，供下一轮泵执行
        if (!context_->make_current_on_thread()) all_rounds_done = false;
        if (!ex.is_owner_thread()) all_rounds_done = false;
    }

    DEBUG_EXPECT_TRUE(all_rounds_done);
    DEBUG_EXPECT_EQ(rejected.load(), 0);
    DEBUG_EXPECT_EQ(transfer_ok.load(), k_rounds);
    DEBUG_EXPECT_TRUE(ex.is_owner_thread());
    DEBUG_EXPECT_TRUE(ex.owner_epoch() >= epoch_before + 2 * k_rounds);
}

// ==============================================================================
// ⑧ B5 压力：多生产者持续投递下，GPU 忙批未完成窗口内执行线程仍能执行后续批次。
//    用执行器的 fence 注册表模拟「在飞 GPU 工作」：探测回调在 g_gpu_done 置位前
//    恒返回 false；投递方等 fence，执行线程须仍能把后续批次（普通 post）泵完。
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, stress_fence_pending_does_not_block_queue) {
    if (!ready("stress_fence_pending_does_not_block_queue")) return;

    auto& ex = gl_submit_executor::instance();
    constexpr uint64_t k_fence_token = 0x5A5A5A5A5A5A5A5Aull;
    constexpr int k_producers = 3;
    constexpr int k_per_producer = 40;
    constexpr int k_total = k_producers * k_per_producer;

    std::atomic<bool> gpu_done{false};
    std::atomic<bool> probe_called{false};
    // 探测回调只在执行线程上被调用（执行器契约）；返回 false 模拟 GPU 忙
    const bool registered = ex.register_fence(k_fence_token, [&](uint64_t token) {
        probe_called = true;
        if (token != k_fence_token) return false;
        return gpu_done.load();
    });
    DEBUG_EXPECT_TRUE(registered);
    DEBUG_EXPECT_EQ(ex.fence_count(), static_cast<size_t>(1));

    std::atomic<int> failed_post{0};
    std::atomic<bool> waiter_done{false};
    std::atomic<bool> waiter_ok{false};
    std::thread waiter([&] {
        waiter_ok = ex.wait_fence(k_fence_token, 10000000ull);  // 10s 超时
        waiter_done = true;
    });

    std::atomic<int> finished{0};
    std::vector<std::thread> producers;
    producers.reserve(k_producers);
    for (int p = 0; p < k_producers; ++p) {
        producers.emplace_back([&] {
            for (int i = 0; i < k_per_producer; ++i) {
                const bool ok = ex.post([&] { finished.fetch_add(1); });
                if (!ok) failed_post.fetch_add(1);
            }
        });
    }

    // 执行线程限时泵完所有后续批次：断言 GPU 忙窗口内队列没被 fence 等待阻塞
    const bool drained = ex.pump_until([&] { return finished.load() >= k_total; }, 15000);
    DEBUG_EXPECT_TRUE(drained);
    DEBUG_EXPECT_EQ(finished.load(), k_total);
    DEBUG_EXPECT_EQ(failed_post.load(), 0);
    // 此时 fence 仍未完成、等待方仍在等：证明队列推进与 fence 等待解耦
    DEBUG_EXPECT_TRUE(ex.fence_count() >= 1);
    DEBUG_EXPECT_FALSE(waiter_done.load());

    // 模拟 GPU 完成：执行线程轮询探测到完成并唤醒投递方
    gpu_done = true;
    const size_t woke = ex.poll_fences();
    DEBUG_EXPECT_EQ(woke, static_cast<size_t>(1));
    const bool waiter_joined = ex.pump_until([&] { return waiter_done.load(); }, 5000);
    waiter.join();
    for (auto& t : producers) t.join();
    DEBUG_EXPECT_TRUE(waiter_joined);
    DEBUG_EXPECT_TRUE(waiter_ok.load());
    DEBUG_EXPECT_TRUE(probe_called.load());
    DEBUG_EXPECT_EQ(ex.fence_count(), static_cast<size_t>(0));

    // B4 读数：执行线程轮询 / 投递方等待（µs）随用例输出
    std::cout << "[提交执行器][B4] fence_poll_count=" << rhi::fence_poll_count()
              << " fence_poll_us=" << rhi::fence_poll_us()
              << " fence_poster_wait_us=" << rhi::fence_poster_wait_us()
              << " fence_poster_wait_us(batch_tail)="
              << rhi::fence_poster_wait_us(rhi::fence_wait_kind::batch_tail)
              << std::endl;

    // C6：交接/撤销须失效在飞 fence 并唤醒投递方，不得悬挂
    constexpr uint64_t k_handover_token = 0x123456789ABCDEFull;
    const bool registered2 = ex.register_fence(k_handover_token, [](uint64_t) { return false; });
    DEBUG_EXPECT_TRUE(registered2);
    std::atomic<bool> handover_waiter_done{false};
    std::atomic<bool> handover_waiter_ok{true};
    std::thread handover_waiter([&] {
        handover_waiter_ok = ex.wait_fence(k_handover_token, 10000000ull);  // 10s 超时
        handover_waiter_done = true;
    });
    // 让等待方先进入 wait_fence
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ex.unregister_owner();  // 撤销执行权：在飞 fence 标失败并唤醒
    handover_waiter.join();  // 投递方须被唤醒并退出，不得悬挂
    DEBUG_EXPECT_TRUE(handover_waiter_done.load());
    DEBUG_EXPECT_FALSE(handover_waiter_ok.load());
    DEBUG_EXPECT_EQ(ex.fence_count(), static_cast<size_t>(0));
    // 恢复执行权供夹具 tear_down 与后续用例使用
    ex.register_owner();
}

// ==============================================================================
// ⑨ R1 加固：探测回调执行期间，析构线程的 unregister_fence 被同一把锁挡住，
//    回调返回后才得以撤销——闭环原 unlock→probe 窗口的 UAF。
//    用原子标志协调，不依赖时序 sleep：探测回调内先置位，再等撤销线程确认已尝试；
//    若探针对执行器无重入且持锁，则撤销线程在探测返回前无法完成 unregister。
// ==============================================================================
DEBUG_TEST_F(gl_submit_executor_fixture, probe_holds_lock_against_unregister) {
    if (!ready("probe_holds_lock_against_unregister")) return;

    auto& ex = gl_submit_executor::instance();
    constexpr uint64_t k_r1_token = 0x7A7A7A7A7A7A7A7Aull;

    std::atomic<bool> probe_entered{false};
    std::atomic<bool> unregister_attempted{false};
    std::atomic<bool> unregister_done{false};
    std::atomic<bool> probe_release{false};
    std::atomic<int> probe_calls{0};

    const bool registered = ex.register_fence(k_r1_token, [&](uint64_t token) {
        if (token != k_r1_token) return false;
        probe_calls.fetch_add(1);
        probe_entered = true;
        // 等撤销线程表明已尝试撤销；持锁探测下它会被挡在 unregister_fence 上。
        while (!unregister_attempted.load()) std::this_thread::yield();
        // 给撤销线程一点时间真正进入 unregister_fence（持锁则必然阻塞在此）。
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        // 探测仍在执行 ⇒ unregister 不可能已完成（若已完成即 R1 UAF 窗口未闭合）。
        DEBUG_EXPECT_FALSE(unregister_done.load());
        probe_release = true;
        return false;  // 保留在册，随后由撤销线程清理
    });
    DEBUG_EXPECT_TRUE(registered);

    std::thread destructor_thread([&] {
        while (!probe_entered.load()) std::this_thread::yield();
        unregister_attempted = true;
        ex.unregister_fence(k_r1_token);
        unregister_done = true;
    });

    const size_t probes = ex.poll_fences();
    DEBUG_EXPECT_EQ(probes, static_cast<size_t>(0));  // 探测返回 false
    DEBUG_EXPECT_EQ(probe_calls.load(), 1);
    destructor_thread.join();
    DEBUG_EXPECT_TRUE(unregister_done.load());
    DEBUG_EXPECT_TRUE(probe_release.load());
    DEBUG_EXPECT_EQ(ex.fence_count(), static_cast<size_t>(0));
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    const int rc = ::debug::test::run_all_tests();

    // 真空跑自描述汇总：N = 因环境未就绪而提前返回的用例数
    std::cout << "[提交执行器] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机无可用 GL 上下文或开关关闭，上述 PASSED 不计覆盖；N=0 ⇒ 真跑）"
              << std::endl;
    return rc;
}
