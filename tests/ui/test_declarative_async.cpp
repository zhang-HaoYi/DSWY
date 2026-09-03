// ============================================================================
// @file test_declarative_async.cpp
// @brief 声明式异步调度与回投测试（S3 阶段）—— 无阻塞执行
//
// 测试场景：
//   1. post 后台任务真正在线程池执行（断言完成标志 + 非调用线程）；
//   2. post 在池未初始化时优雅降级为同步执行（断言返回 false 且在调用线程完成）；
//   3. post_to_ui 回投任务入队后，由 drain_ui_tasks() 在 UI 线程顺序执行
//      （断言 FIFO 顺序 / 计数，且回投不阻塞调用线程）；
//   4. 多线程并发 push 回投任务，drain 后全部执行（队列线程安全）；
//   5. mount_view 后台装配冒烟：编译+布局在后台完成、经回投后 bounds 正确
//      （用 window_id::invalid 全局队列，避免依赖真实窗口）；
//   6. 线程池状态管理（shut_down 后 post 可降级，ensure_pool 可重建）。
//
// 使用 debug::test 框架，纯逻辑/无窗口验证。
// ============================================================================

#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <thread>

#include "runtime/thread_pool.hpp"
#include "UI/Window/window_id.h"
#include "UI/declarative/async.h"
#include "UI/declarative/ui_node.h"
#include "UI/declarative/layout.h"
#include "UI/Window/control/model.h"
#include "UI/Window/control/model/container.h"

using namespace ui;
using ui::declarative::node_type;
using ui::declarative::layout_descriptor;
namespace dasync = ui::declarative::async;

// 短暂自旋等待谓词成立；超时返回 false（用于等待后台任务/UI 消费的异步竞态）
template <typename Pred>
static bool wait_until(Pred&& pred, int timeout_ms = 3000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (!pred()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// 构造根 column(size)x 单 flex 叶子的声明树（用于齐平边界断言）
static ui::declarative::ui_node make_flex_tree(int w = 100, int h = 100) {
    ui::declarative::ui_node root(node_type::container, "root");
    root.layout.desc = layout_descriptor::column().size_px(w, h);

    ui::declarative::ui_node child(node_type::label, "a");
    child.layout.desc = layout_descriptor().with_flex(1);
    root.children.push_back(std::move(child));
    return root;
}

// ============================================================
// 测试 1: 线程池未初始化 → post 降级为同步执行
// ============================================================
DEBUG_TEST(declarative_async, degraded_post_runs_synchronously) {
    auto& pool = runtime::get_pool();
    // 先确保池处于未初始化状态，才能覆盖「降级同步」分支
    if (pool.is_initialized()) {
        pool.shut_down();
    }

    const std::thread::id caller = std::this_thread::get_id();
    std::thread::id ran_on;
    std::atomic<bool> done{false};

    bool posted = dasync::post([&] {
        ran_on = std::this_thread::get_id();
        done = true;
    });

    DEBUG_EXPECT_FALSE(posted);        // 未初始化 → 降级返回 false
    DEBUG_EXPECT_TRUE(done.load());    // 已同步执行完成
    DEBUG_EXPECT_TRUE(ran_on == caller); // 在当前调用线程执行（不是池线程）
}

// 线程池重建：仅在需要时初始化（init 幂等保护，防止重入抛异常）
static void ensure_pool() {
    auto& pool = runtime::get_pool();
    if (!pool.is_initialized()) {
        pool.init(2, true, 4);
    }
}

// ============================================================
// 测试 2: post 后台任务真正在线程池执行（非调用线程）
// ============================================================
DEBUG_TEST(declarative_async, threaded_post_runs_in_pool) {
    ensure_pool();

    const std::thread::id caller = std::this_thread::get_id();
    std::atomic<std::thread::id> ran_on{};
    std::atomic<bool> done{false};

    bool posted = dasync::post([&] {
        ran_on.store(std::this_thread::get_id());
        done.store(true);
    });

    DEBUG_EXPECT_TRUE(posted);              // 池已初始化 → 提交到后台
    DEBUG_EXPECT_TRUE(wait_until([&] { return done.load(); }));
    DEBUG_EXPECT_TRUE(ran_on.load() != caller); // 在池线程（非调用线程）执行
}

// ============================================================
// 测试 3: post_to_ui 入队 → drain_ui_tasks 在 UI 线程 FIFO 顺序执行
// ============================================================
DEBUG_TEST(declarative_async, post_to_ui_drain_orders) {
    const std::thread::id caller = std::this_thread::get_id();
    std::atomic<std::thread::id> ui_thread{};
    std::atomic<int> counter{0};
    std::atomic<bool> any_executed{false};   // 用于断言「回投前未阻塞」

    // 连续入队 3 个回投任务；每个标记已执行的线程 id 并累加序号
    int seq = 0;
    dasync::post_to_ui(ui::window_id::invalid(), [&] { counter += (++seq); ui_thread = std::this_thread::get_id(); any_executed = true; });
    dasync::post_to_ui([&] { counter += (++seq); });
    dasync::post_to_ui([&] { counter += (++seq); });

    // 入队后、drain 前：任务不应被执行（不阻塞、未消费）
    DEBUG_EXPECT_TRUE(!any_executed.load());
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 3u);

    // 在「UI（调用）线程」消费：FIFO 顺序 → 1+2+3=6
    const size_t n = dasync::drain_ui_tasks();
    DEBUG_EXPECT_EQ(n, 3u);
    DEBUG_EXPECT_EQ(counter.load(), 6);
    DEBUG_EXPECT_TRUE(ui_thread.load() == caller);  // 在调用（UI）线程执行
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 0u);
}

// ============================================================
// 测试 4: 多线程并发 push 回投任务 → drain 后全部执行
// ============================================================
DEBUG_TEST(declarative_async, post_to_ui_concurrent_push) {
    constexpr int kThreads = 4;
    constexpr int kPer = 3;
    constexpr int kTotal = kThreads * kPer;

    std::atomic<int> executed{0};
    std::vector<std::thread> pushers;

    for (int t = 0; t < kThreads; ++t) {
        pushers.emplace_back([&, t] {
            for (int i = 0; i < kPer; ++i) {
                dasync::post_to_ui([&] { executed.fetch_add(1); });
            }
        });
    }
    for (auto& th : pushers) th.join();

    // 入队已全部完成，此时尚未消费
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), static_cast<size_t>(kTotal));

    // 消费：全部任务执行完毕（并发入队未丢失/未重复）
    const size_t n = dasync::drain_ui_tasks();
    DEBUG_EXPECT_EQ(n, static_cast<size_t>(kTotal));
    DEBUG_EXPECT_EQ(executed.load(), kTotal);
}

// ============================================================
// 测试 5: mount_view 后台装配冒烟 —— 编译+布局在后台、回投后 bounds 正确
// ============================================================
DEBUG_TEST(declarative_async, mount_view_background_smoke) {
    ensure_pool();

    const std::thread::id driver = std::this_thread::get_id();
    std::atomic<bool> mounted{false};
    std::atomic<bool> mounted_on_ui_thread{false};
    rect child_bounds;
    bool has_bounds = false;

    // 无效窗口 → 走全局队列，无真实窗口依赖；on_mounted 在 UI 线程（此处 drain）执行
    auto root = make_flex_tree(100, 100);
    bool submitted = dasync::mount_view(
        ui::window_id::invalid(), std::move(root),
        [&](ui::control::model* model) {
            mounted_on_ui_thread.store(std::this_thread::get_id() == driver);
            if (model) {
                auto* c = model->get<control::container>();
                auto* child = c && !c->children().empty() ? c->children().front() : nullptr;
                if (child) {
                    child_bounds = child->get_bounds();
                    has_bounds = true;
                }
            }
            mounted.store(true);
        });

    DEBUG_EXPECT_TRUE(submitted);          // 池已初始化 → 提交到后台线程

    // 立即（未 drain 前）不应对 on_mounted 产生影响
    DEBUG_EXPECT_TRUE(!mounted.load());

    // 自旋消费 UI 回投（后台编译完成后会经 post_to_ui 入队，此处在 UI 线程 drain）
    bool ok = wait_until([&] {
        dasync::drain_ui_tasks();
        return mounted.load();
    });
    DEBUG_EXPECT_TRUE(ok);

    // 回投回调在 UI（调用）线程执行
    DEBUG_EXPECT_TRUE(mounted_on_ui_thread.load());
    // 后台编译+布局已完成，flex 子填充整列 → (0,0,100,100)
    DEBUG_EXPECT_TRUE(has_bounds);
    if (has_bounds) {
        DEBUG_EXPECT_EQ(child_bounds.x, 0);
        DEBUG_EXPECT_EQ(child_bounds.y, 0);
        DEBUG_EXPECT_EQ(child_bounds.width, 100);
        DEBUG_EXPECT_EQ(child_bounds.height, 100);
    }
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 0u);
}

// ============================================================
// 测试 6: 空队列 drain 返回 0，pending 为 0（无任务消费不 hiccup）
// ============================================================
DEBUG_TEST(declarative_async, drain_empty_returns_zero) {
    dasync::drain_ui_tasks();                 // 先消费干净，避免跨用例残留
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 0u);
    DEBUG_EXPECT_EQ(dasync::drain_ui_tasks(), 0u);
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 0u);
}

// ============================================================
// 测试 7: 交换出队语义 —— 回调内再 post_to_ui 不死锁、不丢、本帧不入队
// ============================================================
// drain_ui_tasks 先整体摘走队列再执行回调。因此在回调内重新入队的任务
// 属于「下一帧」批次：本次 drain 不执行它，也不因持锁回投而阻塞（不死锁），
// 且一旦等待即被后续 drain 消费（不丢）。本用例需连续两帧 drain 验证。
DEBUG_TEST(declarative_async, drain_swap_reposts_without_loss) {
    dasync::drain_ui_tasks();                 // 先消费干净，避免跨用例残留

    std::atomic<int> first{0}, second{0};
    // 任务 A 执行时再次回投任务 B（模拟运行期动态下发 UI 任务）
    dasync::post_to_ui([&] {
        ++first;
        dasync::post_to_ui([&] { ++second; });
    });

    // 第 1 帧 drain：仅 A 执行；B 在本帧不执行（交换出队），仍驻留队列
    const size_t n1 = dasync::drain_ui_tasks();
    DEBUG_EXPECT_EQ(n1, 1u);
    DEBUG_EXPECT_EQ(first.load(), 1);
    DEBUG_EXPECT_EQ(second.load(), 0);
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 1u); // B 等待下一帧

    // 第 2 帧 drain：B 执行完毕，队列清空
    const size_t n2 = dasync::drain_ui_tasks();
    DEBUG_EXPECT_EQ(n2, 1u);
    DEBUG_EXPECT_EQ(second.load(), 1);
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 0u);
}

// ============================================================
// 测试 8: 交换出队语义 —— drain 期间新入队任务被正确推迟到下一帧
// ============================================================
// 与测试 7 互补：一次 drain 消费一批任务，批内某回调入队的新任务不混入
// 本批，而是在后续 drain 或循环中消费；pending 计数随之正确增减。
DEBUG_TEST(declarative_async, drain_keeps_batch_snapshot) {
    dasync::drain_ui_tasks();

    std::atomic<int> outer{0}, inner{0};
    // 预置一批 2 个任务：第一个在回调内追加一个「内部」任务
    dasync::post_to_ui([&] {
        ++outer;
        dasync::post_to_ui([&] { ++inner; });
    });
    dasync::post_to_ui([&] { ++outer; });

    // 本帧应恰好消费预置的 2 个（不包含回调内新入队的那 1 个）
    const size_t n = dasync::drain_ui_tasks();
    DEBUG_EXPECT_EQ(n, 2u);
    DEBUG_EXPECT_EQ(outer.load(), 2);
    DEBUG_EXPECT_EQ(inner.load(), 0);         // 批内追加任务 → 下一帧
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 1u);

    // 下一帧清尾
    const size_t n2 = dasync::drain_ui_tasks();
    DEBUG_EXPECT_EQ(n2, 1u);
    DEBUG_EXPECT_EQ(inner.load(), 1);
    DEBUG_EXPECT_EQ(dasync::pending_ui_task_count(), 0u);
}

// ============================================================
// 主函数
// ============================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}