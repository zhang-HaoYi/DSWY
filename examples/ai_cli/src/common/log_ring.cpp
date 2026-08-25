/**
 * @file log_ring.cpp
 * @brief 线程安全内存日志环实现
 */

#include "src/common/log_ring.h"

#include "src/common/common.h"

namespace app {

void LogRing::add(const std::string& level, const std::string& source,
                  const std::string& msg) {
    auto now = std::chrono::system_clock::now();
    LogEntry entry{
        format_local_time(now),
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch())
            .count(),
        level,
        source,
        msg};
    std::lock_guard<std::mutex> lock(mtx_);
    if (entries_.size() < MAX_ENTRIES) {
        entries_.push_back(std::move(entry));
    } else {
        entries_[next_] = std::move(entry);
        next_ = (next_ + 1) % MAX_ENTRIES;
        full_ = true;
    }
}

std::vector<LogEntry> LogRing::all() const {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!full_) return entries_;
    std::vector<LogEntry> result;
    result.reserve(MAX_ENTRIES);
    for (size_t i = next_; i < MAX_ENTRIES; ++i) result.push_back(entries_[i]);
    for (size_t i = 0; i < next_; ++i) result.push_back(entries_[i]);
    return result;
}

std::vector<LogEntry> LogRing::filter(const std::vector<std::string>& levels) const {
    auto all_logs = all();
    if (levels.empty()) return all_logs;
    std::vector<LogEntry> filtered;
    filtered.reserve(all_logs.size());
    for (const auto& log : all_logs) {
        for (const auto& lv : levels) {
            // 大小写不敏感比较
            if (log.level.size() == lv.size()) {
                bool match = true;
                for (size_t i = 0; i < lv.size(); ++i) {
                    if (std::toupper(static_cast<unsigned char>(log.level[i])) !=
                        std::toupper(static_cast<unsigned char>(lv[i]))) {
                        match = false;
                        break;
                    }
                }
                if (match) {
                    filtered.push_back(log);
                    break;
                }
            }
        }
    }
    return filtered;
}

const char* LogRing::level_str(MES::print_type t) {
    switch (t) {
        case MES::_inf: return "INFO";
        case MES::_log: return "DEBUG";
        case MES::_war: return "WARN";
        case MES::_err: return "ERROR";
        default: return "INFO";
    }
}

// 全局日志环实例
LogRing g_log_ring;

}  // namespace app