/**
 * @file log_ring.h
 * @brief ai-cli 线程安全内存日志环
 *
 * 供 GET /api/logs 查询，前端轮询展示。服务端 run_server 注册 MES 输出回调
 * 将全部 LOG_* 镜像写入环形缓冲区。
 */

#pragma once

#include <cctype>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "message/print.hpp"

namespace app {

/// 单条日志记录（字段与前端期望对齐）
struct LogEntry {
    std::string timestamp;  ///< 可读时间字符串
    int64_t ts;             ///< 毫秒级时间戳
    std::string level;      ///< DEBUG / INFO / WARN / ERROR
    std::string source;     ///< 来源（文件:行号 或标签）
    std::string message;    ///< 日志正文
};

/// 线程安全环形日志缓冲区，最多保留 1000 条
class LogRing {
public:
    static constexpr size_t MAX_ENTRIES = 1000;

    /// 添加一条日志（自动填充时间戳）
    void add(const std::string& level, const std::string& source,
             const std::string& msg);

    /// 取出全部日志（按时间顺序）
    std::vector<LogEntry> all() const;

    /// 按级别过滤日志（空列表表示不过滤）
    std::vector<LogEntry> filter(const std::vector<std::string>& levels) const;

    /// 将 MES 日志级别枚举映射为前端期望的字符串
    static const char* level_str(MES::print_type t);

private:
    std::vector<LogEntry> entries_;
    mutable std::mutex mtx_;
    size_t next_ = 0;
    bool full_ = false;
};

/// 全局日志环实例（服务端 run_server 注册回调写入；training_ipc 记录过程日志）
extern LogRing g_log_ring;

}  // namespace app