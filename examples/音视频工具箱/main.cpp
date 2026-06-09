/**
 * @file main.cpp
 * @brief 音视频工具箱 - 主程序入口
 * 
 * 功能：
 * - 音视频格式转换
 * - 音视频资源下载
 * - 任务链支持
 * - 极简风格界面
 */

#include <iostream>
#include <string>
#include <vector>
#include <filesystem>

#include "task_manager.h"
#include "config_manager.h"
#include "convert_cmd.h"
#include "download_cmd.h"
#include "task_chain.h"
#include "ui_renderer.h"

#include "../include/message/print.hpp"
#include "../include/message/progress_bar.hpp"
#include "../include/communication/ffmpeg/ffmpeg_wrapper.hpp"
#include "../include/communication/aria2/aria2_rpc.hpp"

namespace av {

// ==============================================================================
// 任务管理器实现
// ==============================================================================

Task::Task(TaskType type, const std::string& name)
    : type_(type), name_(name) {
    progress_.start_time = std::chrono::system_clock::now();
}

TaskProgress Task::get_progress() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return progress_;
}

void Task::pause() {
    set_status(TaskStatus::PAUSED);
}

void Task::resume() {
    if (status_ == TaskStatus::PAUSED) {
        set_status(TaskStatus::RUNNING);
    }
}

void Task::cancel() {
    set_status(TaskStatus::CANCELLED);
    notify_completion(false, "任务已取消");
}

void Task::update_progress(const TaskProgress& progress) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        progress_ = progress;
    }
    if (progress_cb_) {
        progress_cb_(progress);
    }
}

void Task::set_status(TaskStatus status) {
    status_ = status;
}

void Task::notify_completion(bool success, const std::string& message) {
    progress_.end_time = std::chrono::system_clock::now();
    if (completion_cb_) {
        completion_cb_(success, message);
    }
}

// 转换任务实现
ConvertTask::ConvertTask(
    const std::string& input_path,
    const std::string& output_path,
    const std::vector<std::string>& options
) : Task(TaskType::CONVERT, "转换: " + std::filesystem::path(input_path).filename().string()),
   input_path_(input_path),
   output_path_(output_path),
   options_(options) {}

void ConvertTask::start() {
    set_status(TaskStatus::RUNNING);
    
    // 提交到线程池执行
    auto& pool = thread::get_pool();
    pool.submit([this]() {
        ffmpeg::FFmpegWrapper ffmpeg;
        
        // 设置进度回调
        ffmpeg.set_progress_callback([this](const ffmpeg::ProgressInfo& info) {
            TaskProgress progress;
            progress.percent = info.progress_percent;
            progress.current = static_cast<uint64_t>(info.current_time * 1000);
            progress.total = static_cast<uint64_t>(info.total_time * 1000);
            progress.speed = info.speed;
            progress.status_text = "处理中...";
            update_progress(progress);
        });
        
        // 执行转换
        auto result = ffmpeg.convert_video(input_path_, output_path_, options_);
        
        if (result.success) {
            set_status(TaskStatus::COMPLETED);
            notify_completion(true, "转换完成");
        } else {
            set_status(TaskStatus::FAILED);
            notify_completion(false, result.error_message);
        }
    });
}

// 下载任务实现
DownloadTask::DownloadTask(
    const std::string& url,
    const std::string& output_dir,
    const std::string& filename
) : Task(TaskType::DOWNLOAD, "下载: " + url),
   url_(url),
   output_dir_(output_dir),
   filename_(filename) {}

void DownloadTask::start() {
    set_status(TaskStatus::RUNNING);
    
    auto& pool = thread::get_pool();
    pool.submit([this]() {
        try {
            aria2_rpc::aria2_client client;
            
            std::map<std::string, std::string> options;
            if (!output_dir_.empty()) options["dir"] = output_dir_;
            if (!filename_.empty()) options["out"] = filename_;
            
            gid_ = client.add_uri({url_}, options);
            
            // 轮询状态
            while (true) {
                auto status = client.tell_status(gid_);
                
                TaskProgress progress;
                if (status.total_length > 0) {
                    progress.percent = static_cast<double>(status.completed_length) / status.total_length * 100;
                }
                progress.current = status.completed_length;
                progress.total = status.total_length;
                progress.speed = static_cast<double>(status.download_speed);
                progress.status_text = status.status;
                update_progress(progress);
                
                if (status.status == "complete") {
                    set_status(TaskStatus::COMPLETED);
                    notify_completion(true, "下载完成");
                    break;
                } else if (status.status == "error") {
                    set_status(TaskStatus::FAILED);
                    notify_completion(false, status.error_message);
                    break;
                } else if (status_ == TaskStatus::PAUSED) {
                    client.pause(gid_);
                    break;
                } else if (status_ == TaskStatus::CANCELLED) {
                    client.remove(gid_);
                    break;
                }
                
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
        } catch (const std::exception& e) {
            set_status(TaskStatus::FAILED);
            notify_completion(false, e.what());
        }
    });
}

void DownloadTask::pause() {
    set_status(TaskStatus::PAUSED);
}

void DownloadTask::resume() {
    if (status_ == TaskStatus::PAUSED) {
        set_status(TaskStatus::RUNNING);
        aria2_rpc::aria2_client client;
        client.unpause(gid_);
    }
}

// 任务管理器实现
TaskManager& TaskManager::instance() {
    static TaskManager instance;
    return instance;
}

TaskManager::TaskManager() = default;

TaskManager::~TaskManager() {
    shutdown();
}

void TaskManager::init(size_t thread_count) {
    if (initialized_) return;
    
    auto& pool = thread::get_pool();
    pool.init(thread_count);
    initialized_ = true;
    
    print(MES::_inf, "<TaskManager> 初始化完成，线程数: " + std::to_string(thread_count));
}

uid::UID TaskManager::add_task(std::shared_ptr<Task> task) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto uid = task->get_uid();
    tasks_[uid.to_string()] = task;
    print(MES::_log, "<TaskManager> 添加任务: " + task->get_name() + " [" + uid.to_string() + "]");
    return uid;
}

void TaskManager::remove_task(const uid::UID& uid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tasks_.find(uid.to_string());
    if (it != tasks_.end()) {
        it->second->cancel();
        tasks_.erase(it);
    }
}

void TaskManager::pause_task(const uid::UID& uid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tasks_.find(uid.to_string());
    if (it != tasks_.end()) {
        it->second->pause();
    }
}

void TaskManager::resume_task(const uid::UID& uid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tasks_.find(uid.to_string());
    if (it != tasks_.end()) {
        it->second->resume();
    }
}

void TaskManager::cancel_task(const uid::UID& uid) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tasks_.find(uid.to_string());
    if (it != tasks_.end()) {
        it->second->cancel();
    }
}

std::shared_ptr<Task> TaskManager::get_task(const uid::UID& uid) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tasks_.find(uid.to_string());
    return it != tasks_.end() ? it->second : nullptr;
}

std::vector<std::shared_ptr<Task>> TaskManager::get_all_tasks() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::shared_ptr<Task>> result;
    for (const auto& [_, task] : tasks_) {
        result.push_back(task);
    }
    return result;
}

void TaskManager::pause_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [_, task] : tasks_) {
        task->pause();
    }
}

void TaskManager::resume_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [_, task] : tasks_) {
        task->resume();
    }
}

void TaskManager::cancel_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [_, task] : tasks_) {
        task->cancel();
    }
}

void TaskManager::clear_completed() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = tasks_.begin(); it != tasks_.end(); ) {
        auto status = it->second->get_status();
        if (status == TaskStatus::COMPLETED || status == TaskStatus::FAILED || status == TaskStatus::CANCELLED) {
            it = tasks_.erase(it);
        } else {
            ++it;
        }
    }
}

size_t TaskManager::total_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tasks_.size();
}

size_t TaskManager::running_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& [_, task] : tasks_) {
        if (task->get_status() == TaskStatus::RUNNING) ++count;
    }
    return count;
}

size_t TaskManager::pending_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& [_, task] : tasks_) {
        if (task->get_status() == TaskStatus::PENDING) ++count;
    }
    return count;
}

size_t TaskManager::completed_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const auto& [_, task] : tasks_) {
        if (task->get_status() == TaskStatus::COMPLETED) ++count;
    }
    return count;
}

void TaskManager::shutdown() {
    if (!initialized_) return;
    
    cancel_all();
    auto& pool = thread::get_pool();
    pool.shut_down();
    initialized_ = false;
}

// ==============================================================================
// 配置管理器实现
// ==============================================================================

ConfigManager& ConfigManager::instance() {
    static ConfigManager instance;
    return instance;
}

ConfigManager::ConfigManager() {
    // 获取程序所在目录
    base_dir_ = std::filesystem::current_path().string();
}

bool ConfigManager::init(const std::string& config_path) {
    config_path_ = config_path.empty() ? get_default_config_path() : config_path;
    
    // 尝试加载配置文件
    if (std::filesystem::exists(config_path_)) {
        try {
            auto& cfg = config::get_config();
            if (cfg.load(config_path_)) {
                // 从配置文件读取设置
                output_dir_ = cfg.get_string("output_dir", output_dir_);
                audio_dir_ = cfg.get_string("audio_dir", audio_dir_);
                video_dir_ = cfg.get_string("video_dir", video_dir_);
                image_dir_ = cfg.get_string("image_dir", image_dir_);
                other_dir_ = cfg.get_string("other_dir", other_dir_);
                
                ffmpeg_path_ = cfg.get_string("ffmpeg_path", "");
                aria2_port_ = cfg.get_int("aria2_port", aria2_port_);
                max_concurrent_downloads_ = cfg.get_int("max_concurrent_downloads", max_concurrent_downloads_);
                
                default_crf_ = cfg.get_int("default_crf", default_crf_);
                default_preset_ = cfg.get_string("default_preset", default_preset_);
                default_audio_codec_ = cfg.get_string("default_audio_codec", default_audio_codec_);
                default_audio_bitrate_ = cfg.get_string("default_audio_bitrate", default_audio_bitrate_);
                
                auto_start_ = cfg.get_bool("auto_start", auto_start_);
                show_progress_ = cfg.get_bool("show_progress", show_progress_);
                max_visible_tasks_ = cfg.get_int("max_visible_tasks", max_visible_tasks_);
                
                print(MES::_inf, "<ConfigManager> 配置加载成功: " + config_path_);
            }
        } catch (const std::exception& e) {
            print(MES::_war, "<ConfigManager> 配置加载失败: " + std::string(e.what()));
        }
    }
    
    ensure_directories_exist();
    return true;
}

std::string ConfigManager::get_default_config_path() const {
    return (std::filesystem::path(base_dir_) / "res" / "config.json").string();
}

std::string ConfigManager::get_output_dir() const { return output_dir_; }
std::string ConfigManager::get_audio_dir() const { return audio_dir_; }
std::string ConfigManager::get_video_dir() const { return video_dir_; }
std::string ConfigManager::get_image_dir() const { return image_dir_; }
std::string ConfigManager::get_other_dir() const { return other_dir_; }
std::string ConfigManager::get_temp_dir() const { return temp_dir_; }

void ConfigManager::set_output_dir(const std::string& path) { output_dir_ = path; }
void ConfigManager::set_audio_dir(const std::string& path) { audio_dir_ = path; }
void ConfigManager::set_video_dir(const std::string& path) { video_dir_ = path; }

std::string ConfigManager::get_ffmpeg_path() const { return ffmpeg_path_; }
std::string ConfigManager::get_ffprobe_path() const { return ""; }
void ConfigManager::set_ffmpeg_path(const std::string& path) { ffmpeg_path_ = path; }

std::string ConfigManager::get_aria2_path() const { return ""; }
int ConfigManager::get_aria2_port() const { return aria2_port_; }
int ConfigManager::get_max_concurrent_downloads() const { return max_concurrent_downloads_; }
void ConfigManager::set_aria2_port(int port) { aria2_port_ = port; }
void ConfigManager::set_max_concurrent_downloads(int count) { max_concurrent_downloads_ = count; }

int ConfigManager::get_default_video_crf() const { return default_crf_; }
std::string ConfigManager::get_default_video_preset() const { return default_preset_; }
std::string ConfigManager::get_default_audio_codec() const { return default_audio_codec_; }
std::string ConfigManager::get_default_audio_bitrate() const { return default_audio_bitrate_; }

bool ConfigManager::get_auto_start_tasks() const { return auto_start_; }
bool ConfigManager::get_show_progress_bars() const { return show_progress_; }
int ConfigManager::get_max_visible_tasks() const { return max_visible_tasks_; }

void ConfigManager::ensure_directories_exist() {
    std::vector<std::string> dirs = {output_dir_, audio_dir_, video_dir_, image_dir_, other_dir_, temp_dir_};
    for (const auto& dir : dirs) {
        if (!std::filesystem::exists(dir)) {
            std::filesystem::create_directories(dir);
        }
    }
}

bool ConfigManager::save() {
    return save_as(config_path_);
}

bool ConfigManager::save_as(const std::string& path) {
    try {
        nlohmann::json cfg;
        cfg["output_dir"] = output_dir_;
        cfg["audio_dir"] = audio_dir_;
        cfg["video_dir"] = video_dir_;
        cfg["image_dir"] = image_dir_;
        cfg["other_dir"] = other_dir_;
        cfg["ffmpeg_path"] = ffmpeg_path_;
        cfg["aria2_port"] = aria2_port_;
        cfg["max_concurrent_downloads"] = max_concurrent_downloads_;
        cfg["default_crf"] = default_crf_;
        cfg["default_preset"] = default_preset_;
        cfg["default_audio_codec"] = default_audio_codec_;
        cfg["default_audio_bitrate"] = default_audio_bitrate_;
        cfg["auto_start"] = auto_start_;
        cfg["show_progress"] = show_progress_;
        cfg["max_visible_tasks"] = max_visible_tasks_;
        
        std::ofstream file(path);
        file << cfg.dump(4);
        return true;
    } catch (const std::exception& e) {
        print(MES::_err, "<ConfigManager> 保存配置失败: " + std::string(e.what()));
        return false;
    }
}

void ConfigManager::reset_to_default() {
    output_dir_ = "tmp";
    audio_dir_ = "tmp/audio";
    video_dir_ = "tmp/video";
    image_dir_ = "tmp/image";
    other_dir_ = "tmp/other";
    temp_dir_ = "tmp";
    ensure_directories_exist();
}

// ==============================================================================
// 转换命令实现
// ==============================================================================

ConvertCommand::ConvertCommand() {
    auto& cfg = ConfigManager::instance();
    if (!cfg.get_ffmpeg_path().empty()) {
        ffmpeg_.set_ffmpeg_path(cfg.get_ffmpeg_path());
    }
}

bool ConvertCommand::is_ffmpeg_available() const {
    return ffmpeg_.is_available();
}

std::string ConvertCommand::get_ffmpeg_version() const {
    return const_cast<ffmpeg::FFmpegWrapper&>(ffmpeg_).get_version();
}

std::shared_ptr<ConvertTask> ConvertCommand::create_convert_task(const ConvertOptions& options) {
    return std::make_shared<ConvertTask>(options.input_path, options.output_path, options.extra_args);
}

uid::UID ConvertCommand::convert_video(
    const std::string& input,
    const std::string& output,
    const std::vector<std::string>& options
) {
    auto task = std::make_shared<ConvertTask>(input, output, options);
    task->start();
    return TaskManager::instance().add_task(task);
}

uid::UID ConvertCommand::extract_audio(
    const std::string& input,
    const std::string& output,
    const std::string& codec,
    const std::string& bitrate
) {
    auto task = std::make_shared<ConvertTask>(input, output);
    // 这里需要特殊处理音频提取
    task->start();
    return TaskManager::instance().add_task(task);
}

uid::UID ConvertCommand::compress_video(
    const std::string& input,
    const std::string& output,
    int crf,
    const std::string& preset
) {
    std::vector<std::string> options = {
        "-c:v", "libx264",
        "-crf", std::to_string(crf),
        "-preset", preset
    };
    return convert_video(input, output, options);
}

uid::UID ConvertCommand::trim_video(
    const std::string& input,
    const std::string& output,
    double start_time,
    double duration
) {
    std::vector<std::string> options = {
        "-ss", std::to_string(start_time),
        "-t", std::to_string(duration),
        "-c", "copy"
    };
    return convert_video(input, output, options);
}

uid::UID ConvertCommand::scale_video(
    const std::string& input,
    const std::string& output,
    int width,
    int height
) {
    std::string scale = std::to_string(width) + ":" + std::to_string(height);
    std::vector<std::string> options = {"-vf", "scale=" + scale};
    return convert_video(input, output, options);
}

std::optional<ffmpeg::MediaInfo> ConvertCommand::get_media_info(const std::string& file_path) {
    return ffmpeg_.get_media_info(file_path);
}

void ConvertCommand::set_progress_callback(ffmpeg::ProgressCallback cb) {
    ffmpeg_.set_progress_callback(std::move(cb));
}

// ==============================================================================
// 下载命令实现
// ==============================================================================

DownloadCommand::DownloadCommand() {
    try {
        aria2_client_ = std::make_unique<aria2_rpc::aria2_client>();
    } catch (const std::exception& e) {
        print(MES::_war, "<DownloadCommand> aria2 初始化失败: " + std::string(e.what()));
    }
}

bool DownloadCommand::is_aria2_available() const {
    return aria2_rpc::aria2_client::is_aria2c_available();
}

bool DownloadCommand::is_service_running() const {
    return aria2_rpc::aria2_client::is_service_running();
}

bool DownloadCommand::start_service() {
    if (is_service_running()) return true;
    try {
        aria2_client_ = std::make_unique<aria2_rpc::aria2_client>();
        service_started_ = true;
        return true;
    } catch (...) {
        return false;
    }
}

void DownloadCommand::stop_service() {
    aria2_client_.reset();
    service_started_ = false;
}

std::shared_ptr<DownloadTask> DownloadCommand::create_download_task(const DownloadOptions& options) {
    std::string filename = options.filename;
    if (filename.empty() && !options.urls.empty()) {
        // 从 URL 提取文件名
        auto pos = options.urls[0].find_last_of("/\\");
        if (pos != std::string::npos) {
            filename = options.urls[0].substr(pos + 1);
        }
    }
    return std::make_shared<DownloadTask>(
        options.urls.empty() ? "" : options.urls[0],
        options.output_dir,
        filename
    );
}

uid::UID DownloadCommand::download(
    const std::string& url,
    const std::string& output_dir,
    const std::string& filename
) {
    auto task = std::make_shared<DownloadTask>(url, output_dir, filename);
    task->start();
    return TaskManager::instance().add_task(task);
}

uid::UID DownloadCommand::download_torrent(
    const std::string& torrent_path,
    const std::string& output_dir
) {
    // TODO: 实现 torrent 下载
    print(MES::_err, "<DownloadCommand> Torrent 下载尚未实现");
    return uid::UID();
}

uid::UID DownloadCommand::download_magnet(
    const std::string& magnet_link,
    const std::string& output_dir
) {
    auto task = std::make_shared<DownloadTask>(magnet_link, output_dir);
    task->start();
    return TaskManager::instance().add_task(task);
}

void DownloadCommand::pause(const std::string& gid) {
    if (aria2_client_) aria2_client_->pause(gid);
}

void DownloadCommand::resume(const std::string& gid) {
    if (aria2_client_) aria2_client_->unpause(gid);
}

void DownloadCommand::remove(const std::string& gid) {
    if (aria2_client_) aria2_client_->remove(gid);
}

aria2_rpc::task_status DownloadCommand::get_status(const std::string& gid) {
    if (aria2_client_) return aria2_client_->tell_status(gid);
    return {};
}

std::vector<std::string> DownloadCommand::get_active_downloads() {
    if (aria2_client_) return aria2_client_->tell_active();
    return {};
}

std::vector<std::string> DownloadCommand::get_waiting_downloads() {
    if (aria2_client_) return aria2_client_->tell_waiting();
    return {};
}

std::vector<std::string> DownloadCommand::get_stopped_downloads() {
    if (aria2_client_) return aria2_client_->tell_stopped();
    return {};
}

nlohmann::json DownloadCommand::get_global_stat() {
    if (aria2_client_) return aria2_client_->get_global_stat();
    return {};
}

// ==============================================================================
// UI 渲染器实现
// ==============================================================================

UIRenderer::UIRenderer() = default;

void UIRenderer::init() {
    print(MES::_inf, "<UIRenderer> 初始化界面...");
}

void UIRenderer::render() {
    clear_screen();
    render_header();
    render_menu();
    render_task_list();
    render_status_bar();
}

void UIRenderer::render_header() {
    std::cout << ansi::cyan << "╔══════════════════════════════════════════════════════════════╗\n";
    std::cout << "║           音视频工具箱 v" AV_TOOLBOX_VERSION "                          ║\n";
    std::cout << "╚══════════════════════════════════════════════════════════════╝" << ansi::reset << "\n\n";
}

void UIRenderer::render_menu() {
    std::cout << ansi::yellow << "【操作菜单】\n" << ansi::reset;
    std::cout << "─────────────────────────────────────────\n";
    
    for (size_t i = 0; i < menu_items_.size(); ++i) {
        const auto& item = menu_items_[i];
        std::string prefix = (i == static_cast<size_t>(selected_menu_index_)) ? "→ " : "  ";
        std::string color = item.enabled ? std::string(ansi::cyan) : std::string(ansi::reset);
        
        std::cout << prefix << color << item.key << ansi::reset << " - " << item.label;
        if (!item.description.empty()) {
            std::cout << " (" << item.description << ")";
        }
        std::cout << "\n";
    }
    std::cout << "\n";
}

void UIRenderer::render_task_list() {
    auto tasks = TaskManager::instance().get_all_tasks();
    
    std::cout << ansi::yellow << "【任务列表】" << ansi::reset;
    std::cout << " (共 " << tasks.size() << " 个任务)\n";
    std::cout << "─────────────────────────────────────────\n";
    
    if (tasks.empty()) {
        std::cout << "  暂无任务\n\n";
        return;
    }
    
    size_t visible_count = std::min(tasks.size(), static_cast<size_t>(max_visible_tasks_));
    for (size_t i = 0; i < visible_count; ++i) {
        draw_task_item(tasks[i], static_cast<int>(i));
    }
    
    if (tasks.size() > static_cast<size_t>(max_visible_tasks_)) {
        std::cout << "  ... 还有 " << (tasks.size() - max_visible_tasks_) << " 个任务\n";
    }
    std::cout << "\n";
}

void UIRenderer::render_status_bar() {
    auto& tm = TaskManager::instance();
    std::cout << "─────────────────────────────────────────\n";
    std::cout << ansi::green << "运行: " << tm.running_count() << ansi::reset << " | ";
    std::cout << ansi::yellow << "等待: " << tm.pending_count() << ansi::reset << " | ";
    std::cout << ansi::cyan << "完成: " << tm.completed_count() << ansi::reset << "\n";
    
    if (!message_.empty()) {
        std::string color = message_is_error_ ? std::string(ansi::red) : std::string(ansi::green);
        std::cout << color << message_ << ansi::reset << "\n";
    }
}

void UIRenderer::draw_task_item(const std::shared_ptr<Task>& task, int y) {
    auto progress = task->get_progress();
    auto status = task->get_status();
    
    std::string status_str = format_task_status(status);
    std::string type_str = format_task_type(task->get_type());
    
    // 任务名称
    std::cout << "  " << type_str << " " << task->get_name() << "\n";
    
    // 进度条
    std::cout << "    ";
    draw_progress_bar(0, 0, 30, progress.percent, status_str);
    std::cout << "\n";
}

void UIRenderer::draw_progress_bar(int x, int y, int width, double percent, const std::string& label) {
    int filled = static_cast<int>(percent / 100.0 * width);
    
    std::cout << "[";
    for (int i = 0; i < width; ++i) {
        if (i < filled) std::cout << "=";
        else std::cout << "-";
    }
    std::cout << "] " << static_cast<int>(percent) << "% " << label;
}

std::string UIRenderer::format_task_status(TaskStatus status) {
    switch (status) {
        case TaskStatus::PENDING:   return std::string(ansi::yellow) + "等待" + std::string(ansi::reset);
        case TaskStatus::RUNNING:   return std::string(ansi::cyan) + "运行" + std::string(ansi::reset);
        case TaskStatus::PAUSED:    return std::string(ansi::yellow) + "暂停" + std::string(ansi::reset);
        case TaskStatus::COMPLETED: return std::string(ansi::green) + "完成" + std::string(ansi::reset);
        case TaskStatus::FAILED:    return std::string(ansi::red) + "失败" + std::string(ansi::reset);
        case TaskStatus::CANCELLED: return std::string(ansi::reset) + "取消" + std::string(ansi::reset);
        default: return "未知";
    }
}

std::string UIRenderer::format_task_type(TaskType type) {
    switch (type) {
        case TaskType::CONVERT:  return std::string(ansi::magenta) + "[转换]" + std::string(ansi::reset);
        case TaskType::DOWNLOAD: return std::string(ansi::cyan) + "[下载]" + std::string(ansi::reset);
        case TaskType::EXTRACT:  return std::string(ansi::yellow) + "[提取]" + std::string(ansi::reset);
        case TaskType::CHAIN:    return std::string(ansi::green) + "[链]" + std::string(ansi::reset);
        default: return "[?]";
    }
}

void UIRenderer::add_menu_item(const MenuItem& item) {
    menu_items_.push_back(item);
}

void UIRenderer::set_menu_items(const std::vector<MenuItem>& items) {
    menu_items_ = items;
}

void UIRenderer::set_status(const std::string& status) {
    current_status_ = status;
}

void UIRenderer::show_message(const std::string& message, bool is_error) {
    message_ = message;
    message_is_error_ = is_error;
}

void UIRenderer::refresh() {
    render();
}

void UIRenderer::clear_screen() {
    std::cout << ansi::clear_screen << ansi::cursor_home;
}

std::string UIRenderer::prompt(const std::string& label) {
    std::cout << ansi::cyan << label << ": " << ansi::reset;
    std::string result;
    std::getline(std::cin, result);
    return result;
}

int UIRenderer::select(const std::string& label, const std::vector<std::string>& options) {
    std::cout << ansi::yellow << label << "\n" << ansi::reset;
    for (size_t i = 0; i < options.size(); ++i) {
        std::cout << "  " << (i + 1) << ". " << options[i] << "\n";
    }
    std::cout << ansi::cyan << "选择: " << ansi::reset;
    
    int choice;
    std::cin >> choice;
    return choice - 1;
}

void UIRenderer::handle_input() {
    std::string input;
    std::cout << ansi::cyan << "> " << ansi::reset;
    std::getline(std::cin, input);
    
    if (input.empty()) return;
    
    // 查找匹配的菜单项
    for (const auto& item : menu_items_) {
        if (input == item.key && item.enabled && item.action) {
            item.action();
            return;
        }
    }
    
    show_message("未知命令: " + input, true);
}

void UIRenderer::run_interactive() {
    running_ = true;
    
    while (running_) {
        render();
        handle_input();
    }
}

std::vector<MenuItem> create_main_menu() {
    return {
        {"1", "视频转换", "转换视频格式", nullptr, true},
        {"2", "音频提取", "从视频中提取音频", nullptr, true},
        {"3", "视频压缩", "压缩视频文件", nullptr, true},
        {"4", "视频裁剪", "裁剪视频片段", nullptr, true},
        {"5", "视频缩放", "调整视频分辨率", nullptr, true},
        {"6", "下载资源", "下载音视频资源", nullptr, true},
        {"7", "任务链", "执行批量操作", nullptr, true},
        {"p", "暂停全部", "暂停所有任务", nullptr, true},
        {"r", "恢复全部", "恢复所有任务", nullptr, true},
        {"c", "清空完成", "清除已完成任务", nullptr, true},
        {"h", "帮助", "显示帮助信息", nullptr, true},
        {"q", "退出", "退出程序", nullptr, true}
    };
}

} // namespace av

// ==============================================================================
// 主程序
// ==============================================================================

void print_banner() {
    print(MES::_inf, "");
    print(MES::_inf, "╔══════════════════════════════════════════════════════════════╗");
    print(MES::_inf, "║           音视频工具箱 v" AV_TOOLBOX_VERSION "                          ║");
    print(MES::_inf, "║           基于 my-lib 库构建                                  ║");
    print(MES::_inf, "╚══════════════════════════════════════════════════════════════╝");
    print(MES::_inf, "");
}

void check_dependencies() {
    print(MES::_inf, "【依赖检测】");
    
    // 检测 FFmpeg
    ffmpeg::FFmpegWrapper ffmpeg;
    if (ffmpeg.is_available()) {
        print(MES::_inf, "  FFmpeg: " + std::string(ansi::green) + "可用" + std::string(ansi::reset));
        print(MES::_log, "    版本: " + ffmpeg.get_version());
    } else {
        print(MES::_war, "  FFmpeg: " + std::string(ansi::red) + "不可用" + std::string(ansi::reset));
        print(MES::_war, "    请安装 FFmpeg 并添加到 PATH 环境变量");
    }
    
    // 检测 aria2
    if (aria2_rpc::aria2_client::is_aria2c_available()) {
        print(MES::_inf, "  aria2: " + std::string(ansi::green) + "可用" + std::string(ansi::reset));
    } else {
        print(MES::_war, "  aria2: " + std::string(ansi::red) + "不可用" + std::string(ansi::reset));
        print(MES::_war, "    请安装 aria2 并添加到 PATH 环境变量");
    }
    
    print(MES::_inf, "");
}

void print_help(const char* program_name) {
    print(MES::_inf, std::string("用法: ") + program_name + " [命令] [选项]");
    print(MES::_inf, "");
    print(MES::_inf, "命令:");
    print(MES::_inf, "  convert <输入> <输出>    转换视频格式");
    print(MES::_inf, "  extract <输入> <输出>    提取音频");
    print(MES::_inf, "  compress <输入> <输出>   压缩视频");
    print(MES::_inf, "  download <URL> [输出]    下载资源");
    print(MES::_inf, "  info <文件>              查看媒体信息");
    print(MES::_inf, "  interactive              进入交互模式");
    print(MES::_inf, "");
    print(MES::_inf, "选项:");
    print(MES::_inf, "  --help, -h               显示帮助信息");
    print(MES::_inf, "  --version, -v            显示版本信息");
    print(MES::_inf, "");
    print(MES::_inf, "示例:");
    print(MES::_inf, std::string("  ") + program_name + " convert input.mp4 output.avi");
    print(MES::_inf, std::string("  ") + program_name + " extract video.mp4 audio.mp3");
    print(MES::_inf, std::string("  ") + program_name + " download https://example.com/video.mp4");
    print(MES::_inf, "");
}

int run_interactive_mode() {
    av::UIRenderer ui;
    ui.init();
    
    auto menu = av::create_main_menu();
    
    // 设置菜单动作
    av::ConvertCommand convert_cmd;
    av::DownloadCommand download_cmd;
    
    menu[0].action = [&convert_cmd, &ui]() {
        std::string input = ui.prompt("输入文件路径");
        std::string output = ui.prompt("输出文件路径");
        if (!input.empty() && !output.empty()) {
            convert_cmd.convert_video(input, output);
            ui.show_message("已添加转换任务", false);
        }
    };
    
    menu[1].action = [&convert_cmd, &ui]() {
        std::string input = ui.prompt("输入视频路径");
        std::string output = ui.prompt("输出音频路径");
        if (!input.empty() && !output.empty()) {
            convert_cmd.extract_audio(input, output);
            ui.show_message("已添加音频提取任务", false);
        }
    };
    
    menu[2].action = [&convert_cmd, &ui]() {
        std::string input = ui.prompt("输入视频路径");
        std::string output = ui.prompt("输出视频路径");
        if (!input.empty() && !output.empty()) {
            convert_cmd.compress_video(input, output);
            ui.show_message("已添加压缩任务", false);
        }
    };
    
    menu[5].action = [&download_cmd, &ui]() {
        std::string url = ui.prompt("下载链接");
        std::string dir = ui.prompt("保存目录 (留空使用默认)");
        if (!url.empty()) {
            download_cmd.download(url, dir);
            ui.show_message("已添加下载任务", false);
        }
    };
    
    menu[8].action = []() {
        av::TaskManager::instance().clear_completed();
    };
    
    menu[10].action = [&ui]() {
        ui.render();
        print(MES::_inf, "");
        print(MES::_inf, "【帮助信息】");
        print(MES::_inf, "本工具提供音视频格式转换和下载功能。");
        print(MES::_inf, "");
        print(MES::_inf, "支持的格式:");
        print(MES::_inf, "  视频: MP4, AVI, MKV, MOV, WebM 等");
        print(MES::_inf, "  音频: MP3, AAC, FLAC, WAV, OGG 等");
        print(MES::_inf, "");
        print(MES::_inf, "按任意键继续...");
        std::cin.get();
    };
    
    menu[11].action = [&ui]() {
        print(MES::_inf, "正在退出...");
        av::TaskManager::instance().shutdown();
    };
    
    ui.set_menu_items(menu);
    ui.run_interactive();
    
    return 0;
}

int main(int argc, char* argv[]) {
    // 初始化
    av::ConfigManager::instance().init();
    av::TaskManager::instance().init();
    
    print_banner();
    check_dependencies();
    
    // 解析命令行参数
    if (argc < 2) {
        return run_interactive_mode();
    }
    
    std::string command = argv[1];
    
    // 帮助和版本
    if (command == "--help" || command == "-h") {
        print_help(argv[0]);
        return 0;
    }
    
    if (command == "--version" || command == "-v") {
        print(MES::_inf, "音视频工具箱 v" AV_TOOLBOX_VERSION);
        return 0;
    }
    
    // 命令处理
    av::ConvertCommand convert_cmd;
    av::DownloadCommand download_cmd;
    
    if (command == "convert" && argc >= 4) {
        std::string input = argv[2];
        std::string output = argv[3];
        
        print(MES::_inf, "转换: " + input + " -> " + output);
        
        ffmpeg::FFmpegWrapper ffmpeg;
        ffmpeg.set_progress_callback([](const ffmpeg::ProgressInfo& info) {
            print(MES::_log, "进度: " + std::to_string(static_cast<int>(info.progress_percent)) + "%");
        });
        
        auto result = ffmpeg.convert_video(input, output);
        
        if (result.success) {
            print(MES::_inf, std::string(ansi::green) + "转换成功" + std::string(ansi::reset));
        } else {
            print(MES::_err, "转换失败: " + result.error_message);
            return 1;
        }
    }
    else if (command == "extract" && argc >= 4) {
        std::string input = argv[2];
        std::string output = argv[3];
        
        print(MES::_inf, "提取音频: " + input + " -> " + output);
        
        ffmpeg::FFmpegWrapper ffmpeg;
        auto result = ffmpeg.extract_audio(input, output);
        
        if (result.success) {
            print(MES::_inf, std::string(ansi::green) + "提取成功" + std::string(ansi::reset));
        } else {
            print(MES::_err, "提取失败: " + result.error_message);
            return 1;
        }
    }
    else if (command == "compress" && argc >= 4) {
        std::string input = argv[2];
        std::string output = argv[3];
        int crf = (argc >= 5) ? std::stoi(argv[4]) : 28;
        
        print(MES::_inf, "压缩: " + input + " -> " + output + " (CRF: " + std::to_string(crf) + ")");
        
        ffmpeg::FFmpegWrapper ffmpeg;
        auto result = ffmpeg.compress_video(input, output, crf);
        
        if (result.success) {
            print(MES::_inf, std::string(ansi::green) + "压缩成功" + std::string(ansi::reset));
        } else {
            print(MES::_err, "压缩失败: " + result.error_message);
            return 1;
        }
    }
    else if (command == "download" && argc >= 3) {
        std::string url = argv[2];
        std::string output_dir = (argc >= 4) ? argv[3] : av::ConfigManager::instance().get_output_dir();
        
        print(MES::_inf, "下载: " + url);
        print(MES::_inf, "保存到: " + output_dir);
        
        try {
            aria2_rpc::aria2_client client;
            std::string gid = client.add_uri({url}, {{"dir", output_dir}});
            
            print(MES::_inf, "任务 ID: " + gid);
            
            // 等待下载完成
            while (true) {
                auto status = client.tell_status(gid);
                double percent = (status.total_length > 0) 
                    ? static_cast<double>(status.completed_length) / status.total_length * 100 
                    : 0;
                
                print(MES::_log, "进度: " + std::to_string(static_cast<int>(percent)) + "%");
                
                if (status.status == "complete") {
                    print(MES::_inf, std::string(ansi::green) + "下载完成" + std::string(ansi::reset));
                    break;
                } else if (status.status == "error") {
                    print(MES::_err, "下载失败: " + status.error_message);
                    return 1;
                }
                
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        } catch (const std::exception& e) {
            print(MES::_err, std::string("下载失败: ") + e.what());
            return 1;
        }
    }
    else if (command == "info" && argc >= 3) {
        std::string file = argv[2];
        
        ffmpeg::FFmpegWrapper ffmpeg;
        auto info = ffmpeg.get_media_info(file);
        
        if (info) {
            print(MES::_inf, "【媒体信息】");
            print(MES::_inf, "  文件: " + info->filename);
            print(MES::_inf, "  格式: " + info->format);
            print(MES::_inf, "  时长: " + std::to_string(info->duration) + " 秒");
            
            if (info->has_video) {
                print(MES::_inf, "  视频:");
                print(MES::_inf, "    编码: " + info->video_codec);
                print(MES::_inf, "    分辨率: " + std::to_string(info->video_width) + "x" + std::to_string(info->video_height));
                print(MES::_inf, "    帧率: " + std::to_string(info->video_fps));
            }
            
            if (info->has_audio) {
                print(MES::_inf, "  音频:");
                print(MES::_inf, "    编码: " + info->audio_codec);
                print(MES::_inf, "    采样率: " + std::to_string(info->audio_sample_rate));
                print(MES::_inf, "    声道: " + std::to_string(info->audio_channels));
            }
        } else {
            print(MES::_err, "无法获取媒体信息");
            return 1;
        }
    }
    else if (command == "interactive") {
        return run_interactive_mode();
    }
    else {
        print(MES::_err, "未知命令: " + command);
        print_help(argv[0]);
        return 1;
    }
    
    // 清理
    av::TaskManager::instance().shutdown();
    
    return 0;
}
