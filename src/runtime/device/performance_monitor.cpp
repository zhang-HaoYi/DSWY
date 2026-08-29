// performance_monitor.cpp - 跨平台性能监视器实现

#include "runtime/device/performance_monitor.hpp"

#include <limits>

namespace runtime::device {

namespace {
constexpr std::size_t k_default_window = 120;
}  // namespace

PerformanceMonitor::PerformanceMonitor()
    : window_size_(k_default_window),
      min_ms_(std::numeric_limits<double>::max()),
      max_ms_(0.0),
      frame_start_(clock::now()) {}

PerformanceMonitor::PerformanceMonitor(std::size_t window_size)
    : window_size_(window_size),
      min_ms_(std::numeric_limits<double>::max()),
      max_ms_(0.0),
      frame_start_(clock::now()) {}

void PerformanceMonitor::begin_frame() {
    std::lock_guard<std::mutex> lock(mutex_);
    frame_start_ = clock::now();
}

void PerformanceMonitor::end_frame() {
    double ms = 0.0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ms = std::chrono::duration<double, std::milli>(clock::now() - frame_start_).count();
    }
    push_sample(ms);
}

void PerformanceMonitor::add_sample(double milliseconds_ms) {
    push_sample(milliseconds_ms);
}

void PerformanceMonitor::push_sample(double ms) {
    if (ms < 0.0) ms = 0.0;
    std::lock_guard<std::mutex> lock(mutex_);

    total_ms_ += ms;
    ++count_;
    if (ms < min_ms_) min_ms_ = ms;
    if (ms > max_ms_) max_ms_ = ms;

    if (window_size_ > 0) {
        window_.push_back(ms);
        // 弹出旧样本需同步从累计中扣除（仅统计窗口内平均）
        if (window_.size() > window_size_) {
            window_.pop_front();
            // 简单实现：窗口平均基于 deque 求和，不维护累计窗口和
        }
    }
}

double PerformanceMonitor::average_ms() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (window_size_ > 0 && !window_.empty()) {
        double sum = 0.0;
        for (auto v : window_) sum += v;
        return sum / static_cast<double>(window_.size());
    }
    if (count_ == 0) return 0.0;
    return total_ms_ / static_cast<double>(count_);
}

double PerformanceMonitor::min_ms() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return (count_ == 0) ? 0.0 : min_ms_;
}

double PerformanceMonitor::max_ms() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return (count_ == 0) ? 0.0 : max_ms_;
}

double PerformanceMonitor::fps() const {
    double avg = average_ms();
    return (avg > 0.0) ? (1000.0 / avg) : 0.0;
}

std::size_t PerformanceMonitor::sample_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
}

void PerformanceMonitor::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    total_ms_ = 0.0;
    count_ = 0;
    min_ms_ = std::numeric_limits<double>::max();
    max_ms_ = 0.0;
    window_.clear();
    frame_start_ = clock::now();
}

std::size_t PerformanceMonitor::window_size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return window_size_;
}

void PerformanceMonitor::set_window_size(std::size_t window_size) {
    std::lock_guard<std::mutex> lock(mutex_);
    window_size_ = window_size;
    while (window_.size() > window_size_) window_.pop_front();
}

bool PerformanceMonitor::register_gpu_timer(const char* timer_name, GpuTimerFn fn) {
    if (!timer_name || timer_name[0] == '\0' || !fn) return false;
    (void)timer_name;  // 当前仅一个 GPU 计时位，预留多计时器扩展
    std::lock_guard<std::mutex> lock(gpu_mutex_);
    gpu_timer_ = fn;
    return true;
}

double PerformanceMonitor::last_gpu_ms() const {
    std::lock_guard<std::mutex> lock(gpu_mutex_);
    if (gpu_timer_) {
        last_gpu_ms_ = gpu_timer_();
    }
    return last_gpu_ms_;
}

}  // namespace runtime::device