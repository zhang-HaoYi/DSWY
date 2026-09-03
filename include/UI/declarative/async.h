// ============================================================================
// 声明式异步调度与回投 —— WindowUI 声明式重构 S3 阶段（无阻塞执行）
// ----------------------------------------------------------------------------
// 基于 runtime::thread_pool 的声明式异步三层能力：
//   1. post()        后台线程池提交（内部用 submit_lightweight，无 promise
//                    开销）；池未初始化时优雅降级为同步执行并记日志，不抛异常。
//   2. post_to_ui()  后台 → UI 线程回投。实现一个线程安全的 UI 任务队列，
//                    由 UI 主循环的 drain_ui_tasks() 消费执行回投回调；
//                    window_id::invalid() 走全局队列，便于无窗口测试。
//   3. mount_view()  快捷入口：后台线程完成「声明式编译 + box_solver 布局求解」
//                    （两者均为纯函数），再把结果（控件 model + 已回填 bounds）
//                    经 post_to_ui 回投到 UI 线程交付，使耗时装配不阻塞 UI。
//
// 边界（与 S4 交接）：mount_view 在 UI 线程回投的 on_mounted 回调中交付已编译
// 模型；真实窗口的场景挂载需 SDL 绑定 window_manager（属 S4），此处不代做，
// 从而保持声明式早鸟链路无窗口可测（window_id::invalid() 走全局队列）。
//
// 线程安全要点：
//   * 后台任务与 UI 回投之间用 shared 持有模型，跨线程转移所有权安全；
//   * UI 回投队列以互斥量保护，支持多线程并发入队；
//   * drain_ui_tasks 采「交换出队」策略，先整体摘走队列再执行回调，避免在
//     持锁期间执行用户回调导致死锁，也允许回调中再次入队（下一帧消费）。
//   * 内置控件工厂注册由 control::ensure_builtin_controls()（内部 std::call_once）
//     保障线程安全：后台装配在 compile 前会显式调用它，因此「先注册」不再依赖
//     调用方时序，后台/UI 线程并发首次注册均无数据竞争（见 mount_view）。
// ============================================================================

#pragma once

#include <functional>
#include <cstddef>

#include "UI/Window/window_id.h"

namespace ui {
    struct rect;                 // UI/Window/core/ui_types.h
    namespace control { class model; }
    namespace declarative {
        struct ui_node;          // UI/declarative/ui_node.h

        // ====================================================================
        // 声明式异步调度与回投
        // ====================================================================
        namespace async {

            // 提交后台任务到线程池（内部 submit_lightweight，无 promise 开销）。
            // 返回 true=已提交到后台线程；false=池未初始化已同步降级执行。
            // 无论返回何种，fn 都会被执行（降级时在当前调用线程执行）。
            bool post(std::function<void()> fn);

            // 后台 → UI 线程回投：任务入队（线程安全），由 UI 线程
            // drain_ui_tasks() 消费执行。wid 可为 window_id::invalid()
            // （全局队列，便于无窗口测试/通用回投）。
            void post_to_ui(const ui::window_id& wid, std::function<void()> fn);

            // 便捷重载：向全局队列回投（等价 window_id::invalid()）。
            void post_to_ui(std::function<void()> fn);

            // UI 线程消费回投任务：整体摘走队列并在当前（UI）线程依次执行。
            // 返回本次执行的 UI 任务数（0=队列为空，通常主循环每帧调用一次）。
            size_t drain_ui_tasks();

            // 尚未被消费（仍在队列中）的 UI 任务数（诊断/测试用，非精确并发计数）。
            size_t pending_ui_task_count();

            // 视图异步装配快捷入口：后台完成编译与布局求解，回投 UI 线程交付。
            // 参数：
            //   wid      目标窗口标识；无效/不存在时仍走全局队列交付（便于无窗口
            //            测试）。真实窗口的场景挂载属 S4，此处经 on_mounted 交付。
            //   root     声明式节点树（拷贝，可在后台安全使用）。
            //   on_mounted 回投回调（UI 线程执行）；参数为已编译的根 model 指针，
            //            供调用方检查 bounds / 自行挂载；失败时为 nullptr。
            //   viewport 可选覆盖根节点布局视口（解决 flex 根未声明尺寸的场景）。
            // 返回 true=已提交后台（后台异步；通过 drain_ui_tasks 取回结果）。
            //
            // **异步交付契约（使用前必读）：**
            //   * on_mounted 回调在 UI 线程被异步调用（经由 drain_ui_tasks）。**回调
            //     内捕获/访问的 owner 对象（如场景、窗口上下文、调用方持有数据的宿主）
            //     必须在对应窗口存活期内保持有效，不得携带已析构或被释放的指针/引用。**
            //   * **关窗前必须先确保 on_mounted 已执行完毕、或不再访问将被析构的对象**
            //     （例如先 drain 干净再关闭窗口，避免回调悬垂访问）。
            bool mount_view(const ui::window_id& wid, ui::declarative::ui_node root,
                            std::function<void(ui::control::model*)> on_mounted = {},
                            const ui::rect* viewport = nullptr);

        } // namespace async
    } // namespace declarative
} // namespace ui