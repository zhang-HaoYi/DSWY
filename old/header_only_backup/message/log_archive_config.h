#pragma once

/**
 * @file log_archive_config.h
 * @brief 日志归档配置模块
 * 
 * 提供日志归档的配置选项，包括大小阈值、归档周期、压缩方式和保留期限等
 */

#include <string>
#include <cstdint>
#include <chrono>

namespace MES {

/**
 * @brief 归档触发方式
 */
enum class archive_trigger {
    none = 0,           
    on_startup = 1,     
    on_size = 2,        
    on_time = 4,        
    all = on_startup | on_size | on_time
};

inline archive_trigger operator|(archive_trigger a, archive_trigger b) {
    return static_cast<archive_trigger>(static_cast<int>(a) | static_cast<int>(b));
}

inline archive_trigger operator&(archive_trigger a, archive_trigger b) {
    return static_cast<archive_trigger>(static_cast<int>(a) & static_cast<int>(b));
}

inline bool has_flag(archive_trigger value, archive_trigger flag) {
    return (value & flag) == flag;
}

/**
 * @brief 压缩方式
 */
enum class compression_type {
    none,       
    gzip,      
    zlib       
};

/**
 * @brief 日志归档配置结构体
 */
struct log_archive_config {
    std::string log_dir = "log";                    // 日志目录名（相对于程序所在目录）
    
    size_t max_file_size = 10 * 1024 * 1024;        // 单个日志文件最大大小（字节），默认10MB
    size_t max_archive_count = 10;                  // 每种类型日志保留的最大归档数量
    int retention_days = 30;                        // 归档文件保留天数，0表示永久保留
    
    archive_trigger trigger = archive_trigger::on_startup | archive_trigger::on_size;
    compression_type compression = compression_type::none;  // 压缩方式
    
    bool enable_async_write = true;                 // 是否启用异步写入
    bool enable_timestamp_in_filename = true;       // 文件名是否包含日期（精确到天，每天一个日志文件）
    bool enable_startup_count = true;               // 是否在归档文件名中包含启动次数
    
    size_t check_interval_ms = 5000;                // 检查文件大小的间隔（毫秒）
    size_t flush_interval_ms = 1000;                // 刷新日志到文件的间隔（毫秒）
    size_t max_queue_size = 10000;                  // 日志队列最大大小
    
    static log_archive_config default_config() {
        return log_archive_config{};
    }
    
    static log_archive_config high_performance() {
        log_archive_config config;
        config.max_file_size = 50 * 1024 * 1024;    // 50MB
        config.max_archive_count = 5;
        config.flush_interval_ms = 2000;
        config.check_interval_ms = 10000;
        return config;
    }
    
    static log_archive_config minimal() {
        log_archive_config config;
        config.max_file_size = 5 * 1024 * 1024;     // 5MB
        config.max_archive_count = 3;
        config.retention_days = 7;
        config.compression = compression_type::none;
        return config;
    }
    
    static log_archive_config debug_mode() {
        log_archive_config config;
        config.max_file_size = 100 * 1024 * 1024;   // 100MB
        config.max_archive_count = 20;
        config.retention_days = 0;                  // 永久保留
        config.trigger = archive_trigger::on_startup;
        config.compression = compression_type::none;
        return config;
    }
};

}  // namespace MES
