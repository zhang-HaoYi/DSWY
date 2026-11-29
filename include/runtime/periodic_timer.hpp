/**
 * @file periodic_timer.hpp
 * @brief 周期定时采样抽象（方案 §4.3「定时/周期采样抽象 → runtime」）
 *
 * 定位：把「按固定周期在独立线程回调」这件反复出现的样板收敛到 runtime。
 * 示例侧用它驱动各话题频率（scan ≤10 Hz × 500 点、点云/深度 ≤5 Hz 单帧 ≤128 KB、
 * odom/battery/tf 等小状态低频 JSON），方案 §4.4 的性能预算即以此落频。
 *
 * 设计口径：
 *   · **独立线程 + 固定节拍**：每个周期在创建出来的线程里跑一次回调，
 *     不在调用方线程里排队，故不占用 UI 帧时间。
 *   · **绝对时刻调度（不累积漂移）**：第 n 次触发的目标时刻 = start 时刻 + n*period，
 *     回调耗时若小于周期则长期频率精确等于设定值；若某次回调超过一个周期，
 *     跳过已错过的节拍并计数 `late_ticks`（不会连发补齐，避免雪崩）。
 *   · **stop() 必须 join 且幂等**：可在任意线程重复调用；stop 返回后保证回调
 *     不再被调用（析构亦调用 stop）。
 *   · **回调内不得阻塞**（文档硬约束）：回调跑在定时线程上，阻塞会直接推迟
 *     后续触发并抬高 `late_ticks`。需要阻塞的工作请自行 post 到 runtime::thread_pool。
 *   · **不抛异常穿透**：回调抛出的异常被吞掉并计入 `errors`（定时线程不能死）。
 *
 * 统计（供检查点/终端页取证）：
 *   trigger_count     已执行的回调次数
 *   skipped_ticks     因回调超时被跳过的节拍数
 *   late_ticks        实际触发时刻落后目标时刻超过「半个周期」的次数
 *   max_jitter_ms     观察到的最大绝对抖动（正=晚、负=早），毫秒
 *   avg_jitter_ms     平均绝对抖动（毫秒）
 *   errors            回调抛异常的次数
 *
 * 用法：
 * @code
 * runtime::periodic_timer t(std::chrono::milliseconds(100), [] { ... });
 * t.start();
 * ...
 * t.stop();                       // join，幂等
 * auto s = t.stats();             // 取证
 * @endcode
 *
 * 线程安全：start/stop/set_period/stats 均线程安全；回调内部访问共享数据需自行加锁。
 */

#pragma once

#include "../config.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace runtime {

/// 定时器统计快照
struct periodic_timer_stats {
    std::uint64_t trigger_count = 0;   ///< 已执行回调次数
    std::uint64_t skipped_ticks = 0;   ///< 因回调超时被跳过的节拍
    std::uint64_t late_ticks = 0;      ///< 落后目标时刻超过半周期的次数
    std::uint64_t errors = 0;          ///< 回调抛异常次数
    double max_jitter_ms = 0.0;        ///< 最大绝对抖动（毫秒）
    double avg_jitter_ms = 0.0;        ///< 平均绝对抖动（毫秒）
    double period_ms = 0.0;            ///< 当前周期（毫秒）

    /// 实测频率（Hz）= 触发次数 / 已运行秒数（由调用方传入运行时长）
    double hz(double elapsed_sec) const noexcept {
        if (elapsed_sec <= 0.0) return 0.0;
        return static_cast<double>(trigger_count) / elapsed_sec;
    }

    /// 一行文本（日志/终端页口径）
    std::string format(const std::string& name = std::string()) const;
};

/**
 * @brief 周期定时器（独立线程 + 绝对时刻调度）
 */
class MYLIB_API periodic_timer {
public:
    using callback_type = std::function<void()>;
    using clock = std::chrono::steady_clock;

    periodic_timer() = default;

    /**
     * @param period 周期（> 0；<= 0 时钳到 1 ms）
     * @param cb     每次触发的回调（不得阻塞；抛出的异常被吞掉并计入 errors）
     * @param name   名称（仅用于日志/统计标识，可为空）
     */
    explicit periodic_timer(std::chrono::milliseconds period, callback_type cb,
                            std::string name = std::string());

    /**
     * @brief 按频率（Hz）构造
     *
     * 与毫秒构造重载并存：`periodic_timer t(10, cb, "scan")` 里的 int 不是
     * `std::chrono::milliseconds` 的隐式可转换类型（工期构造是 explicit），
     * 因此不会被误解析；`std::chrono::milliseconds` 实参也不会匹配本重载。
     *
     * @param hz   频率（Hz；<= 0 时钳到 1 Hz）
     */
    periodic_timer(double hz, callback_type cb, std::string name = std::string());

    /// 便捷构造：按频率（Hz）给周期（等价于 double 重载）
    static periodic_timer from_hz(double hz, callback_type cb,
                                  std::string name = std::string());

    /// 析构自动 stop（join）
    ~periodic_timer();

    periodic_timer(const periodic_timer&) = delete;
    periodic_timer& operator=(const periodic_timer&) = delete;

    /// 启动（已运行时为空操作）。返回 false 表示线程创建失败。
    bool start();

    /// 停止并 join（幂等，可在任意线程调用；返回后回调不再被调用）
    void stop();

    /// 是否运行中
    bool is_running() const { return running_.load(); }

    /**
     * @brief 改周期（运行中亦可；下一拍起按新周期重排绝对时刻）
     * @param period 周期（<= 0 时钳到 1 ms）
     */
    void set_period(std::chrono::milliseconds period);

    /// 按频率设置周期（Hz <= 0 时钳到 1 Hz）
    void set_hz(double hz);

    /// 当前周期（毫秒）
    std::chrono::milliseconds period() const;

    /// 当前频率（Hz）
    double hz() const;

    /// 名称
    const std::string& name() const { return name_; }

    /// 统计快照
    periodic_timer_stats stats() const;

    /// 累计触发次数（快捷访问，免拷贝）
    std::uint64_t trigger_count() const { return trigger_count_.load(); }

    /**
     * @brief 立即触发一次（在调用方线程同步执行，不计入 trigger_count）
     *
     * 供「启动瞬间先出一帧」的场景使用，避免首帧空窗。
     */
    void trigger_now() {
        if (cb_) cb_();
    }

private:
    void loop();

    mutable std::mutex mtx_;                 ///< 保护 cb_/period_/name_
    std::condition_variable cv_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    bool stop_requested_ = false;
    bool period_changed_ = false;

    std::chrono::milliseconds period_{100};
    callback_type cb_;
    std::string name_;

    std::atomic<std::uint64_t> trigger_count_{0};
    std::atomic<std::uint64_t> skipped_ticks_{0};
    std::atomic<std::uint64_t> late_ticks_{0};
    std::atomic<std::uint64_t> errors_{0};
    mutable std::atomic<double> max_jitter_ms_{0.0};
    mutable std::atomic<double> sum_abs_jitter_ms_{0.0};
    mutable std::atomic<std::uint64_t> jitter_samples_{0};
};

} // namespace runtime
