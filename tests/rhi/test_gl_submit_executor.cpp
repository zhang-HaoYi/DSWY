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
//
// 口径：无可用 GL 上下文时用例提前返回 = debug::test 记 PASS 但不构成覆盖，
// main 末尾打印自描述汇总行（判覆盖须连它一起读，N=0 才是真跑）。
// ==============================================================================

#include <atomic>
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

    constexpr int k_case_total = 7;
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
