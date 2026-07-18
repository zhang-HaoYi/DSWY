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
#include "fmt/message_fmt.h"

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

// ==================== input 模板重载（支持 {} 格式化和类型转换） ====================

/**
 * @brief 格式化输入提示（支持 {} 占位符和内置占位符）
 *
 * 两阶段处理：
 *   1. 替换内置占位符：{EXE_PATH}, {SYSTEM_TYPE}, {DATE}, {TIME}, {TIMESTAMP}, {PID}, {TID}
 *   2. 按顺序替换 {} 为实际参数值
 *
 * @param fmt_str  格式字符串，包含 {} 或内置占位符
 * @param args     要替换 {} 的参数（支持任意可流式输出的类型）
 * @return 用户输入的字符串
 */
template<typename... Args,
         typename = std::enable_if_t<(sizeof...(Args) > 0)>>
std::string input(const std::string& fmt_str, const Args&... args) {
    std::string prompt = MES::fmt::format_with_placeholders(fmt_str, args...);
    return ::input(std::move(prompt));
}

/**
 * @brief 格式化输入提示 — const char* 格式串版本（便捷重载）
 */
template<typename... Args,
         typename = std::enable_if_t<(sizeof...(Args) > 0)>>
std::string input(const char* fmt_str, const Args&... args) {
    std::string prompt = MES::fmt::format_with_placeholders(std::string(fmt_str), args...);
    return ::input(std::move(prompt));
}

// ==================== input 类型转换版本（scanf 风格） ====================

/**
 * @brief 类型转换输入（类似 scanf）
 *
 * 从标准输入读取一行，自动转换为指定类型 T。
 * 支持所有支持 std::istream::operator>> 的类型。
 *
 * @tparam T      目标类型（int, float, double, std::string 等）
 * @param prompt  提示符字符串（为空时不显示提示符）
 * @return 转换后的值
 *
 * 使用示例：
 *   int age = input<int>("请输入年龄: ");
 *   float score = input<float>("请输入分数: ");
 *   std::string name = input<std::string>("请输入姓名: ");
 */
template<typename T>
T input(const std::string& prompt = "") {
    std::string input_str = ::input(prompt);
    std::istringstream iss(input_str);
    T value{};
    iss >> value;
    return value;
}

/**
 * @brief 类型转换输入 — const char* 提示符版本（便捷重载）
 */
template<typename T>
T input(const char* prompt) {
    return input<T>(std::string(prompt));
}

/**
 * @brief 多变量输入（类似 scanf 的多参数模式）
 *
 * 从标准输入读取一行，按空格分隔并依次转换为多个变量。
 * 支持任意数量和类型的变量。
 *
 * @param prompt  提示符字符串（为空时不显示提示符）
 * @param args    要填充的变量引用（支持任意支持 std::istream::operator>> 的类型）
 *
 * 使用示例：
 *   int a, b;
 *   input("请输入两个整数: ", a, b);
 *
 *   int x; float y; std::string z;
 *   input("请输入: ", x, y, z);
 */
template<typename... Args>
void input(const std::string& prompt, Args&... args) {
    std::string input_str = ::input(prompt);
    std::istringstream iss(input_str);
    (iss >> ... >> args);  // 折叠表达式，依次读取每个变量
}

/**
 * @brief 多变量输入 — const char* 提示符版本（便捷重载）
 */
template<typename... Args,
         typename = std::enable_if_t<(sizeof...(Args) > 0)>>
void input(const char* prompt, Args&... args) {
    input(std::string(prompt), args...);
}

/**
 * @brief 格式化提示 + 类型转换输入
 *
 * 支持 {} 格式化的提示符，同时自动转换输入为指定类型。
 *
 * @tparam T      目标类型
 * @tparam Args   格式化参数类型
 * @param fmt_str 格式字符串，包含 {} 或内置占位符
 * @param args    要替换 {} 的参数
 * @return 转换后的值
 *
 * 使用示例：
 *   int age = input<int>("请输入{}的年龄:", "用户");
 *   float value = input<float>("值: {EXE_PATH}/data");
 */
template<typename T, typename... Args,
         typename = std::enable_if_t<(sizeof...(Args) > 0)>>
T input(const std::string& fmt_str, const Args&... args) {
    std::string prompt = MES::fmt::format_with_placeholders(fmt_str, args...);
    return input<T>(std::move(prompt));
}

/**
 * @brief 格式化提示 + 多变量输入（支持类型限定占位符）
 *
 * 支持 {} 格式化的提示符，同时填充多个变量。
 * 支持类型限定占位符：{int}, {float}, {double}, {string}, {char}, {bool} 等。
 *
 * @tparam Args   变量类型
 * @param fmt_str 格式字符串，包含 {} 或内置占位符
 * @param args    要填充的变量引用
 *
 * 使用示例：
 *   int a, b;
 *   input("请输入两个{}:", "整数", a, b);
 *
 *   // scanf 风格（类型限定占位符）
 *   int age;
 *   input("请输入年龄{int}", age);
 *
 *   float score;
 *   input("请输入分数{float}", score);
 *
 *   int x; float y; std::string z;
 *   input("请输入: {int} {float} {string}", x, y, z);
 */
// ==================== 分层架构引入 ====================
// fmt 层：{} 格式化引擎与内置占位符
// （已移至文件顶部 include）
// api 层：print 模板重载与便捷宏（LOG_INFO / LOG_LOG / LOG_WARN / LOG_ERROR）
#include "api/message_api.h"
