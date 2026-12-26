// ============================================================================
// 声明式异步调度与回投实现 —— WindowUI 声明式重构 S3 阶段（无阻塞执行）
// ----------------------------------------------------------------------------
// 见 async.h 顶部说明。实现策略：
//   * post() 依赖 runtime::get_pool() 单例；先 is_initialized() 判定，
//     未初始化则原地执行 fn 并记日志降级，从根本上避免抛异常。
//   * UI 回投队列为「互斥量 + deque」全局队列；post_to_ui 并发入队，
//     drain_ui_tasks 交换出队后在 UI（调用）线程顺序执行。
//   * mount_view 在后台线程执行 compile（compiler 内部合并 box_solver 求解），
//     用 shared_ptr 持有模型跨线程转移，再 post_to_ui 回 UI 线程挂载/交付。
// ============================================================================

#include "UI/declarative/async.h"

#include <deque>
#include <memory>
#include <mutex>

#include "UI/declarative/ui_node.h"
#include "UI/declarative/compiler.h"
#include "UI/Window/core/ui_types.h"        // ui::rect
#include "UI/Window/control/model.h"        // ui::control::model（unique_ptr 完整删除）
#include "UI/Window/scene.h"                // control::ensure_builtin_controls（线程安全注册入口）
#include "runtime/thread_pool.hpp"
#include "message/print.hpp"                // LOG_WARN / LOG_INFO

namespace ui {
namespace declarative {
namespace async {

    namespace {

        // ====================================================================
        // UI 线程回投任务队列（全局单一队列，线程安全）
        // ====================================================================
        std::mutex              g_ui_mutex;
        std::deque<std::function<void()>> g_ui_queue;

        // 工厂注册说明：compile() 内部会调用 control::register_builtin_controls()。
        // 旧实现用 static bool 缓存，首次注册不具备线程保护。S3 已改造为
        // control::ensure_builtin_controls()（std::call_once 保证一次且并发安全），
        // mount_view 后台装配在 compile 前显式调用它，从而不再依赖调用方「先注册」
        // 时序：无论后台/UI 线程谁先首次注册，均无数据竞争。

    } // namespace

    // ========================================================================
    // 后台任务提交（线程池）＋ 未初始化时同步降级
    // ========================================================================
    bool post(std::function<void()> fn) {
        if (!fn) return false;

        auto& pool = runtime::get_pool();
        if (pool.is_initialized()) {
            try {
                // 按值递交（不提前 move），以便提交阶段抛异常时 fn 仍可被执行。
                pool.submit_lightweight(fn);
                return true;                   // 已提交到后台线程
            } catch (const std::exception& e) {
                // 兜住提交阶段的异常——典型场景：is_initialized() 判定之后线程池
                // 被并发 shut_down，submit_lightweight 内部再抛「未初始化」。此处
                // 优雅降级为当前线程同步执行并记日志，避免异常向上传播破坏主循环。
                LOG_WARN("declarative::async post 提交后台失败(可能并发 shut_down): {}", e.what());
                fn();
                return false;
            } catch (...) {
                LOG_WARN("declarative::async post 提交后台失败(未知异常)，同步降级执行");
                fn();
                return false;
            }
        }

        // 线程池未初始化：优雅降级为当前线程同步执行，不抛异常。
        LOG_WARN("declarative::async 后台线程池未初始化，post 同步降级执行");
        fn();
        return false;
    }

    // ========================================================================
    // 后台 → UI 线程回投（入队）
    // ========================================================================
    void post_to_ui(const ui::window_id& /*wid*/, std::function<void()> fn) {
        if (!fn) return;
        // 目前采用全局单一队列（wid 仅作预留给未来按窗口分桶的锚点）。
        // 全局队列满足「线程安全、可并发入队」的要求，消费在 UI 线程进行。
        std::lock_guard<std::mutex> lock(g_ui_mutex);
        g_ui_queue.push_back(std::move(fn));
    }

    void post_to_ui(std::function<void()> fn) {
        post_to_ui(ui::window_id::invalid(), std::move(fn));
    }

    // ========================================================================
    // UI 线程消费回投任务
    // ========================================================================
    size_t drain_ui_tasks() {
        // 交换出队：先整体摘走当前队列再执行，避免持锁执行用户回调（死锁/阻塞入队）。
        std::deque<std::function<void()>> batch;
        {
            std::lock_guard<std::mutex> lock(g_ui_mutex);
            batch.swap(g_ui_queue);
        }

        size_t executed = 0;
        for (auto& fn : batch) {
            try {
                fn();
            } catch (const std::exception& e) {
                LOG_WARN("declarative::async UI 回投任务执行异常: {}", e.what());
            } catch (...) {
                LOG_WARN("declarative::async UI 回投任务执行异常(非 std::exception)");
            }
            ++executed;
        }
        return executed;
    }

    size_t pending_ui_task_count() {
        // 返回瞬时快照（并行入队时非精确，仅供诊断）。
        std::lock_guard<std::mutex> lock(g_ui_mutex);
        return g_ui_queue.size();
    }

    // ========================================================================
    // 视图异步装配：后台编译 + 布局求解 → 回投 UI 线程挂载/交付
    // ========================================================================
    bool mount_view(const ui::window_id& wid, ui::declarative::ui_node root,
                    std::function<void(ui::control::model*)> on_mounted,
                    const ui::rect* viewport) {
        auto node = std::make_shared<ui::declarative::ui_node>(std::move(root));
        auto cb   = std::move(on_mounted);
        auto vp   = viewport ? std::make_shared<ui::rect>(*viewport) : nullptr;

        // 后台阶段：compile（内部完成 box_solver 布局求解，纯函数可后台）。
        bool submitted = post([node, wid, cb = std::move(cb), vp]() {
            // S3 线程安全：后台装配前先显式确保内置控件工厂已注册。该注册由
            // std::call_once 保证「只执行一次且并发互斥」，无论 UI 线程是否已注册过，
            // 后台线程首次并发注册均不会发生数据竞争/未定义行为。
            control::ensure_builtin_controls();

            if (vp) {
                // 可选：覆盖根视口（flex 根未声明尺寸时，保证有合理布局视口）。
                auto& d = node->layout.desc;
                if (!d.width_set)  { d.width_set = true; d.width  = vp->width; }
                if (!d.height_set) { d.height_set = true; d.height = vp->height; }
            }

            auto model = ui::declarative::compile(*node);

            // 回投阶段：shared 持有模型跨线程转移到 UI 线程（保留 unique_ptr
            // 所有权，供调用方在 on_mounted 内挂载/转移）。
            auto holder = std::make_shared<std::unique_ptr<ui::control::model>>(
                              std::move(model));

            post_to_ui(wid, [holder, cb]() {
                auto& m = *holder;
                if (!m) {
                    if (cb) cb(nullptr);
                    return;
                }
                // 在 UI 线程交付编译结果（控件 model + 已回填 bounds）。
                // 真实窗口的场景挂载需 SDL 绑定 window_manager（属 S4），此处
                // 统一经 on_mounted 交由调用方决定挂载/更新，keep 无窗口可测。
                // 模型在 holder 中存活至回调返回，on_mounted 需在回调内同步检查。
                if (cb) cb(m.get());
            });
        });
        // post 降级返回 false 时，后台 lambda 已在调用线程同步执行；回投任务会
        // 进入 UI 队列，仍需调用 drain_ui_tasks() 取回（保证 API 一致）。
        return submitted;
    }

} // namespace async
} // namespace declarative
} // namespace ui