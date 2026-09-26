/**
 * @file print.cpp
 * @brief 打印工具和日志管理实现
 */

#include "message/print.hpp"

#include <cctype>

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
        std::filesystem::path get_executable_path() {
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

    // 默认关闭 LOG 级别日志，需用户显式开启
    // 使用 static 将其彻底隐藏在 DLL 内部，外部绝对无法访问
    static std::atomic<bool> g_log_enable{false};

    // 全局输出回调（供 /api/logs 之类镜像所有 print 输出）必须是同一实例，
    // 不能各自声明局部 static，否则 set 与 get 读到两个不同的空回调，回调永远不触发
    static std::function<void(MES::print_type, const std::string&)> g_output_callback;
    bool get_log_enable() {
        // 读取：relaxed 内存序，无内存屏障开销
        return g_log_enable.load(std::memory_order_relaxed);
    }

    void set_log_enable(bool enable) {
        // 写入：relaxed 内存序，无内存屏障开销
        g_log_enable.store(enable, std::memory_order_relaxed);
    }
    bool& get_thread_id_enable() {
        static bool g_thread_id_enable = true;
        return g_thread_id_enable;
    }

    bool& get_is_TTY() {
        static bool g_is_TTY = get_console().is_TTY_available();
        return g_is_TTY;
    }

    uint64_t& get_count() {
        static uint64_t g_count = 0;
        return g_count;
    }

    uint64_t& get_cursor_pos() {
        static uint64_t g_cursor_pos = 0;
        return g_cursor_pos;
    }

    void set_output_callback(std::function<void(MES::print_type, const std::string&)> callback) {
        g_output_callback = std::move(callback);
    }

    std::function<void(MES::print_type, const std::string&)>& get_output_callback() {
        return g_output_callback;
    }

    std::string get_type_string(print_type type) {
        switch (type) {
            case _inf: return "inf";
            case _log: return "log";
            case _war: return "war";
            case _err: return "err";
            default: return "unknown";
        }
    }

    print_type string_to_type(const std::string& str) {
        if (str == "inf") return _inf;
        if (str == "log") return _log;
        if (str == "war") return _war;
        if (str == "err") return _err;
        return _inf;
    }

    LogFileManager::LogFileManager(const log_archive_config& config)
        : config_(config), running_(false), startup_count_(0), initialized_(false) {
    }

    LogFileManager::~LogFileManager() {
        stop();
    }

    void LogFileManager::initialize() {
        std::lock_guard<std::mutex> lock(init_mutex_);
        if (initialized_) return;
        
        try {
            determine_log_directory();
            
            if (!std::filesystem::exists(log_dir_path_)) {
                std::filesystem::create_directories(log_dir_path_);
            }

            // 每次启动时清空内部管理日志，避免跨会话累积
            try {
                std::filesystem::path internal_log = log_dir_path_ / "log_manager.txt";
                std::ofstream(internal_log, std::ios::trunc | std::ios::binary).close();
            } catch (...) {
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

    void LogFileManager::stop() {
        if (!running_.exchange(false)) return;
        
        condition_.notify_all();
        size_condition_.notify_all();
        
        if (writer_thread_.joinable()) {
            writer_thread_.join();
        }
        if (size_monitor_thread_.joinable()) {
            size_monitor_thread_.join();
        }
        
        // 清空剩余队列
        flush_queue();
        
        // 关闭所有持久句柄
        {
            std::lock_guard<std::mutex> lock(file_mutex_);
            close_all_files();
        }
    }

    void LogFileManager::add_log(print_type type, const std::string& log_str) {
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

    void LogFileManager::set_config(const log_archive_config& config) {
        std::lock_guard<std::mutex> lock(init_mutex_);
        config_ = config;
    }

    const log_archive_config& LogFileManager::get_config() const {
        return config_;
    }

    std::string LogFileManager::get_log_dir() const {
        return log_dir_path_.string();
    }

    size_t LogFileManager::get_startup_count() const {
        return startup_count_;
    }

    void LogFileManager::force_archive() {
        archive_all_logs_on_startup();
        clean_old_archives();
    }

    void LogFileManager::flush() {
        flush_queue();
        
        std::lock_guard<std::mutex> lock(file_mutex_);
        for (auto& [type, file] : log_files_) {
            if (file.is_open()) file.flush();
        }
    }

    void LogFileManager::determine_log_directory() {
        auto exe_path = detail::get_executable_path();
        if (exe_path.empty()) {
            log_dir_path_ = std::filesystem::current_path() / config_.log_dir;
        } else {
            log_dir_path_ = exe_path.parent_path() / config_.log_dir;
        }
    }

    void LogFileManager::load_startup_count() {
        std::filesystem::path count_file = log_dir_path_ / "startup_count.txt";
        if (std::filesystem::exists(count_file)) {
            std::ifstream file(count_file);
            if (file.is_open()) {
                file >> startup_count_;
            }
        }
    }

    void LogFileManager::save_startup_count() {
        std::filesystem::path count_file = log_dir_path_ / "startup_count.txt";
        std::ofstream file(count_file);
        if (file.is_open()) {
            file << startup_count_;
        }
    }

    void LogFileManager::start_async_writer() {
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
                    // 【丢行防御】单条写失败只影响该条：旧实现一条抛异常会连丢
                    // 本批剩余全部消息并致写线程退出 ⇒ 后续消息在队列堆积、
                    // 超过 max_queue_size 后被 add_log 静默挤掉最旧行（丢行）。
                    try {
                        write_log_to_file(entry);
                    } catch (const std::exception& e) {
                        write_internal_log(std::string("写日志失败(跳过该条): ") + e.what());
                    } catch (...) {
                        write_internal_log("写日志失败(跳过该条): 未知异常");
                    }
                }
            }
        });
    }

    void LogFileManager::start_size_monitor() {
        running_ = true;
        size_monitor_thread_ = std::thread([this]() {
            while (running_) {
                std::unique_lock<std::mutex> lock(init_mutex_);
                size_condition_.wait_for(lock, 
                    std::chrono::milliseconds(config_.check_interval_ms),
                    [this]() { return !running_; });
                
                if (!running_) break;

                // 兜底：检查/归档链路的任何异常都不得杀死监控线程——线程一死
                // mid-run 分割静默停止（与旧死锁 catch 吞异常同型教训，但这里
                // 只隔离监控自身，绝不触碰消息写入路径）。
                try {
                    check_and_archive_by_size();
                } catch (const std::exception& e) {
                    write_internal_log(std::string("size 监控检查异常: ") + e.what());
                } catch (...) {
                    write_internal_log("size 监控检查异常: 未知异常");
                }
            }
        });
    }

    void LogFileManager::write_log_to_file(const LogEntry& entry) {
        std::lock_guard<std::mutex> lock(file_mutex_);
        
        // 格式化时间戳
        auto time = std::chrono::system_clock::to_time_t(entry.timestamp);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &time);
#else
        localtime_r(&time, &tm);
#endif
        char time_str[64];
        std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm);
        
        // 构建完整行：单次 write() 写入，确保原子性
        std::string full_line = "[";
        full_line += time_str;
        full_line += "] ";
        full_line += entry.content;
        full_line += "\r\n";
        
        // 使用持久句柄。
        // 【丢行防御·先无条件写出消息】close_expired_handles 只是辅助清理
        // （filesystem::exists 在边界条件下可抛异常），其失败绝不允许吞掉当条
        // 消息——包 try/catch 降级为「跳过本次清理」，保证下方 write 必达。
        try {
            close_expired_handles();
        } catch (...) {
        }
        std::ofstream* file = get_or_create_file(get_type_string(entry.type));
        if (!file) return;
        
        file->write(full_line.data(), full_line.size());
        file->flush();
    }

    std::string LogFileManager::current_log_filename(const std::string& type_str) const {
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

    std::ofstream* LogFileManager::get_or_create_file(const std::string& type_str) {
        auto it = log_files_.find(type_str);
        if (it != log_files_.end() && it->second.is_open()) {
            return &it->second;
        }

        std::string filename = current_log_filename(type_str);
        std::filesystem::path filepath = log_dir_path_ / filename;

        std::ofstream file(filepath, std::ios::app | std::ios::binary);
        if (!file.is_open()) {
            write_internal_log("无法打开日志文件: " + filepath.string());
            return nullptr;
        }

        auto result = log_files_.emplace(type_str, std::move(file));
        return &result.first->second;
    }

    void LogFileManager::close_expired_handles() {
        for (auto it = log_files_.begin(); it != log_files_.end(); ) {
            std::string expected = current_log_filename(it->first);
            std::filesystem::path expected_path = log_dir_path_ / expected;
            if (!std::filesystem::exists(expected_path)) {
                it->second.close();
                it = log_files_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void LogFileManager::close_all_files() {
        for (auto& [type, file] : log_files_) {
            if (file.is_open()) file.close();
        }
        log_files_.clear();
    }

    std::string LogFileManager::generate_log_filename(const std::string& type_str) {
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

    std::string LogFileManager::generate_archive_filename(const std::string& type_str) {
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

    void LogFileManager::archive_all_logs_on_startup() {
        std::vector<std::string> types = {"inf", "log", "war", "err"};
        
        for (const auto& type : types) {
            archive_log_by_type(type);
        }
        
        write_internal_log("启动归档完成，启动次数: " + std::to_string(startup_count_));
    }

    void LogFileManager::archive_log_by_type(const std::string& type_str) {
        std::lock_guard<std::mutex> lock(file_mutex_);

        // 关闭该类型的持久句柄，避免归档时文件被占用
        auto it = log_files_.find(type_str);
        if (it != log_files_.end()) {
            it->second.close();
            log_files_.erase(it);
        }

        std::vector<std::filesystem::path> log_files;

        // 判断文件是否为该类型的待归档日志文件：
        // 格式1: type_str.txt（无时间戳）
        // 格式2: type_str_YYYY-MM-DD.txt（有时间戳）
        // 严格匹配可排除 log_manager.txt 等内部管理日志被误归档
        auto is_archive_candidate = [&](const std::string& filename) -> bool {
            // 无时间戳格式
            if (filename == type_str + ".txt") {
                return true;
            }

            // 有时间戳格式：type_str_YYYY-MM-DD.txt
            const std::string prefix = type_str + "_";
            const std::string suffix = ".txt";
            if (filename.size() != prefix.size() + 10 + suffix.size()) {
                return false;
            }
            if (filename.compare(0, prefix.size(), prefix) != 0 ||
                filename.compare(filename.size() - suffix.size(), suffix.size(), suffix) != 0) {
                return false;
            }

            std::string date_part = filename.substr(prefix.size(), 10);
            if (date_part[4] != '-' || date_part[7] != '-') {
                return false;
            }
            for (size_t i = 0; i < date_part.size(); ++i) {
                if (i == 4 || i == 7) {
                    continue;
                }
                if (!std::isdigit(static_cast<unsigned char>(date_part[i]))) {
                    return false;
                }
            }
            return true;
        };

        for (const auto& entry : std::filesystem::directory_iterator(log_dir_path_)) {
            if (entry.is_regular_file()) {
                std::string filename = entry.path().filename().string();
                if (is_archive_candidate(filename)) {
                    log_files.push_back(entry.path());
                }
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

    void LogFileManager::check_and_archive_by_size() {
        // ── R4 死锁修复 ──
        // 旧实现：本函数先持 file_mutex_（写锁），再在循环里调 archive_log_by_type()
        // ——后者内部第一行也要 lock file_mutex_。std::mutex 非递归 ⇒ 第二次 lock 直接
        // 抛 system_error("resource deadlock would occur")，被本函数的 catch 当作
        // "检查文件大小失败" 吞掉 ⇒ mid-run 归档从未执行、日志无限增长到 434MB
        // （log_manager.txt 实测 49 次、每 check_interval_ms=5000 一次）。
        // 修法：本函数**不再持 file_mutex_**——大小探测只读 filesystem 路径；真正
        // 归档时由 archive_log_by_type() 自行持锁（它先关该类型持久句柄，与写线程
        // write_log_to_file 的持锁互斥），锁只在同一函数内单次获取，无重入。
        //
        // ── 丢行防御：先无条件写出消息，再做 size 检查触发的分割 ──
        // 写路径（异步 writer → write_log_to_file）与本检查路径本就分线程；分割前
        // 先 flush_queue() 把队列中尚未落盘的消息全部写出 ⇒ 分割时刻「消息必已先
        // 落盘」，且本函数后续任何异常都不可能回头吞掉已入队消息（单条异常最多
        // 影响本次分割，不再与消息写出生命周期耦合）。
        flush_queue();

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
                        archive_log_by_type(type);   // 内部自行持 file_mutex_（无重入）
                    }
                } catch (const std::exception& e) {
                    write_internal_log("检查文件大小失败: " + std::string(e.what()));
                }
            }
        }
    }

    void LogFileManager::compress_file(const std::filesystem::path& source, const std::filesystem::path& dest) {
        std::ifstream input(source, std::ios::binary);
        std::ofstream output(dest, std::ios::binary);
        
        if (!input.is_open() || !output.is_open()) {
            throw std::runtime_error("无法打开文件进行压缩");
        }
        
        output << input.rdbuf();
        
        write_internal_log("压缩文件: " + source.filename().string() + " -> " + dest.filename().string());
    }

    void LogFileManager::clean_old_archives() {
        std::lock_guard<std::mutex> lock(file_mutex_);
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

    void LogFileManager::flush_queue() {
        // 注意：此函数在 stop() 中 writer 已 join 后调用，无竟态
        // 在未被公开 flush() 调用时，与 async writer 通过 queue_mutex_ 竞争。
        // 【行序】整段（取条→写完）持 queue_mutex_，与 writer 的批量出队互斥 ⇒
        //   monitor/split 线程的 flush 不会在 writer 出队后插入写入造成行序倒置。
        // 【锁序】持 queue_mutex_ 期间 write_log_to_file 内部再取 file_mutex_ ——
        //   恒为 queue_mutex_ → file_mutex_ 单向（唯一安全序，绝不可反向）。
        // 【丢条】改为**先写成功再弹出**：front 写、成功后 pop；写抛异常时该条
        //   仍留在队首（不丢），记内部日志后 break 退出（避免持锁死循环重试），
        //   留待下次 flush 重试。
        std::lock_guard<std::mutex> lock(queue_mutex_);
        while (!log_queue_.empty()) {
            try {
                write_log_to_file(log_queue_.front());   // 先写队首，成功才弹
            } catch (const std::exception& e) {
                write_internal_log(std::string("flush 写日志失败(保留该条): ") + e.what());
                break;
            } catch (...) {
                write_internal_log("flush 写日志失败(保留该条): 未知异常");
                break;
            }
            log_queue_.pop();   // 写成功才出队 —— 写失败不丢条
        }
    }

    void LogFileManager::write_internal_log(const std::string& message) {
        std::lock_guard<std::mutex> lock(internal_log_mutex_);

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
        
        std::string log_line = "[" + std::string(time_str) + "] [LOG_MANAGER] " + message + "\r\n";
        
        try {
            std::filesystem::path internal_log = log_dir_path_ / "log_manager.txt";
            std::ofstream file(internal_log, std::ios::app | std::ios::binary);
            if (file.is_open()) {
                file.write(log_line.data(), log_line.size());
                file.flush();
            }
        } catch (...) {
        }
    }

    LogFileManager& get_log_file_manager() {
        static LogFileManager g_log_file_manager;
        return g_log_file_manager;
    }

    void init_log_manager(const log_archive_config& config) {
        get_log_file_manager().set_config(config);
        get_log_file_manager().initialize();
    }

    void make_print_string(print_type type, std::string& out_str, std::ostringstream& oss) {
        size_t estimated_size = 55 + out_str.size();
        oss.str("");
        oss.str().reserve(estimated_size);

        if (get_thread_id_enable()) oss << "[" << std::this_thread::get_id() << "] ";

        switch (type) {
            case _inf:
                if (get_is_TTY()) oss << ansi::green << "|INF|" << get_console().now_color << out_str;
                else oss << "|INF|" << out_str;
                break;
            case _log:
                if (get_log_enable()) {
                    if (get_is_TTY()) oss << ansi::yellow << "|LOG|" << get_console().now_color << out_str;
                    else oss << "|LOG|" << out_str;
                }
                else {
                    oss.str("");
                }
                break;
            case _war:
                if (get_is_TTY()) oss << ansi::yellow << "|WAR|" << out_str << get_console().now_color;
                else oss << "|WAR|" << out_str;
                break;
            case _err:
                if (get_is_TTY()) oss << ansi::red << "|ERR|" << out_str << get_console().now_color;
                else oss << "|ERR|" << out_str;
                break;
            default:
                throw std::runtime_error("不支持的输出类型！");
                break;
        }
    }

}  // namespace MES

unsigned int print(MES::print_type type, std::string str, bool is_internal) {
    if (!is_internal) std::lock_guard<std::mutex> lock(MES::get_console().get_mutex());

    // 阶段1：替换内置占位符（{EXE_PATH}, {SYSTEM_TYPE}, {DATE}, {TIME}, {TIMESTAMP}, {PID}, {TID}）
    str = MES::fmt::replace_placeholders(str);

    std::ostringstream oss;
    try {
        MES::make_print_string(type, str, oss);
    }
    catch (const std::exception& e) {
        print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
        return static_cast<unsigned int>(MES::get_count());
    }

    if (!oss.str().empty()) {
        if (MES::get_output_callback()) {
            MES::get_output_callback()(type, oss.str());
        }

        std::string console_line = oss.str() + "\n";
        std::cout.write(console_line.data(), console_line.size());
        std::cout.flush();
    }

    if (type == MES::_log || MES::get_log_enable()) {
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
        if (MES::get_thread_id_enable()) logOss << "[" << std::this_thread::get_id() << "] ";
        switch (type) {
            case MES::_inf: logOss << "|INF|"; break;
            case MES::_log: logOss << "|LOG|"; break;
            case MES::_war: logOss << "|WAR|"; break;
            case MES::_err: logOss << "|ERR|"; break;
        }
        logOss << logStr;
        MES::get_log_file_manager().add_log(type, logOss.str());
    }

    if (MES::get_log_enable()) {
        if (MES::get_count() == MES::get_cursor_pos()) {
            MES::get_cursor_pos() = ++MES::get_count();
        }
        else {
            ++MES::get_cursor_pos();
        }
    }

    const uint64_t warning_threshold = UINT64_MAX - 1000000000;
    if (MES::get_count() >= warning_threshold) {
        static bool overflow_warned = false;
        if (!overflow_warned) {
            std::ostringstream warn_oss;
            warn_oss << ansi::yellow << "[警告] 输出行计数接近溢出！" << ansi::reset;
            std::cout << warn_oss.str() << std::endl;
            overflow_warned = true;
        }
    }

    if (MES::get_count() == UINT64_MAX) {
        MES::get_count() = 0;
        MES::get_cursor_pos() = 0;
        static bool overflow_cleared = false;
        if (!overflow_cleared) {
            std::ostringstream reset_oss;
            reset_oss << ansi::yellow << "[警告] 输出行计数溢出，已重置！" << ansi::reset;
            std::cout << reset_oss.str() << std::endl;
            overflow_cleared = true;
        }
    }

    return static_cast<unsigned int>(MES::get_cursor_pos());
}

unsigned int print_at(unsigned int row, MES::print_type type, std::string str, bool is_internal) {
    if (!is_internal) std::lock_guard<std::mutex> lock(MES::get_console().get_mutex());

    // 阶段1：替换内置占位符
    str = MES::fmt::replace_placeholders(str);

    if (row > MES::get_count()) {
        MES::get_console().move_cursor(static_cast<int>(MES::get_cursor_pos()), 0, true);
        print(MES::_err, "MES::print_at() 行号超出范围！", true);
        print(type, str, true);

        return static_cast<unsigned int>(MES::get_cursor_pos());
    }

    MES::get_console().save_cursor_pos(true);

    MES::get_console().set_cursor_pos(row, 0, true);

    std::ostringstream oss;
    try {
        MES::make_print_string(type, str, oss);
    }
    catch (const std::exception& e) {
        print(MES::_err, "MES::print() 异常：" + std::string(e.what()), true);
        return static_cast<unsigned int>(MES::get_count());
    }

    if (!oss.str().empty()) {
        if (MES::get_output_callback()) {
            MES::get_output_callback()(type, oss.str());
        }

        {
            const std::string& print_at_str = oss.str();
            std::cout.write(print_at_str.data(), print_at_str.size());
        }
    }

    if (type == MES::_log || MES::get_log_enable()) {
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
        if (MES::get_thread_id_enable()) logOss << "[" << std::this_thread::get_id() << "] ";
        switch (type) {
            case MES::_inf: logOss << "|INF|"; break;
            case MES::_log: logOss << "|LOG|"; break;
            case MES::_war: logOss << "|WAR|"; break;
            case MES::_err: logOss << "|ERR|"; break;
        }
        logOss << logStr;
        MES::get_log_file_manager().add_log(type, logOss.str());
    }

    MES::get_console().restore_cursor_pos(true);

    return row;
}

/**
 * @brief 从标准输入读取一行用户输入
 *
 * 性能优化：
 *   - 直接使用 std::cout.write() 避免不必要的字符串流开销
 *   - 使用 std::lock_guard 确保线程安全
 *   - 使用 std::cout.flush() 确保提示符立即显示
 *
 * @param prompt 提示符字符串（为空时不显示提示符）
 * @return 用户输入的字符串
 */
std::string input(std::string prompt) {
    if (!prompt.empty()) {
        std::lock_guard<std::mutex> lock(MES::get_console().get_mutex());
        std::cout.write(prompt.data(), prompt.size());
        std::cout << '>';
        std::cout.flush();
    }
    std::string input_str;
    std::getline(std::cin, input_str);
    return input_str;
}

// ==================== input_scanf 实现 ====================

namespace detail {

    // 类型字符串到类型的映射
    inline bool parse_type_placeholder(const std::string& type_str, std::istringstream& iss, void* arg, char type_char) {
        if (type_str == "int" || type_str == "d") {
            int* p = static_cast<int*>(arg);
            iss >> *p;
            return iss.good() || iss.eof();
        } else if (type_str == "float" || type_str == "f") {
            float* p = static_cast<float*>(arg);
            iss >> *p;
            return iss.good() || iss.eof();
        } else if (type_str == "double" || type_str == "lf") {
            double* p = static_cast<double*>(arg);
            iss >> *p;
            return iss.good() || iss.eof();
        } else if (type_str == "string" || type_str == "s") {
            std::string* p = static_cast<std::string*>(arg);
            iss >> *p;
            return iss.good() || iss.eof();
        } else if (type_str == "char" || type_str == "c") {
            char* p = static_cast<char*>(arg);
            iss >> *p;
            return iss.good() || iss.eof();
        } else if (type_str == "bool") {
            bool* p = static_cast<bool*>(arg);
            int val;
            iss >> val;
            *p = (val != 0);
            return iss.good() || iss.eof();
        } else if (type_str == "hex" || type_str == "x") {
            int* p = static_cast<int*>(arg);
            iss >> std::hex >> *p >> std::dec;
            return iss.good() || iss.eof();
        } else if (type_str == "oct" || type_str == "o") {
            int* p = static_cast<int*>(arg);
            iss >> std::oct >> *p >> std::dec;
            return iss.good() || iss.eof();
        } else {
            return false;
        }
    }

    // 递归处理参数包的辅助函数
    template<typename T>
    void process_scanf_args(std::istringstream& iss, const std::vector<std::string>& type_placeholders, size_t& index, T& arg) {
        if (index < type_placeholders.size()) {
            const std::string& type_str = type_placeholders[index];
            void* arg_ptr = static_cast<void*>(&arg);

            // 根据类型字符串解析
            if (type_str == "int" || type_str == "d") {
                int* p = static_cast<int*>(arg_ptr);
                iss >> *p;
            } else if (type_str == "float" || type_str == "f") {
                float* p = static_cast<float*>(arg_ptr);
                iss >> *p;
            } else if (type_str == "double" || type_str == "lf") {
                double* p = static_cast<double*>(arg_ptr);
                iss >> *p;
            } else if (type_str == "string" || type_str == "s") {
                std::string* p = static_cast<std::string*>(arg_ptr);
                iss >> *p;
            } else if (type_str == "char" || type_str == "c") {
                char* p = static_cast<char*>(arg_ptr);
                iss >> *p;
            } else if (type_str == "bool") {
                bool* p = static_cast<bool*>(arg_ptr);
                int val;
                iss >> val;
                *p = (val != 0);
            } else if (type_str == "hex" || type_str == "x") {
                int* p = static_cast<int*>(arg_ptr);
                iss >> std::hex >> *p >> std::dec;
            } else if (type_str == "oct" || type_str == "o") {
                int* p = static_cast<int*>(arg_ptr);
                iss >> std::oct >> *p >> std::dec;
            }
            ++index;
        }
    }

    // 递归处理多个参数
    template<typename First, typename... Rest>
    void process_scanf_args(std::istringstream& iss, const std::vector<std::string>& type_placeholders, size_t& index, First& first, Rest&... rest) {
        process_scanf_args(iss, type_placeholders, index, first);
        process_scanf_args(iss, type_placeholders, index, rest...);
    }

} // namespace detail
