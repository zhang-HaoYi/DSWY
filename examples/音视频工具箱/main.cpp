/**
 * @file main.cpp
 * @brief 音视频工具箱 - 主程序入口
 * 
 * 功能：
 * - 音视频格式转换
 * - 音视频资源下载
 * - 任务链支持
 * - 基于 Window UI 库的图形界面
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
#include "main_window.h"

#include "../include/message/print.hpp"
#include "../include/message/progress_bar.hpp"
#include "../include/communication/ffmpeg/ffmpeg_wrapper.hpp"
#include "../include/communication/aria2/aria2_rpc.hpp"
#include "../include/UI/Window/core/ui_core.h"
#include "../include/UI/Window/backend/sdl2/sdl2_backend.h"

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
    
    auto& pool = thread::get_pool();
    pool.submit([this]() {
        ffmpeg::FFmpegWrapper ffmpeg;
        
        ffmpeg.set_progress_callback([this](const ffmpeg::ProgressInfo& info) {
            TaskProgress progress;
            progress.percent = info.progress_percent;
            progress.current = static_cast<uint64_t>(info.current_time * 1000);
            progress.total = static_cast<uint64_t>(info.total_time * 1000);
            progress.speed = info.speed;
            progress.status_text = "处理中...";
            update_progress(progress);
        });
        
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
    base_dir_ = std::filesystem::current_path().string();
}

bool ConfigManager::init(const std::string& config_path) {
    config_path_ = config_path.empty() ? get_default_config_path() : config_path;
    
    if (std::filesystem::exists(config_path_)) {
        try {
            auto& cfg = config::get_config();
            if (cfg.load(config_path_)) {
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
// 主窗口实现
// ==============================================================================

TaskItemControl::TaskItemControl(std::shared_ptr<Task> task)
    : task_(task) {
    bounds_ = ui::rect(0, 0, 300, 60);
}

void TaskItemControl::render(ui::ui_renderer* renderer) {
    if (!visible_ || !renderer || !task_) return;
    
    // 背景
    renderer->draw_rect(bounds_, bg_color_);
    
    // 进度条背景
    ui::rect progress_bg(bounds_.x + 10, bounds_.y + 35, bounds_.width - 20, 8);
    renderer->draw_rect(progress_bg, ui::color::from_hex(0x1E1E1E));
    
    // 进度条
    auto progress = task_->get_progress();
    int progress_width = static_cast<int>((bounds_.width - 20) * progress.percent / 100.0);
    ui::rect progress_fill(bounds_.x + 10, bounds_.y + 35, progress_width, 8);
    renderer->draw_rect(progress_fill, progress_color_);
    
    // 任务名称
    ui::point text_pos(bounds_.x + 10, bounds_.y + 8);
    renderer->draw_text(task_->get_name(), text_pos, nullptr, ui::color::white());
    
    // 状态文本
    std::string status_text;
    switch (task_->get_status()) {
        case TaskStatus::PENDING: status_text = "等待中"; break;
        case TaskStatus::RUNNING: status_text = std::to_string(static_cast<int>(progress.percent)) + "%"; break;
        case TaskStatus::PAUSED: status_text = "已暂停"; break;
        case TaskStatus::COMPLETED: status_text = "已完成"; break;
        case TaskStatus::FAILED: status_text = "失败"; break;
        case TaskStatus::CANCELLED: status_text = "已取消"; break;
    }
    ui::point status_pos(bounds_.x + bounds_.width - 60, bounds_.y + 8);
    renderer->draw_text(status_text, status_pos, nullptr, ui::color::from_hex(0x888888));
}

void TaskItemControl::update_from_task() {
    // 可以在这里更新控件状态
}

MainWindow::MainWindow() = default;

MainWindow::~MainWindow() {
    shutdown();
}

bool MainWindow::initialize() {
    // 创建 SDL2 后端上下文
    context_ = ui::create_sdl2_context();
    if (!context_) {
        print(MES::_err, "<MainWindow> 无法创建 UI 上下文");
        return false;
    }
    
    // 配置窗口
    ui::ui_config config;
    config.title = "音视频工具箱 v" AV_TOOLBOX_VERSION;
    config.width = WINDOW_WIDTH;
    config.height = WINDOW_HEIGHT;
    config.vsync = true;
    config.clear_color = ui::color::from_hex(0x1E1E1E);
    
    if (!context_->initialize(config)) {
        print(MES::_err, "<MainWindow> UI 初始化失败");
        return false;
    }
    
    renderer_ = context_->get_renderer();
    
    // 创建 UI 组件
    create_layout();
    setup_event_handlers();
    
    running_ = true;
    print(MES::_inf, "<MainWindow> 窗口初始化成功");
    return true;
}

void MainWindow::create_layout() {
    // 主面板
    main_panel_ = std::make_unique<ui::control::panel>();
    main_panel_->set_bounds(ui::rect(0, 0, WINDOW_WIDTH, WINDOW_HEIGHT));
    
    // 工具栏
    toolbar_ = std::make_unique<ui::control::toolbar>();
    toolbar_->set_bounds(ui::rect(0, 0, WINDOW_WIDTH, TOOLBAR_HEIGHT));
    
    // 左侧面板（任务入口）
    left_panel_ = std::make_unique<ui::control::panel>();
    left_panel_->set_bounds(ui::rect(0, TOOLBAR_HEIGHT, LEFT_PANEL_WIDTH, WINDOW_HEIGHT - TOOLBAR_HEIGHT - STATUS_BAR_HEIGHT));
    
    // 右侧面板（任务列表）
    right_panel_ = std::make_unique<ui::control::panel>();
    right_panel_->set_bounds(ui::rect(LEFT_PANEL_WIDTH, TOOLBAR_HEIGHT, WINDOW_WIDTH - LEFT_PANEL_WIDTH, WINDOW_HEIGHT - TOOLBAR_HEIGHT - STATUS_BAR_HEIGHT));
    
    // 状态栏
    status_bar_ = std::make_unique<ui::control::panel>();
    status_bar_->set_bounds(ui::rect(0, WINDOW_HEIGHT - STATUS_BAR_HEIGHT, WINDOW_WIDTH, STATUS_BAR_HEIGHT));
    
    // 标题标签
    lbl_title_ = std::make_unique<ui::control::label>();
    lbl_title_->set_text("音视频工具箱");
    lbl_title_->set_position(10, 8);
    
    // 状态标签
    lbl_status_ = std::make_unique<ui::control::label>();
    lbl_status_->set_text("就绪");
    lbl_status_->set_position(10, WINDOW_HEIGHT - STATUS_BAR_HEIGHT + 8);
    
    // 创建按钮
    int btn_y = TOOLBAR_HEIGHT + 20;
    int btn_height = 40;
    int btn_spacing = 50;
    
    btn_convert_ = std::make_unique<ui::control::button>();
    btn_convert_->set_bounds(ui::rect(20, btn_y, LEFT_PANEL_WIDTH - 40, btn_height));
    btn_convert_->set_text("视频转换");
    btn_convert_->set_colors(
        ui::color::from_hex(0x2196F3),
        ui::color::from_hex(0x1976D2),
        ui::color::from_hex(0x0D47A1)
    );
    btn_y += btn_spacing;
    
    btn_extract_ = std::make_unique<ui::control::button>();
    btn_extract_->set_bounds(ui::rect(20, btn_y, LEFT_PANEL_WIDTH - 40, btn_height));
    btn_extract_->set_text("音频提取");
    btn_extract_->set_colors(
        ui::color::from_hex(0x4CAF50),
        ui::color::from_hex(0x388E3C),
        ui::color::from_hex(0x1B5E20)
    );
    btn_y += btn_spacing;
    
    btn_compress_ = std::make_unique<ui::control::button>();
    btn_compress_->set_bounds(ui::rect(20, btn_y, LEFT_PANEL_WIDTH - 40, btn_height));
    btn_compress_->set_text("视频压缩");
    btn_compress_->set_colors(
        ui::color::from_hex(0xFF9800),
        ui::color::from_hex(0xF57C00),
        ui::color::from_hex(0xE65100)
    );
    btn_y += btn_spacing;
    
    btn_download_ = std::make_unique<ui::control::button>();
    btn_download_->set_bounds(ui::rect(20, btn_y, LEFT_PANEL_WIDTH - 40, btn_height));
    btn_download_->set_text("下载资源");
    btn_download_->set_colors(
        ui::color::from_hex(0x9C27B0),
        ui::color::from_hex(0x7B1FA2),
        ui::color::from_hex(0x4A148C)
    );
    btn_y += btn_spacing + 20;
    
    btn_pause_all_ = std::make_unique<ui::control::button>();
    btn_pause_all_->set_bounds(ui::rect(20, btn_y, LEFT_PANEL_WIDTH - 40, btn_height));
    btn_pause_all_->set_text("暂停全部");
    btn_pause_all_->set_colors(
        ui::color::from_hex(0x607D8B),
        ui::color::from_hex(0x546E7A),
        ui::color::from_hex(0x37474F)
    );
    btn_y += btn_spacing;
    
    btn_resume_all_ = std::make_unique<ui::control::button>();
    btn_resume_all_->set_bounds(ui::rect(20, btn_y, LEFT_PANEL_WIDTH - 40, btn_height));
    btn_resume_all_->set_text("恢复全部");
    btn_resume_all_->set_colors(
        ui::color::from_hex(0x607D8B),
        ui::color::from_hex(0x546E7A),
        ui::color::from_hex(0x37474F)
    );
    btn_y += btn_spacing;
    
    btn_clear_ = std::make_unique<ui::control::button>();
    btn_clear_->set_bounds(ui::rect(20, btn_y, LEFT_PANEL_WIDTH - 40, btn_height));
    btn_clear_->set_text("清空已完成");
    btn_clear_->set_colors(
        ui::color::from_hex(0xF44336),
        ui::color::from_hex(0xD32F2F),
        ui::color::from_hex(0xB71C1C)
    );
    
    // 设置按钮回调
    btn_convert_->on_click([this]() { on_convert_click(); });
    btn_extract_->on_click([this]() { on_extract_click(); });
    btn_compress_->on_click([this]() { on_compress_click(); });
    btn_download_->on_click([this]() { on_download_click(); });
    btn_pause_all_->on_click([this]() { on_pause_all_click(); });
    btn_resume_all_->on_click([this]() { on_resume_all_click(); });
    btn_clear_->on_click([this]() { on_clear_completed_click(); });
}

void MainWindow::setup_event_handlers() {
    // 鼠标事件
    context_->add_event_listener(ui::ui_event_type::mouse_button_down,
        [this](const ui::ui_event& e) {
            auto* m = e.mouse();
            if (!m) return false;
            
            // 分发到按钮
            if (btn_convert_ && btn_convert_->hit_test(m->x, m->y)) {
                ui::ui_event btn_e = e;
                btn_convert_->on_mouse_down(btn_e);
                return true;
            }
            if (btn_extract_ && btn_extract_->hit_test(m->x, m->y)) {
                ui::ui_event btn_e = e;
                btn_extract_->on_mouse_down(btn_e);
                return true;
            }
            if (btn_compress_ && btn_compress_->hit_test(m->x, m->y)) {
                ui::ui_event btn_e = e;
                btn_compress_->on_mouse_down(btn_e);
                return true;
            }
            if (btn_download_ && btn_download_->hit_test(m->x, m->y)) {
                ui::ui_event btn_e = e;
                btn_download_->on_mouse_down(btn_e);
                return true;
            }
            if (btn_pause_all_ && btn_pause_all_->hit_test(m->x, m->y)) {
                ui::ui_event btn_e = e;
                btn_pause_all_->on_mouse_down(btn_e);
                return true;
            }
            if (btn_resume_all_ && btn_resume_all_->hit_test(m->x, m->y)) {
                ui::ui_event btn_e = e;
                btn_resume_all_->on_mouse_down(btn_e);
                return true;
            }
            if (btn_clear_ && btn_clear_->hit_test(m->x, m->y)) {
                ui::ui_event btn_e = e;
                btn_clear_->on_mouse_down(btn_e);
                return true;
            }
            return false;
        });
    
    context_->add_event_listener(ui::ui_event_type::mouse_button_up,
        [this](const ui::ui_event& e) {
            auto* m = e.mouse();
            if (!m) return false;
            
            if (btn_convert_) { ui::ui_event btn_e = e; btn_convert_->on_mouse_up(btn_e); }
            if (btn_extract_) { ui::ui_event btn_e = e; btn_extract_->on_mouse_up(btn_e); }
            if (btn_compress_) { ui::ui_event btn_e = e; btn_compress_->on_mouse_up(btn_e); }
            if (btn_download_) { ui::ui_event btn_e = e; btn_download_->on_mouse_up(btn_e); }
            if (btn_pause_all_) { ui::ui_event btn_e = e; btn_pause_all_->on_mouse_up(btn_e); }
            if (btn_resume_all_) { ui::ui_event btn_e = e; btn_resume_all_->on_mouse_up(btn_e); }
            if (btn_clear_) { ui::ui_event btn_e = e; btn_clear_->on_mouse_up(btn_e); }
            return false;
        });
}

void MainWindow::on_convert_click() {
    print(MES::_inf, "点击：视频转换");
    // TODO: 打开文件选择对话框
}

void MainWindow::on_extract_click() {
    print(MES::_inf, "点击：音频提取");
}

void MainWindow::on_compress_click() {
    print(MES::_inf, "点击：视频压缩");
}

void MainWindow::on_download_click() {
    print(MES::_inf, "点击：下载资源");
}

void MainWindow::on_pause_all_click() {
    TaskManager::instance().pause_all();
    update_status("已暂停所有任务");
}

void MainWindow::on_resume_all_click() {
    TaskManager::instance().resume_all();
    update_status("已恢复所有任务");
}

void MainWindow::on_clear_completed_click() {
    TaskManager::instance().clear_completed();
    refresh_task_list();
    update_status("已清空完成任务");
}

void MainWindow::refresh_task_list() {
    auto tasks = TaskManager::instance().get_all_tasks();
    task_items_.clear();
    
    int y = TOOLBAR_HEIGHT + 10;
    for (const auto& task : tasks) {
        auto item = std::make_unique<TaskItemControl>(task);
        item->set_position(LEFT_PANEL_WIDTH + 10, y);
        task_items_.push_back(std::move(item));
        y += 70;
    }
}

void MainWindow::update_status(const std::string& status) {
    current_status_ = status;
    if (lbl_status_) {
        lbl_status_->set_text(status);
    }
}

void MainWindow::show_message(const std::string& message, bool is_error) {
    message_ = message;
    message_is_error_ = is_error;
}

void MainWindow::render() {
    if (!renderer_) return;
    
    // 渲染面板背景
    if (left_panel_) {
        renderer_->draw_rect(left_panel_->get_bounds(), ui::color::from_hex(0x252526));
    }
    if (right_panel_) {
        renderer_->draw_rect(right_panel_->get_bounds(), ui::color::from_hex(0x1E1E1E));
    }
    if (status_bar_) {
        renderer_->draw_rect(status_bar_->get_bounds(), ui::color::from_hex(0x007ACC));
    }
    
    // 渲染标题
    if (lbl_title_) {
        lbl_title_->render(renderer_);
    }
    
    // 渲染状态
    if (lbl_status_) {
        lbl_status_->render(renderer_);
    }
    
    // 渲染按钮
    if (btn_convert_) btn_convert_->render(renderer_);
    if (btn_extract_) btn_extract_->render(renderer_);
    if (btn_compress_) btn_compress_->render(renderer_);
    if (btn_download_) btn_download_->render(renderer_);
    if (btn_pause_all_) btn_pause_all_->render(renderer_);
    if (btn_resume_all_) btn_resume_all_->render(renderer_);
    if (btn_clear_) btn_clear_->render(renderer_);
    
    // 渲染任务列表
    for (const auto& item : task_items_) {
        item->render(renderer_);
    }
    
    // 渲染右侧标题
    ui::point list_title_pos(LEFT_PANEL_WIDTH + 10, TOOLBAR_HEIGHT + 10);
    renderer_->draw_text("任务列表 (" + std::to_string(TaskManager::instance().total_count()) + ")", 
                         list_title_pos, nullptr, ui::color::white());
}

void MainWindow::run() {
    while (running_ && !context_->should_close()) {
        context_->process_events();
        context_->begin_frame();
        
        // 更新任务列表
        static int frame_count = 0;
        if (++frame_count % 30 == 0) {  // 每 30 帧刷新一次
            refresh_task_list();
        }
        
        render();
        
        context_->end_frame();
        context_->present();
    }
}

void MainWindow::shutdown() {
    if (context_) {
        context_->shutdown();
        context_.reset();
    }
    running_ = false;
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
    
    ffmpeg::FFmpegWrapper ffmpeg;
    if (ffmpeg.is_available()) {
        print(MES::_inf, "  FFmpeg: " + std::string(ansi::green) + "可用" + std::string(ansi::reset));
        print(MES::_log, "    版本: " + ffmpeg.get_version());
    } else {
        print(MES::_war, "  FFmpeg: " + std::string(ansi::red) + "不可用" + std::string(ansi::reset));
        print(MES::_war, "    请安装 FFmpeg 并添加到 PATH 环境变量");
    }
    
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
    print(MES::_inf, "  gui                       启动图形界面（默认）");
    print(MES::_inf, "  convert <输入> <输出>    转换视频格式");
    print(MES::_inf, "  extract <输入> <输出>    提取音频");
    print(MES::_inf, "  compress <输入> <输出>   压缩视频");
    print(MES::_inf, "  download <URL> [输出]    下载资源");
    print(MES::_inf, "  info <文件>              查看媒体信息");
    print(MES::_inf, "");
    print(MES::_inf, "选项:");
    print(MES::_inf, "  --help, -h               显示帮助信息");
    print(MES::_inf, "  --version, -v            显示版本信息");
    print(MES::_inf, "");
}

int main(int argc, char* argv[]) {
    // 初始化
    av::ConfigManager::instance().init();
    av::TaskManager::instance().init();
    
    print_banner();
    check_dependencies();
    
    // 解析命令行参数
    if (argc >= 2) {
        std::string command = argv[1];
        
        if (command == "--help" || command == "-h") {
            print_help(argv[0]);
            return 0;
        }
        
        if (command == "--version" || command == "-v") {
            print(MES::_inf, "音视频工具箱 v" AV_TOOLBOX_VERSION);
            return 0;
        }
        
        // 命令行模式
        av::ConvertCommand convert_cmd;
        
        if (command == "convert" && argc >= 4) {
            std::string input = argv[2];
            std::string output = argv[3];
            
            print(MES::_inf, "转换: " + input + " -> " + output);
            
            ffmpeg::FFmpegWrapper ffmpeg;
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
        else if (command == "download" && argc >= 3) {
            std::string url = argv[2];
            std::string output_dir = (argc >= 4) ? argv[3] : av::ConfigManager::instance().get_output_dir();
            
            print(MES::_inf, "下载: " + url);
            print(MES::_inf, "保存到: " + output_dir);
            
            try {
                aria2_rpc::aria2_client client;
                std::string gid = client.add_uri({url}, {{"dir", output_dir}});
                
                print(MES::_inf, "任务 ID: " + gid);
                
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
                }
                
                if (info->has_audio) {
                    print(MES::_inf, "  音频:");
                    print(MES::_inf, "    编码: " + info->audio_codec);
                }
            } else {
                print(MES::_err, "无法获取媒体信息");
                return 1;
            }
        }
        else if (command != "gui") {
            print(MES::_err, "未知命令: " + command);
            print_help(argv[0]);
            return 1;
        }
        
        if (command != "gui") {
            av::TaskManager::instance().shutdown();
            return 0;
        }
    }
    
    // 启动图形界面
    print(MES::_inf, "启动图形界面...");
    
    av::MainWindow window;
    if (window.initialize()) {
        window.run();
    }
    
    av::TaskManager::instance().shutdown();
    return 0;
}
