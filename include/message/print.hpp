#pragma once

/**
 * @file print.hpp
 * @brief 打印工具和日志管理
 * 
 * 提供格式化输出、行号指定输出，支持全局回调机制和异步日志文件管理
 * 集成 file 模块，支持按次数和按大小归档
 */

#include <mutex>
#include <sstream>
#include <thread>
#include <stdexcept>
#include <cstdint>
#include <functional>
#include <queue>
#include <fstream>
#include <filesystem>
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <vector>
#include <algorithm>
#include <iomanip>
#include <map>

#include "console.hpp"
#include "log_archive_config.hpp"
#include "../config.hpp"

namespace MES {

    namespace detail {
        MYLIB_API std::filesystem::path get_executable_path();
    }

    enum print_type {
        _inf,
        _log,
        _war,
        _err
    };

    // 仅对外暴露这两个接口，干净利落
    MYLIB_API bool get_log_enable();
    MYLIB_API void set_log_enable(bool enable);
    MYLIB_API bool& get_thread_id_enable();
    MYLIB_API bool& get_is_TTY();
    MYLIB_API uint64_t& get_count();
    MYLIB_API uint64_t& get_cursor_pos();

    MYLIB_API void set_output_callback(std::function<void(MES::print_type, const std::string&)> callback);
    MYLIB_API std::function<void(MES::print_type, const std::string&)>& get_output_callback();

    MYLIB_API std::string get_type_string(print_type type);
    MYLIB_API print_type string_to_type(const std::string& str);

    class MYLIB_API LogFileManager {
    public:
        explicit LogFileManager(const log_archive_config& config = log_archive_config::default_config());
        ~LogFileManager();

        void initialize();
        void stop();
        void add_log(print_type type, const std::string& log_str);
        void set_config(const log_archive_config& config);
        const log_archive_config& get_config() const;
        std::string get_log_dir() const;
        size_t get_startup_count() const;
        void force_archive();
        void flush();
        void close_all_files();

    private:
        struct LogEntry {
            print_type type;
            std::string content;
            std::chrono::system_clock::time_point timestamp;
        };

        struct ArchiveInfo {
            std::filesystem::path path;
            std::string type_str;
            std::chrono::system_clock::time_point creation_time;
            size_t startup_number;
        };

        log_archive_config config_;
        std::filesystem::path log_dir_path_;
        
        std::queue<LogEntry> log_queue_;
        std::mutex queue_mutex_;
        std::condition_variable condition_;
        std::thread writer_thread_;
        std::thread size_monitor_thread_;
        std::atomic<bool> running_;
        
        std::mutex init_mutex_;
        std::mutex file_mutex_;
        std::mutex internal_log_mutex_;           // 内部日志专用锁（避免与 file_mutex_ 递归死锁）
        std::condition_variable size_condition_;
        std::map<std::string, std::ofstream> log_files_;  // per-type 持久文件句柄
        
        size_t startup_count_;
        bool initialized_;
        
        std::ofstream internal_log_file_;

        void determine_log_directory();
        void load_startup_count();
        void save_startup_count();
        void start_async_writer();
        void start_size_monitor();
        void write_log_to_file(const LogEntry& entry);
        std::string generate_log_filename(const std::string& type_str);
        std::string generate_archive_filename(const std::string& type_str);
        void archive_all_logs_on_startup();
        void archive_log_by_type(const std::string& type_str);
        void check_and_archive_by_size();
        void compress_file(const std::filesystem::path& source, const std::filesystem::path& dest);
        void clean_old_archives();
        void flush_queue();
        void write_internal_log(const std::string& message);
        std::string current_log_filename(const std::string& type_str) const;
        std::ofstream* get_or_create_file(const std::string& type_str);
        void close_expired_handles();
    };

    MYLIB_API LogFileManager& get_log_file_manager();

    MYLIB_API void init_log_manager(const log_archive_config& config = log_archive_config::default_config());

    MYLIB_API void make_print_string(print_type type, std::string& out_str, std::ostringstream& oss);

}  // namespace MES

MYLIB_API unsigned int print(MES::print_type type, std::string str, bool is_internal = false);
MYLIB_API unsigned int print_at(unsigned int row, MES::print_type type, std::string str, bool is_internal = false);
MYLIB_API std::string input(std::string prompt = "");

// ==================== 分层架构引入 ====================
// fmt 层：{} 格式化引擎与内置占位符
#include "fmt/message_fmt.h"
// api 层：print 模板重载与便捷宏（LOG_INFO / LOG_LOG / LOG_WARN / LOG_ERROR）
#include "api/message_api.h"
