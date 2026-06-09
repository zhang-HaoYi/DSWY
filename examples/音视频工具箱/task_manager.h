/**
 * @file task_manager.h
 * @brief 任务管理器 - 管理所有下载和转换任务
 * 
 * 功能：
 * - 任务创建、暂停、恢复、删除
 * - 任务状态跟踪
 * - 多任务并发执行
 */

#pragma once

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <functional>
#include <mutex>
#include <atomic>
#include <chrono>

#include "../../include/id/uid.hpp"
#include "../../include/thread/pool.hpp"
#include "../../include/message/print.hpp"

namespace av {

/**
 * @brief 任务类型
 */
enum class TaskType {
    CONVERT,    ///< 格式转换
    DOWNLOAD,   ///< 下载
    EXTRACT,    ///< 音频提取
    CHAIN       ///< 任务链
};

/**
 * @brief 任务状态
 */
enum class TaskStatus {
    PENDING,    ///< 等待中
    RUNNING,    ///< 运行中
    PAUSED,     ///< 已暂停
    COMPLETED,  ///< 已完成
    FAILED,     ///< 失败
    CANCELLED   ///< 已取消
};

/**
 * @brief 任务进度信息
 */
struct TaskProgress {
    double percent = 0.0;           ///< 进度百分比 (0-100)
    uint64_t current = 0;           ///< 当前处理量
    uint64_t total = 0;             ///< 总量
    double speed = 0.0;             ///< 处理速度
    std::string status_text;        ///< 状态文本
    std::chrono::system_clock::time_point start_time;  ///< 开始时间
    std::chrono::system_clock::time_point end_time;    ///< 结束时间
};

/**
 * @brief 任务基类
 */
class Task {
public:
    Task(TaskType type, const std::string& name);
    virtual ~Task() = default;

    // 禁止拷贝
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;

    // 获取任务信息
    uid::UID get_uid() const { return uid_; }
    TaskType get_type() const { return type_; }
    TaskStatus get_status() const { return status_; }
    std::string get_name() const { return name_; }
    TaskProgress get_progress() const;

    // 任务控制
    virtual void start() = 0;
    virtual void pause();
    virtual void resume();
    virtual void cancel();

    // 设置回调
    using ProgressCallback = std::function<void(const TaskProgress&)>;
    using CompletionCallback = std::function<void(bool success, const std::string& message)>;
    
    void set_progress_callback(ProgressCallback cb) { progress_cb_ = std::move(cb); }
    void set_completion_callback(CompletionCallback cb) { completion_cb_ = std::move(cb); }

protected:
    void update_progress(const TaskProgress& progress);
    void set_status(TaskStatus status);
    void notify_completion(bool success, const std::string& message);

    uid::UID uid_;
    TaskType type_;
    std::string name_;
    std::atomic<TaskStatus> status_{TaskStatus::PENDING};
    TaskProgress progress_;
    mutable std::mutex mutex_;

    ProgressCallback progress_cb_;
    CompletionCallback completion_cb_;
};

/**
 * @brief 转换任务
 */
class ConvertTask : public Task {
public:
    ConvertTask(
        const std::string& input_path,
        const std::string& output_path,
        const std::vector<std::string>& options = {}
    );

    void start() override;

    std::string get_input_path() const { return input_path_; }
    std::string get_output_path() const { return output_path_; }

private:
    std::string input_path_;
    std::string output_path_;
    std::vector<std::string> options_;
};

/**
 * @brief 下载任务
 */
class DownloadTask : public Task {
public:
    DownloadTask(
        const std::string& url,
        const std::string& output_dir,
        const std::string& filename = ""
    );

    void start() override;
    void pause() override;
    void resume() override;

    std::string get_url() const { return url_; }
    std::string get_gid() const { return gid_; }

private:
    std::string url_;
    std::string output_dir_;
    std::string filename_;
    std::string gid_;  // aria2 任务 GID
};

/**
 * @brief 任务管理器
 */
class TaskManager {
public:
    static TaskManager& instance();

    // 禁止拷贝
    TaskManager(const TaskManager&) = delete;
    TaskManager& operator=(const TaskManager&) = delete;

    // 初始化
    void init(size_t thread_count = 4);

    // 任务管理
    uid::UID add_task(std::shared_ptr<Task> task);
    void remove_task(const uid::UID& uid);
    void pause_task(const uid::UID& uid);
    void resume_task(const uid::UID& uid);
    void cancel_task(const uid::UID& uid);

    // 任务查询
    std::shared_ptr<Task> get_task(const uid::UID& uid) const;
    std::vector<std::shared_ptr<Task>> get_all_tasks() const;
    std::vector<std::shared_ptr<Task>> get_tasks_by_status(TaskStatus status) const;
    std::vector<std::shared_ptr<Task>> get_tasks_by_type(TaskType type) const;

    // 批量操作
    void pause_all();
    void resume_all();
    void cancel_all();
    void clear_completed();

    // 统计
    size_t total_count() const;
    size_t running_count() const;
    size_t pending_count() const;
    size_t completed_count() const;

    // 关闭
    void shutdown();

private:
    TaskManager();
    ~TaskManager();

    std::map<std::string, std::shared_ptr<Task>> tasks_;
    mutable std::mutex mutex_;
    bool initialized_ = false;
};

} // namespace av
