/**
 * @file cleanup_guard.h
 * @brief 退出路径的 RAII 收尾守卫（T8：清 T7 质量轮遗留项③）
 *
 * 问题：role_run.cpp 的成功路径靠显式调用 cleanup() 收尾，但 main.cpp 的顶层
 * `catch (...)` 会吞掉非 std::exception 的异常并直接 return 3，此时 cleanup()
 * 根本没机会执行 —— 进程虽然会被 ~LlamaServer 兜住，但注册表条目与闸门记账
 * 会残留（理论上限，实测未复现，仍属必须封堵的开口）。
 *
 * 做法：start() 成功后立刻构造本守卫，析构时调用收尾逻辑，于是任何栈展开
 * （return / throw / 非 std::exception 的 throw 被层层展开到顶层）都保证执行一次。
 *
 * 语义要点：
 *   - 幂等：dismiss() 之后（或已经 fire 过一次后）不再重复执行；
 *   - 析构里绝不抛出：内部 catch(...) 全部吞掉，避免 terminate；
 *   - 只持有 std::function，不引入任何新依赖，不参与停机链（C5 语义不变）。
 *
 * 强杀场景（T11）：外部 Stop-Process -Force 或异常崩溃时栈不展开，本守卫不会
 * 执行；该场景改由 roles/job_object_guard.h 的 Windows Job Object（KILL_ON_JOB_CLOSE）
 * 在进程死时自动收割 llama-server。两者互补：本守卫覆盖正常栈展开路径，Job
 * Object 覆盖进程被直接终结的路径；注册表死条目由 run_registry 的启动期 prune
 * 清理。本守卫语义保持不变。
 */

#pragma once

#include <exception>
#include <functional>
#include <utility>

namespace lingshu {

/// 作用域退出时执行一次收尾动作（可提前 dismiss 取消）
class CleanupGuard {
public:
    explicit CleanupGuard(std::function<void()> action) : action_(std::move(action)) {}

    CleanupGuard(const CleanupGuard&) = delete;
    CleanupGuard& operator=(const CleanupGuard&) = delete;

    ~CleanupGuard() {
        // 析构绝不抛出：收尾失败只吞掉，不能让栈展开变成 terminate
        try {
            fire();
        } catch (...) {
        }
    }

    /// 显式执行一次（之后析构不再执行）
    void fire() {
        if (!armed_) return;
        armed_ = false;
        if (action_) action_();
    }

    /// 取消收尾（例如已由显式 cleanup 处理完）
    void dismiss() { armed_ = false; }

    bool armed() const { return armed_; }

private:
    std::function<void()> action_;
    bool armed_ = true;
};

}  // namespace lingshu
