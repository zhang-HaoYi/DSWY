#pragma once

/**
 * @file print.h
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
#include <sstream>
#include <map>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#include <sys/stat.h>
#endif

#include "console.h"
#include "log_archive_config.h"

#ifdef _WIN32
#include <windows.h>
#elif __APPLE__
#include <mach-o/dyld.h>
#include <climits>
#else
#include <unistd.h>
#include <climits>
#endif

namespace MES {

    namespace detail {
        inline std::filesystem::path get_executable_path() {
#ifdef _WIN32
            wchar_t buffer[MAX_PATH];
            GetModuleFileNameW(nullptr, buffer, MAX_PATH);
            return std::filesystem::path(buffer);
#elif __APPLE__
            char buffer[PATH_MAX];
            uint32_t size = sizeof(buffer);
            if (_NSGetExecutablePath(buffer, &size) == 0) {
                return std::filesystem::path(buffer);
            }
            return std::filesystem::path();
#else
            char buffer[PATH_MAX];
            ssize_t len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
            if (len != -1) {
                buffer[len] = '\0';
                return std::filesystem::path(buffer);
            }
            return std::filesystem::path();
#endif
        }
    }

    enum print_type {
        _inf,  
        _log,  
        _war,  
        _err   
    };

    inline bool log_enable = true;                    
    inline bool thread_id_enable = true;              
    inline bool is_TTY = console.is_TTY_available();  
    inline uint64_t count = 0;                        
    inline uint64_t cursor_pos = 0;                   

    inline std::function<void(MES::print_type, const std::string&)> output_callback = nullptr;

    inline void set_output_callback(std::function<void(MES::print_type, const std::string&)> callback) {
        output_callback = std::move(callback);
    }

    inline std::string get_type_string(print_type type) {
        switch (type) {
            case _inf: return "inf";
            case _log: return "log";
            case _war: return "war";
            case _err: return "err";
            default: return "unknown";
        }
    }

    inline print_type string_to_type(const std::string& str) {
        if (str == "inf") return _inf;
        if (str == "log") return _log;
        if (str == "war") return _war;
        if (str == "err") return _err;
        return _inf;
    }

    class LogFileManager {
    public:
        explicit LogFileManager(const log_archive_config& config = log_archive_config::default_config())
            : config_(config), running_(false), startup_count_(0), initialized_(false) {
        }

        ~LogFileManager() {
            stop();
        }

        void initialize() {
            std::lock_guard<std::mutex> lock(init_mutex_);
            if (initialized_) return;
            
            try {
                determine_log_directory();
                
                if (!std::filesystem::exists(log_dir_path_)) {
                    std::filesystem::create_directories(log_dir_path_);
                }
                
                load_startup_count();
                startup_count_++;
                save_startup_count();
                
                if (has_flag(config_.trigger, archive_trigger::on_startup)) {
                    archive_all_logs_on_startup();
                }
                
                clean_old_archives();
                
                if (config_.enable_async_write) {
                    start_async_writer();
                }
                
                if (has_flag(config_.trigger, archive_trigger::on_size)) {
                    start_size_monitor();
                }
                
                initialized_ = true;
            } catch (const std::exception& e) {
                write_internal_log("初始化失败: " + std::string(e.what()));
            }
        }

        void stop() {
            if (!running_.exchange(false)) return;
            
            condition_.notify_all();
            size_condition_.notify_all();
            
            if (writer_thread_.joinable()) {
                writer_thread_.join();
            }
            if (size_monitor_thread_.joinable()) {
                size_monitor_thread_.join();
            }
            
            flush_queue();
        }

        void add_log(print_type type, const std::string& log_str) {
            if (!initialized_) {
                initialize();
            }
            
            std::lock_guard<std::mutex> lock(queue_mutex_);
            
            if (log_queue_.size() >= config_.max_queue_size) {
                log_queue_.pop();
            }
            
            log_queue_.push({type, log_str, std::chrono::system_clock::now()});
            condition_.notify_one();
        }

        void set_config(const log_archive_config& config) {
            std::lock_guard<std::mutex> lock(init_mutex_);
            config_ = config;
        }

        const log_archive_config& get_config() const {
            return config_;
        }

        std::string get_log_dir() const {
            return log_dir_path_.string();
        }

        size_t get_startup_count() const {
            return startup_count_;
        }

        void force_archive() {
            archive_all_logs_on_startup();
            clean_old_archives();
        }

        void flush() {
            flush_queue();
        }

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
        std::condition_variable size_condition_;
        
        size_t startup_count_;
        bool initialized_;
        
        std::ofstream internal_log_file_;

        void determine_log_directory() {
            auto exe_path = detail::get_executable_path();
            if (exe_path.empty()) {
                log_dir_path_ = std::filesystem::current_path() / config_.log_dir;
            } else {
                log_dir_path_ = exe_path.parent_path() / config_.log_dir;
            }
        }

        void load_startup_count() {
            std::filesystem::path count_file = log_dir_path_ / "startup_count.txt";
            if (std::filesystem::exists(count_file)) {
                std::ifstream file(count_file);
                if (file.is_open()) {
                    file >> startup_count_;
                }
            }
        }

        void save_startup_count() {
            std::filesystem::path count_file = log_dir_path_ / "startup_count.txt";
            std::ofstream file(count_file);
            if (file.is_open()) {
                file << startup_count_;
            }
        }

        void start_async_writer() {
            running_ = true;
            writer_thread_ = std::thread([this]() {
                while (running_) {
                    std::unique_lock<std::mutex> lock(queue_mutex_);
                    condition_.wait_for(lock, 
                        std::chrono::milliseconds(config_.flush_interval_ms),
                        [this]() { return !log_queue_.empty() || !running_; });
                    
                    if (!running_ && log_queue_.empty()) break;
                    
                    std::vector<LogEntry> entries_to_write;
                    while (!log_queue_.empty()) {
                        entries_to_write.push_back(log_queue_.front());
                        log_queue_.pop();
                    }
                    lock.unlock();
                    
                    for (const auto& entry : entries_to_write) {
                        write_log_to_file(entry);
                    }
                }
            });
        }

        void start_size_monitor() {
            running_ = true;
            size_monitor_thread_ = std::thread([this]() {
                while (running_) {
                    std::unique_lock<std::mutex> lock(init_mutex_);
                    size_condition_.wait_for(lock, 
                        std::chrono::milliseconds(config_.check_interval_ms),
                        [this]() { return !running_; });
                    
                    if (!running_) break;
                    
                    check_and_archive_by_size();
                }
            });
        }

        void write_log_to_file(const LogEntry& entry) {
            std::lock_guard<std::mutex> lock(file_mutex_);
            
            std::string type_str = get_type_string(entry.type);
            std::string filename = generate_log_filename(type_str);
            std::filesystem::path filepath = log_dir_path_ / filename;
            
            std::ofstream file(filepath, std::ios::app);
            if (!file.is_open()) {
                write_internal_log("无法打开日志文件: " + filepath.string());
                return;
            }
            
            auto time = std::chrono::system_clock::to_time_t(entry.timestamp);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &time);
#else
            localtime_r(&time, &tm);
#endif
            char time_str[64];
            std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm);
            
            file << "[" << time_str << "] " << entry.content << std::endl;
        }

        std::string generate_log_filename(const std::string& type_str) {
            if (config_.enable_timestamp_in_filename) {
                auto now = std::chrono::system_clock::now();
                auto time = std::chrono::system_clock::to_time_t(now);
                std::tm tm{};
#ifdef _WIN32
                localtime_s(&tm, &time);
#else
                localtime_r(&time, &tm);
#endif
                std::ostringstream oss;
                oss << type_str << "_" 
                    << std::setfill('0') << std::setw(4) << (tm.tm_year + 1900) << "-"
                    << std::setfill('0') << std::setw(2) << (tm.tm_mon + 1) << "-"
                    << std::setfill('0') << std::setw(2) << tm.tm_mday
                    << ".txt";
                return oss.str();
            }
            return type_str + ".txt";
        }

        std::string generate_archive_filename(const std::string& type_str) {
            auto now = std::chrono::system_clock::now();
            auto time = std::chrono::system_clock::to_time_t(now);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &time);
#else
            localtime_r(&time, &tm);
#endif
            
            std::ostringstream oss;
            oss << type_str << "_"
                << std::setfill('0') << std::setw(4) << (tm.tm_year + 1900) << "-"
                << std::setfill('0') << std::setw(2) << (tm.tm_mon + 1) << "-"
                << std::setfill('0') << std::setw(2) << tm.tm_mday << "_"
                << std::setfill('0') << std::setw(2) << tm.tm_hour << "-"
                << std::setfill('0') << std::setw(2) << tm.tm_min << "-"
                << std::setfill('0') << std::setw(2) << tm.tm_sec;
            
            if (config_.enable_startup_count) {
                oss << "_" << std::setfill('0') << std::setw(4) << startup_count_;
            }
            
            if (config_.compression != compression_type::none) {
                oss << ".log.gz";
            } else {
                oss << ".log";
            }
            
            return oss.str();
        }

        void archive_all_logs_on_startup() {
            std::vector<std::string> types = {"inf", "log", "war", "err"};
            
            for (const auto& type : types) {
                archive_log_by_type(type);
            }
            
            write_internal_log("启动归档完成，启动次数: " + std::to_string(startup_count_));
        }

        void archive_log_by_type(const std::string& type_str) {
            std::vector<std::filesystem::path> log_files;
            
            for (const auto& entry : std::filesystem::directory_iterator(log_dir_path_)) {
                if (entry.is_regular_file()) {
                    std::string filename = entry.path().filename().string();
                    if (filename.find(type_str + "_") == 0 && 
                        filename.find(".txt") != std::string::npos &&
                        filename.find(".log") == std::string::npos) {
                        log_files.push_back(entry.path());
                    }
                }
            }
            
            if (log_files.empty()) {
                std::string simple_file = (log_dir_path_ / (type_str + ".txt")).string();
                if (std::filesystem::exists(simple_file)) {
                    log_files.push_back(simple_file);
                }
            }
            
            for (const auto& log_file : log_files) {
                if (std::filesystem::file_size(log_file) == 0) {
                    std::filesystem::remove(log_file);
                    continue;
                }
                
                std::string archive_name = generate_archive_filename(type_str);
                std::filesystem::path archive_path = log_dir_path_ / archive_name;
                
                try {
                    if (config_.compression == compression_type::none) {
                        std::filesystem::rename(log_file, archive_path);
                    } else {
                        compress_file(log_file, archive_path);
                        std::filesystem::remove(log_file);
                    }
                    write_internal_log("归档日志: " + log_file.filename().string() + " -> " + archive_name);
                } catch (const std::exception& e) {
                    write_internal_log("归档失败: " + log_file.string() + " - " + std::string(e.what()));
                }
            }
        }

        void check_and_archive_by_size() {
            std::vector<std::string> types = {"inf", "log", "war", "err"};
            
            for (const auto& type : types) {
                std::string filename = generate_log_filename(type);
                std::filesystem::path filepath = log_dir_path_ / filename;
                
                if (std::filesystem::exists(filepath)) {
                    try {
                        size_t file_size = std::filesystem::file_size(filepath);
                        if (file_size >= config_.max_file_size) {
                            write_internal_log("日志文件达到大小阈值: " + filename + 
                                " (" + std::to_string(file_size / 1024 / 1024) + "MB)");
                            archive_log_by_type(type);
                        }
                    } catch (const std::exception& e) {
                        write_internal_log("检查文件大小失败: " + std::string(e.what()));
                    }
                }
            }
        }

        void compress_file(const std::filesystem::path& source, const std::filesystem::path& dest) {
            std::ifstream input(source, std::ios::binary);
            std::ofstream output(dest, std::ios::binary);
            
            if (!input.is_open() || !output.is_open()) {
                throw std::runtime_error("无法打开文件进行压缩");
            }
            
            output << input.rdbuf();
            
            write_internal_log("压缩文件: " + source.filename().string() + " -> " + dest.filename().string());
        }

        void clean_old_archives() {
            if (config_.max_archive_count == 0 && config_.retention_days == 0) {
                return;
            }
            
            std::map<std::string, std::vector<ArchiveInfo>> archives_by_type;
            
            for (const auto& entry : std::filesystem::directory_iterator(log_dir_path_)) {
                if (entry.is_regular_file()) {
                    std::string filename = entry.path().filename().string();
                    
                    if (filename.find(".log") != std::string::npos || 
                        filename.find(".log.gz") != std::string::npos) {
                        
                        ArchiveInfo info;
                        info.path = entry.path();
                        info.creation_time = std::chrono::system_clock::now();
                        
                        auto ftime = std::filesystem::last_write_time(entry.path());
                        auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                            ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
                        info.creation_time = sctp;
                        
                        for (const auto& type : {"inf", "log", "war", "err"}) {
                            if (filename.find(std::string(type) + "_") == 0) {
                                info.type_str = type;
                                break;
                            }
                        }
                        
                        if (!info.type_str.empty()) {
                            archives_by_type[info.type_str].push_back(info);
                        }
                    }
                }
            }
            
            auto now = std::chrono::system_clock::now();
            
            for (auto& [type, archives] : archives_by_type) {
                std::sort(archives.begin(), archives.end(), 
                    [](const ArchiveInfo& a, const ArchiveInfo& b) {
                        return a.creation_time > b.creation_time;
                    });
                
                size_t removed_count = 0;
                
                for (size_t i = 0; i < archives.size(); ++i) {
                    bool should_remove = false;
                    
                    if (config_.retention_days > 0) {
                        auto age = std::chrono::duration_cast<std::chrono::hours>(
                            now - archives[i].creation_time).count() / 24;
                        if (age > config_.retention_days) {
                            should_remove = true;
                        }
                    }
                    
                    if (config_.max_archive_count > 0 && i >= config_.max_archive_count) {
                        should_remove = true;
                    }
                    
                    if (should_remove) {
                        try {
                            std::filesystem::remove(archives[i].path);
                            removed_count++;
                            write_internal_log("清理过期归档: " + archives[i].path.filename().string());
                        } catch (const std::exception& e) {
                            write_internal_log("清理归档失败: " + std::string(e.what()));
                        }
                    }
                }
            }
        }

        void flush_queue() {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            while (!log_queue_.empty()) {
                auto entry = log_queue_.front();
                log_queue_.pop();
                write_log_to_file(entry);
            }
        }

        void write_internal_log(const std::string& message) {
            auto now = std::chrono::system_clock::now();
            auto time = std::chrono::system_clock::to_time_t(now);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &time);
#else
            localtime_r(&time, &tm);
#endif
            char time_str[64];
            std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm);
            
            std::string log_line = "[" + std::string(time_str) + "] [LOG_MANAGER] " + message + "\n";
            
            try {
                std::filesystem::path internal_log = log_dir_path_ / "log_manager.txt";
                std::ofstream file(internal_log, std::ios::app);
                if (file.is_open()) {
                    file << log_line;
                }
            } catch (...) {
            }
        }
    };

    inline LogFileManager logFileManager;

    inline void init_log_manager(const log_archive_config& config = log_archive_config::default_config()) {
        logFileManager.set_config(config);
        logFileManager.initialize();
    }

    inline void make_print_string(print_type type, std::string& out_str, std::ostringstream& oss) {
        size_t estimated_size = 55 + out_str.size();
        oss.str("");  
        oss.str().reserve(estimated_size);

        if (MES::thread_id_enable) oss << "[" << std::this_thread::get_id() << "] ";

        switch (type) {
            case _inf:
                if (MES::is_TTY) oss << ansi::green << "|INF|" << MES::console.now_color << out_str;
                else oss << "|INF|" << out_str;
                break;
            case _log:
                if (MES::log_enable) {
                    if (MES::is_TTY) oss << ansi::yellow << "|LOG|" << MES::console.now_color << out_str;
                    else oss << "|LOG|" << out_str;
                }
                else {
                    oss.str("");
                }
                break;
            case _war:
                if (MES::is_TTY) oss << ansi::yellow << "|WAR|" << out_str << MES::console.now_color;
                else oss << "|WAR|" << out_str;
                break;
            case _err:
                if (MES::is_TTY) oss << ansi::red << "|ERR|" << out_str << MES::console.now_color;
                else oss << "|ERR|" << out_str;
                break;
            default:
                throw std::runtime_error("不支持的输出类型！");
                break;
        }
    }

}  

inline unsigned int print(MES::print_type type, std::string str, bool is_internal = false) {
    if (!is_internal) std::lock_guard<std::mutex> lock(MES::console.get_mutex());

    std::ostringstream oss;
    try {
        make_print_string(type, str, oss);
    }
    catch (const std::exception& e) {
        print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
        return static_cast<unsigned int>(MES::count);
    }

    if (!oss.str().empty()) {
        if (MES::output_callback) {
            MES::output_callback(type, oss.str());
        }

        std::cout << oss.str() << std::endl;
    }

    if (type == MES::_log || MES::log_enable) {
        std::ostringstream logOss;
        std::string logStr = str;
        size_t pos = 0;
        while ((pos = logStr.find("\033[", pos)) != std::string::npos) {
            size_t endPos = logStr.find('m', pos);
            if (endPos != std::string::npos) {
                logStr.erase(pos, endPos - pos + 1);
            }
            else {
                break;
            }
        }
        if (MES::thread_id_enable) logOss << "[" << std::this_thread::get_id() << "] ";
        switch (type) {
            case MES::_inf: logOss << "|INF|"; break;
            case MES::_log: logOss << "|LOG|"; break;
            case MES::_war: logOss << "|WAR|"; break;
            case MES::_err: logOss << "|ERR|"; break;
        }
        logOss << logStr;
        MES::logFileManager.add_log(type, logOss.str());
    }

    if (MES::log_enable) {
        if (MES::count == MES::cursor_pos) {
            MES::cursor_pos = ++MES::count;
        }
        else {
            ++MES::cursor_pos;
        }
    }

    const uint64_t warning_threshold = UINT64_MAX - 1000000000;
    if (MES::count >= warning_threshold) {
        static bool overflow_warned = false;
        if (!overflow_warned) {
            std::ostringstream warn_oss;
            warn_oss << ansi::yellow << "[警告] 输出行计数接近溢出！" << ansi::reset;
            std::cout << warn_oss.str() << std::endl;
            overflow_warned = true;
        }
    }

    if (MES::count == UINT64_MAX) {
        MES::count = 0;
        MES::cursor_pos = 0;
        static bool overflow_cleared = false;
        if (!overflow_cleared) {
            std::ostringstream reset_oss;
            reset_oss << ansi::yellow << "[警告] 输出行计数溢出，已重置！" << ansi::reset;
            std::cout << reset_oss.str() << std::endl;
            overflow_cleared = true;
        }
    }

    return static_cast<unsigned int>(MES::cursor_pos);
}

inline unsigned int print_at(unsigned int row, MES::print_type type, std::string str, bool is_internal = false) {
    if (!is_internal) std::lock_guard<std::mutex> lock(MES::console.get_mutex());

    if (row > MES::count) {
        MES::console.move_cursor(static_cast<int>(MES::cursor_pos), 0, true);
        print(MES::_err, "MES::print_at() 行号超出范围！", true);
        print(type, str, true);

        return static_cast<unsigned int>(MES::cursor_pos);
    }

    MES::console.save_cursor_pos(true);

    MES::console.set_cursor_pos(row, 0, true);

    std::ostringstream oss;
    try {
        make_print_string(type, str, oss);
    }
    catch (const std::exception& e) {
        print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
        return static_cast<unsigned int>(MES::count);
    }

    if (!oss.str().empty()) {
        if (MES::output_callback) {
            MES::output_callback(type, oss.str());
        }

        std::cout << oss.str();
    }

    if (type == MES::_log || MES::log_enable) {
        std::ostringstream logOss;
        std::string logStr = str;
        size_t pos = 0;
        while ((pos = logStr.find("\033[", pos)) != std::string::npos) {
            size_t endPos = logStr.find('m', pos);
            if (endPos != std::string::npos) {
                logStr.erase(pos, endPos - pos + 1);
            }
            else {
                break;
            }
        }
        if (MES::thread_id_enable) logOss << "[" << std::this_thread::get_id() << "] ";
        switch (type) {
            case MES::_inf: logOss << "|INF|"; break;
            case MES::_log: logOss << "|LOG|"; break;
            case MES::_war: logOss << "|WAR|"; break;
            case MES::_err: logOss << "|ERR|"; break;
        }
        logOss << logStr;
        MES::logFileManager.add_log(type, logOss.str());
    }

    MES::console.restore_cursor_pos(true);

    return row;
}

inline std::string input(std::string prompt = "") {

    if (prompt != "") {
        std::ostringstream oss;
        try {
            MES::make_print_string(MES::_inf, prompt, oss);
        }
        catch (const std::exception& e) {
            print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
            return "";
        }

        if (!oss.str().empty()) {
            std::cout << oss.str() << ">";
        }
    }
    std::string input_str;

    std::getline(std::cin, input_str);
    return input_str;
}
