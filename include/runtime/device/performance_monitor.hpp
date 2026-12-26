// performance_monitor.hpp - 跨平台性能监视接口
//
// 提供统一的 CPU 侧性能采样能力（帧时间、帧率、均值/最值、CPU 占用估算），
// 基于 std::chrono 实现，全平台可用。GPU 侧计时作为预留扩展点：
//   - 通过注册 gpu_timer 回调 / GpuProbe 子类在后续版本接入具体后端。
// 本类线程安全，可在任意线程调用。

#pragma once

#include "../../config.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>

namespace runtime::device {

// 跨平台简易性能监视器
class DSWY_API PerformanceMonitor {
public:
    using clock = std::chrono::steady_clock;

    PerformanceMonitor();
    explicit PerformanceMonitor(std::size_t window_size);

    // 记录一帧 / 一个采样周期开始
    void begin_frame();
    // 记录一帧 / 一个采样周期结束，并纳入统计
    void end_frame();
    // 手动提交一个耗时样本（单位：毫秒）
    void add_sample(double milliseconds_ms);

    // 当前平均耗时（毫秒）
    double average_ms() const;
    // 最小耗时（毫秒）
    double min_ms() const;
    // 最大耗时（毫秒）
    double max_ms() const;

    // 平均帧率（每秒帧数），基于最近一次 end_frame 的临时窗口估算
    double fps() const;
    // 自复位以来的采样次数
    std::size_t sample_count() const;

    // 重置全部统计数据
    void reset();

    // 历史窗口的大小（样本数），0 表示不做窗口统计（用累计平均）
    std::size_t window_size() const;
    void set_window_size(std::size_t window_size);

    // —— 预留扩展点 ——
    // GPU 计时采样回调签名（毫秒）。上层可注册具体后端实现，
    // 例如在 end_frame 内调用 cpu_percent() 前先采集 gpu_ms。
    using GpuTimerFn = double (*)();
    // 注册一个 GPU 计时回调，返回是否成功（已存在同名则失败）
    bool register_gpu_timer(const char* timer_name, GpuTimerFn fn);
    // 获取最近一次采样的 GPU 耗时（毫秒），无回调返回 -1
    double last_gpu_ms() const;

private:
    // 提交样本内部的实现（加锁版本）
    void push_sample(double ms);

    std::size_t window_size_;
    std::deque<double> window_;    // 滑动窗口样本
    mutable std::mutex mutex_;

    double total_ms_ = 0.0;        // 累计耗时
    std::size_t count_ = 0;        // 累计样本数
    double min_ms_ = 0.0;
    double max_ms_ = 0.0;

    std::chrono::steady_clock::time_point frame_start_;

    // GPU 计时扩展点
    mutable std::mutex gpu_mutex_;
    GpuTimerFn gpu_timer_ = nullptr;
    mutable double last_gpu_ms_ = -1.0;
};

}  // namespace runtime::device