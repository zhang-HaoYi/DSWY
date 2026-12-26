/**
 * @file periodic_timer.cpp
 * @brief 周期定时采样实现（独立线程 + 绝对时刻调度）
 */

#include "runtime/periodic_timer.hpp"

#include <cmath>
#include <cstdio>
#include <exception>

#include "message/print.hpp"

namespace runtime {

namespace {

std::chrono::milliseconds clamp_period(std::chrono::milliseconds p) {
    if (p.count() <= 0) return std::chrono::milliseconds(1);
    return p;
}

double period_ms_of(double hz) {
    if (!(hz > 0.0)) hz = 1.0;
    return 1000.0 / hz;
}

} // namespace

std::string periodic_timer_stats::format(const std::string& name) const {
    char buf[384];
    std::snprintf(buf, sizeof(buf),
                  "timer=%s period=%.1fms triggers=%llu skipped=%llu late=%llu "
                  "errors=%llu max_jitter=%.3fms avg_jitter=%.3fms",
                  name.empty() ? "-" : name.c_str(), period_ms,
                  static_cast<unsigned long long>(trigger_count),
                  static_cast<unsigned long long>(skipped_ticks),
                  static_cast<unsigned long long>(late_ticks),
                  static_cast<unsigned long long>(errors),
                  max_jitter_ms, avg_jitter_ms);
    return std::string(buf);
}

// ============================================================
// 构造/析构
// ============================================================

periodic_timer::periodic_timer(std::chrono::milliseconds period,
                               callback_type cb, std::string name)
    : period_(clamp_period(period))
    , cb_(std::move(cb))
    , name_(std::move(name)) {}

periodic_timer::periodic_timer(double hz, callback_type cb, std::string name)
    : period_(clamp_period(std::chrono::milliseconds(
          static_cast<std::int64_t>(period_ms_of(hz) + 0.5))))
    , cb_(std::move(cb))
    , name_(std::move(name)) {}

periodic_timer periodic_timer::from_hz(double hz, callback_type cb, std::string name) {
    return periodic_timer(hz, std::move(cb), std::move(name));
}

periodic_timer::~periodic_timer() {
    stop();
}

// ============================================================
// 启停
// ============================================================

bool periodic_timer::start() {
    if (running_.load()) return true;
    if (!cb_) return false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        stop_requested_ = false;
        period_changed_ = false;
    }
    running_.store(true);
    try {
        thread_ = std::thread([this]() { loop(); });
    } catch (...) {
        running_.store(false);
        return false;
    }
    return true;
}

void periodic_timer::stop() {
    bool expected_running = true;
    if (!running_.compare_exchange_strong(expected_running, false)) {
        // 未运行：若线程对象仍在（重复 stop），也要 join 干净
        if (thread_.joinable()) thread_.join();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mtx_);
        stop_requested_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

// ============================================================
// 周期
// ============================================================

void periodic_timer::set_period(std::chrono::milliseconds period) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        period_ = clamp_period(period);
        period_changed_ = true;
    }
    cv_.notify_all();
}

void periodic_timer::set_hz(double hz) {
    const double ms = period_ms_of(hz);
    set_period(std::chrono::milliseconds(static_cast<std::int64_t>(ms + 0.5)));
}

std::chrono::milliseconds periodic_timer::period() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return period_;
}

double periodic_timer::hz() const {
    const auto p = period();
    if (p.count() <= 0) return 0.0;
    return 1000.0 / static_cast<double>(p.count());
}

// ============================================================
// 统计
// ============================================================

periodic_timer_stats periodic_timer::stats() const {
    periodic_timer_stats s;
    s.trigger_count = trigger_count_.load();
    s.skipped_ticks = skipped_ticks_.load();
    s.late_ticks = late_ticks_.load();
    s.errors = errors_.load();
    s.max_jitter_ms = max_jitter_ms_.load();
    const std::uint64_t n = jitter_samples_.load();
    s.avg_jitter_ms = (n > 0) ? (sum_abs_jitter_ms_.load() / static_cast<double>(n)) : 0.0;
    s.period_ms = static_cast<double>(period().count());
    return s;
}

// ============================================================
// 线程主体（绝对时刻调度）
// ============================================================

void periodic_timer::loop() {
    callback_type cb;
    std::string label;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        cb = cb_;
        label = name_;
    }

    std::unique_lock<std::mutex> lock(mtx_);
    auto next = clock::now() + period_;

    while (!stop_requested_) {
        // 等待到目标时刻（支持中途改周期：按新周期重排）
        while (!stop_requested_) {
            if (cv_.wait_until(lock, next, [this]() {
                    return stop_requested_ || period_changed_;
                })) {
                if (stop_requested_) break;
                if (period_changed_) {
                    period_changed_ = false;
                    next = clock::now() + period_;
                }
            } else {
                break;   // 到期
            }
        }
        if (stop_requested_) break;

        const auto now = clock::now();
        const auto period_now = period_;
        lock.unlock();

        // 抖动（正=晚，负=早）
        const double jitter = std::chrono::duration<double, std::milli>(now - next).count();
        {
            const double abs_j = std::fabs(jitter);
            if (abs_j > max_jitter_ms_.load()) max_jitter_ms_.store(abs_j);
            sum_abs_jitter_ms_.store(sum_abs_jitter_ms_.load() + abs_j);
            jitter_samples_.fetch_add(1);
            if (abs_j > static_cast<double>(period_now.count()) * 0.5) {
                late_ticks_.fetch_add(1);
            }
        }

        if (cb) {
            // 回调异常不得穿透定时线程，也不得完全静默：首错与每 100 次错误打
            // 一条可读日志（含定时器名、触发次数与异常文本），其余由 errors_ 计数。
            try {
                cb();
            } catch (const std::exception& e) {
                const std::uint64_t err_count = errors_.fetch_add(1) + 1;
                if (err_count == 1 || err_count % 100 == 0) {
                    print(MES::_err,
                          "<periodic_timer> 回调异常 timer={} trigger={} errors={} what={}",
                          label.empty() ? std::string("-") : label,
                          trigger_count_.load(), err_count, e.what());
                }
            } catch (...) {
                const std::uint64_t err_count = errors_.fetch_add(1) + 1;
                if (err_count == 1 || err_count % 100 == 0) {
                    print(MES::_err,
                          "<periodic_timer> 回调未知异常 timer={} trigger={} errors={}",
                          label.empty() ? std::string("-") : label,
                          trigger_count_.load(), err_count);
                }
            }
        }
        trigger_count_.fetch_add(1);

        lock.lock();
        if (stop_requested_) break;

        // 推进目标时刻：跳到「下一个尚未错过的整拍」，错过的计入 skipped
        next += period_now;
        const auto after = clock::now();
        if (after > next) {
            const auto behind =
                std::chrono::duration_cast<std::chrono::milliseconds>(after - next).count();
            const auto period_count = period_now.count();
            if (period_count > 0 && behind > 0) {
                const std::uint64_t skip =
                    static_cast<std::uint64_t>(behind / period_count);
                if (skip > 0) {
                    skipped_ticks_.fetch_add(skip);
                    next += period_now * static_cast<std::int64_t>(skip);
                }
            }
        }
    }
    lock.unlock();
    running_.store(false);
}

} // namespace runtime
