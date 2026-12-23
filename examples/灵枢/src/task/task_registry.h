/**
 * @file task_registry.h
 * @brief 后端任务登记表（T2）：shared_ptr + mutex 的进程内任务、同指令去重、只读快照
 *
 * 职责：
 *   1. submit(cmd, args, runner) 以 cmd + 归一化 args 为键去重，命中 queued/running
 *      或保留期内的同任务返回原 task_id，不新建、不重复执行（C4）；
 *   2. task_views() 只读序列化当前任务，绝不在读路径 erase（C3）；
 *   3. 完成态滚动保留 30 分钟或最近 N 个，清理只在投递新任务或 shutdown 时做；
 *   4. shutdown() 置取消位并 join 在途任务线程，收口后任务字段不再被写。
 *
 * 进度字段：download 统一承载 llama clone/pull 与模型下载（C6），build 单独承载
 * llama cmake/ninja 编译进度。进度回调类型供 T4 挂模型下载进度。
 * 约束：本头不含 parser/json 头（C10），JSON 序列化在 task_registry.cpp 完成。
 */
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lingshu {
namespace task {

/// 任务状态
enum class JobState {
    queued,
    running,
    succeeded,
    failed,
    canceled
};

/// 下载进度：llama clone/pull 与模型下载共用同一字段（C6）
struct DownloadProgress {
    std::string phase;              ///< clone|pull|resolve|fetch|verify
    std::string source;             ///< 源（仓库 id / URL）
    long long files_total = -1;     ///< 文件总数，未知 -1
    long long files_done = -1;      ///< 已完成文件数，未知 -1
    long long bytes_received = -1;  ///< 已收字节，未知 -1
    long long bytes_total = -1;     ///< 总字节，未知 -1
    long long percent = -1;         ///< 百分比 0-100，未知 -1
    std::string current_file;       ///< 当前文件
    long long redirects = 0;        ///< 重定向次数
    bool hash_verified = false;     ///< 哈希是否复核
};

/// 编译进度：llama cmake/ninja 单独字段（C6）
struct BuildProgress {
    std::string phase;              ///< configure|build|done
    long long step = -1;            ///< 当前步骤 [n/m] 的 n
    long long step_total = -1;      ///< 总步骤 [n/m] 的 m
    long long percent = -1;         ///< 百分比，未知 -1
    std::string last_line;          ///< 最近一行输出
    std::string gpu_stack;          ///< none|cuda|rocm
    long long idle_ms = 0;          ///< 距上次输出的空闲毫秒
};

/// 一条进度更新：download 与 build 二选一或同时携带
struct TaskProgress {
    bool has_download = false;
    DownloadProgress download;
    bool has_build = false;
    BuildProgress build;
};

using DownloadProgressFn = std::function<void(const DownloadProgress&)>;
using BuildProgressFn = std::function<void(const BuildProgress&)>;
using TaskProgressFn = std::function<void(const TaskProgress&)>;

/// 一条任务；字段由任务线程写，GET 快照只读，全程持本对象 mutex
struct TaskJob {
    std::string task_id;
    std::string kind;
    std::string target;
    JobState state = JobState::queued;
    std::string created_at;
    std::string updated_at;
    std::string error;
    DownloadProgress download;
    BuildProgress build;
    std::string result;
    mutable std::mutex mutex;

    std::string dedupe_key;  ///< 内部去重键，不进 JSON
    std::chrono::steady_clock::time_point updated_steady{};  ///< 内部保留期计时

    void mark_running();
    void mark_succeeded(const std::string& result_json);
    void mark_failed(const std::string& reason);
    void mark_canceled();
    void set_download(const DownloadProgress& p);
    void set_build(const BuildProgress& p);
};

using TaskJobPtr = std::shared_ptr<TaskJob>;

/// 任务执行体：由调用方投递，接收 job 与取消位；内部写 result/error 并置终态
using TaskRunner = std::function<void(const TaskJobPtr&, const std::atomic<bool>&)>;

struct SubmitResult {
    std::string task_id;
    TaskJobPtr job;
    bool created = false;  ///< true 本次新建；false 命中去重（runner 未执行）
};

/// 任务视图（只读快照，无 mutex）
struct TaskJobView {
    std::string task_id;
    std::string kind;
    std::string target;
    JobState state = JobState::queued;
    std::string created_at;
    std::string updated_at;
    std::string error;
    DownloadProgress download;
    BuildProgress build;
    std::string result;
};

/// 运行模型视图（由 V1Runtime::loaded_ 现算，不缓存、不合并 ModelCache）
struct LiveModelView {
    std::string model;
    std::string state = "running";
    int port = 0;
    int pid = 0;
    std::string run_token;
    std::string last_access_at;
    double idle_seconds = -1;
};

/// 一次 GET /api/task 的完整只读快照
struct TaskSnapshot {
    std::string generated_at;
    std::vector<LiveModelView> running_models;
    std::vector<TaskJobView> tasks;
};

/// 任务登记表（单实例，线程安全）
class TaskRegistry {
public:
    explicit TaskRegistry(std::size_t keep_recent = 64,
                          std::chrono::minutes keep_finished = std::chrono::minutes(30));
    ~TaskRegistry();

    TaskRegistry(const TaskRegistry&) = delete;
    TaskRegistry& operator=(const TaskRegistry&) = delete;

    /// 同指令去重投递；去重键 = cmd + 归一化 args
    SubmitResult submit(const std::string& cmd, const std::vector<std::string>& args,
                        TaskRunner runner);

    /// 只读任务快照（不含 running_models；读路径绝不 erase）
    std::vector<TaskJobView> task_views() const;

    /// 取消位：shutdown 后置 true，任务线程据此收线
    bool canceled() const { return cancel_.load(); }

    /// 置取消位并 join 在途线程；清理完成态
    void shutdown();

private:
    void prune_locked();

    std::size_t keep_recent_;
    std::chrono::minutes keep_finished_;
    std::atomic<bool> cancel_{false};
    std::atomic<unsigned long long> next_seq_{0};
    mutable std::mutex mutex_;
    std::vector<TaskJobPtr> jobs_;
    std::vector<std::thread> threads_;
};

/// 纯函数：归一化去重键（cmd + 归一化 args，逐参数去首尾空白）
std::string normalize_task_key(const std::string& cmd,
                               const std::vector<std::string>& args);

/// 纯函数：把一行 cmake/ninja 输出解析成 build 进度；命中 [n/m] 返回 true
bool parse_build_progress_line(const std::string& line, BuildProgress& out);

/// 纯函数：把时间点格式化为 ISO 8601 UTC（以 Z 结尾）
std::string format_epoch_iso8601(std::chrono::system_clock::time_point tp);

/// 纯函数：完整快照 JSON（含 code=0 与 data；C10：仅用 json_value.h）
std::string serialize_task_snapshot(const TaskSnapshot& snapshot);

/// 纯函数：task API 方法守卫（GET/HEAD 允许，其余 405）
bool task_api_method_allowed(const std::string& method);

/// 纯函数：task API 路径守卫（剥离 query/fragment 后精确 /api/task）
bool task_api_path_allowed(const std::string& url);

/// 纯函数：task API Bearer 鉴权（常量时间比对）
bool task_api_authorized(const std::string& auth_header, const std::string& ctl_token);

} // namespace task
} // namespace lingshu
