#pragma once

/**
 * @file log_archive_config.hpp
 * @brief 日志归档配置模块
 * 
 * 提供日志归档的配置选项，包括大小阈值、归档周期、压缩方式和保留期限等
 */

#include <string>
#include <cstdint>
#include <chrono>

namespace MES {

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

    enum class compression_type {
        none,
        gzip,
        zlib
    };

    struct log_archive_config {
        std::string log_dir = "log";
        size_t max_file_size = 10 * 1024 * 1024;
        size_t max_archive_count = 10;
        int retention_days = 30;
        
        archive_trigger trigger = archive_trigger::on_startup | archive_trigger::on_size;
        compression_type compression = compression_type::none;
        
        bool enable_async_write = true;
        bool enable_timestamp_in_filename = true;
        bool enable_startup_count = true;
        
        size_t check_interval_ms = 5000;
        size_t flush_interval_ms = 1000;
        size_t max_queue_size = 10000;
        
        static log_archive_config default_config() {
            return log_archive_config{};
        }
        
        static log_archive_config high_performance() {
            log_archive_config config;
            config.max_file_size = 50 * 1024 * 1024;
            config.max_archive_count = 5;
            config.flush_interval_ms = 2000;
            config.check_interval_ms = 10000;
            return config;
        }
        
        static log_archive_config minimal() {
            log_archive_config config;
            config.max_file_size = 5 * 1024 * 1024;
            config.max_archive_count = 3;
            config.retention_days = 7;
            config.compression = compression_type::none;
            return config;
        }
        
        static log_archive_config debug_mode() {
            log_archive_config config;
            config.max_file_size = 100 * 1024 * 1024;
            config.max_archive_count = 20;
            config.retention_days = 0;
            config.trigger = archive_trigger::on_startup;
            config.compression = compression_type::none;
            return config;
        }
    };

}  // namespace MES
