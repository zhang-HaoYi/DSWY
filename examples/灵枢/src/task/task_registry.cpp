/**
 * @file task_registry.cpp
 * @brief 任务登记表实现：去重投递、只读快照、滚动保留、取消收口、守卫纯函数与 JSON
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */
#include "task/task_registry.h"

#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <stdexcept>

#include "parser/json/json_value.h"  // C10：仅此 JSON 头

namespace lingshu {
namespace task {
namespace {

/// ASCII 空白裁剪（仅首尾，不动中间）
std::string trim_ascii(const std::string& s) {
    std::size_t first = 0;
    while (first < s.size() &&
           (s[first] == ' ' || s[first] == '\t' || s[first] == '\r' || s[first] == '\n')) {
        ++first;
    }
    std::size_t last = s.size();
    while (last > first &&
           (s[last - 1] == ' ' || s[last - 1] == '\t' || s[last - 1] == '\r' ||
            s[last - 1] == '\n')) {
        --last;
    }
    return s.substr(first, last - first);
}

/// 常量时间字符串比对（长度不等直接 false，内容逐字节异或累积）
bool constant_time_equal(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    }
    return diff == 0;
}

/// 大写成 ASCII（非字母原样）
std::string ascii_upper(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

/// JobState -> JSON 字符串
std::string state_name(JobState state) {
    switch (state) {
        case JobState::queued: return "queued";
        case JobState::running: return "running";
        case JobState::succeeded: return "succeeded";
        case JobState::failed: return "failed";
        case JobState::canceled: return "canceled";
    }
    return "queued";
}

parser::json::json_value download_to_json(const DownloadProgress& d) {
    parser::json::json_value::object_type obj;
    obj["phase"] = parser::json::json_value(d.phase);
    obj["source"] = parser::json::json_value(d.source);
    obj["files_total"] = parser::json::json_value(static_cast<double>(d.files_total));
    obj["files_done"] = parser::json::json_value(static_cast<double>(d.files_done));
    obj["bytes_received"] = parser::json::json_value(static_cast<double>(d.bytes_received));
    obj["bytes_total"] = parser::json::json_value(static_cast<double>(d.bytes_total));
    obj["percent"] = parser::json::json_value(static_cast<double>(d.percent));
    obj["current_file"] = parser::json::json_value(d.current_file);
    obj["redirects"] = parser::json::json_value(static_cast<double>(d.redirects));
    obj["hash_verified"] = parser::json::json_value(d.hash_verified);
    return parser::json::json_value(std::move(obj));
}

parser::json::json_value build_to_json(const BuildProgress& b) {
    parser::json::json_value::object_type obj;
    obj["phase"] = parser::json::json_value(b.phase);
    obj["step"] = parser::json::json_value(static_cast<double>(b.step));
    obj["step_total"] = parser::json::json_value(static_cast<double>(b.step_total));
    obj["percent"] = parser::json::json_value(static_cast<double>(b.percent));
    obj["last_line"] = parser::json::json_value(b.last_line);
    obj["gpu_stack"] = parser::json::json_value(b.gpu_stack);
    obj["idle_ms"] = parser::json::json_value(static_cast<double>(b.idle_ms));
    return parser::json::json_value(std::move(obj));
}

} // namespace

void TaskJob::mark_running() {
    std::lock_guard<std::mutex> lock(mutex);
    state = JobState::running;
    updated_at = format_epoch_iso8601(std::chrono::system_clock::now());
    updated_steady = std::chrono::steady_clock::now();
}

void TaskJob::mark_succeeded(const std::string& result_json) {
    std::lock_guard<std::mutex> lock(mutex);
    state = JobState::succeeded;
    result = result_json;
    error.clear();
    updated_at = format_epoch_iso8601(std::chrono::system_clock::now());
    updated_steady = std::chrono::steady_clock::now();
}

void TaskJob::mark_failed(const std::string& reason) {
    std::lock_guard<std::mutex> lock(mutex);
    state = JobState::failed;
    error = reason;
    updated_at = format_epoch_iso8601(std::chrono::system_clock::now());
    updated_steady = std::chrono::steady_clock::now();
}

void TaskJob::mark_canceled() {
    std::lock_guard<std::mutex> lock(mutex);
    state = JobState::canceled;
    error = "任务已取消";
    updated_at = format_epoch_iso8601(std::chrono::system_clock::now());
    updated_steady = std::chrono::steady_clock::now();
}

void TaskJob::set_download(const DownloadProgress& p) {
    std::lock_guard<std::mutex> lock(mutex);
    download = p;
    updated_at = format_epoch_iso8601(std::chrono::system_clock::now());
    updated_steady = std::chrono::steady_clock::now();
}

void TaskJob::set_build(const BuildProgress& p) {
    std::lock_guard<std::mutex> lock(mutex);
    build = p;
    updated_at = format_epoch_iso8601(std::chrono::system_clock::now());
    updated_steady = std::chrono::steady_clock::now();
}

TaskRegistry::TaskRegistry(std::size_t keep_recent, std::chrono::minutes keep_finished)
    : keep_recent_(keep_recent), keep_finished_(keep_finished) {}

TaskRegistry::~TaskRegistry() {
    shutdown();
}

std::string normalize_task_key(const std::string& cmd, const std::vector<std::string>& args) {
    std::string key = trim_ascii(cmd);
    // 0x1f（unit separator）作为参数分隔：正常参数不会含该控制字符
    for (const std::string& item : args) {
        key.push_back(static_cast<char>(0x1f));
        key += trim_ascii(item);
    }
    return key;
}

void TaskRegistry::prune_locked() {
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::pair<std::chrono::steady_clock::time_point, TaskJobPtr>> finished;
    for (const TaskJobPtr& job : jobs_) {
        JobState st;
        {
            std::lock_guard<std::mutex> lock(job->mutex);
            st = job->state;
        }
        if (st == JobState::succeeded || st == JobState::failed || st == JobState::canceled) {
            finished.emplace_back(job->updated_steady, job);
        }
    }
    std::sort(finished.begin(), finished.end(),
              [](const std::pair<std::chrono::steady_clock::time_point, TaskJobPtr>& a,
                 const std::pair<std::chrono::steady_clock::time_point, TaskJobPtr>& b) {
                  return a.first > b.first;
              });
    std::vector<TaskJobPtr> to_remove;
    for (std::size_t i = 0; i < finished.size(); ++i) {
        const bool within_recent = i < keep_recent_;
        const bool within_time = (now - finished[i].first) <= keep_finished_;
        if (!within_recent && !within_time) {
            to_remove.push_back(finished[i].second);
        }
    }
    if (!to_remove.empty()) {
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
                                   [&to_remove](const TaskJobPtr& job) {
                                       return std::find(to_remove.begin(), to_remove.end(), job) !=
                                              to_remove.end();
                                   }),
                    jobs_.end());
    }
}

SubmitResult TaskRegistry::submit(const std::string& cmd, const std::vector<std::string>& args,
                                  TaskRunner runner) {
    const std::string key = normalize_task_key(cmd, args);
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const TaskJobPtr& job : jobs_) {
            std::lock_guard<std::mutex> jlock(job->mutex);
            if (job->dedupe_key != key) {
                continue;
            }
            const bool active = (job->state == JobState::queued || job->state == JobState::running);
            const bool fresh = (now - job->updated_steady) <= keep_finished_;
            if (active || fresh) {
                SubmitResult hit;
                hit.task_id = job->task_id;
                hit.job = job;
                hit.created = false;
                return hit;
            }
        }
        prune_locked();
    }

    auto job = std::make_shared<TaskJob>();
    const std::string created_at = format_epoch_iso8601(std::chrono::system_clock::now());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job->task_id = "task-" + std::to_string(
                           static_cast<long long>(std::chrono::system_clock::now().time_since_epoch().count())) +
                       "-" + std::to_string(++next_seq_);
        job->kind = cmd;
        job->target = args.empty() ? std::string() : args.front();
        job->dedupe_key = key;
        job->state = JobState::queued;
        job->created_at = created_at;
        job->updated_at = created_at;
        job->updated_steady = std::chrono::steady_clock::now();
        jobs_.push_back(job);
    }

    SubmitResult result;
    result.task_id = job->task_id;
    result.job = job;
    result.created = true;
    threads_.emplace_back([this, job, runner]() {
        job->mark_running();
        try {
            runner(job, cancel_);
        } catch (const std::exception& e) {
            job->mark_failed(std::string("任务执行异常：") + e.what());
        } catch (...) {
            job->mark_failed("任务执行异常");
        }
    });
    return result;
}

std::vector<TaskJobView> TaskRegistry::task_views() const {
    std::vector<TaskJobView> views;
    std::lock_guard<std::mutex> lock(mutex_);
    views.reserve(jobs_.size());
    for (const TaskJobPtr& job : jobs_) {
        std::lock_guard<std::mutex> jlock(job->mutex);
        TaskJobView view;
        view.task_id = job->task_id;
        view.kind = job->kind;
        view.target = job->target;
        view.state = job->state;
        view.created_at = job->created_at;
        view.updated_at = job->updated_at;
        view.error = job->error;
        view.download = job->download;
        view.build = job->build;
        view.result = job->result;
        views.push_back(std::move(view));
    }
    return views;
}

void TaskRegistry::shutdown() {
    cancel_.store(true);
    for (std::thread& thread : threads_) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    threads_.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    prune_locked();
}

bool parse_build_progress_line(const std::string& line, BuildProgress& out) {
    std::size_t pos = 0;
    while ((pos = line.find('[', pos)) != std::string::npos) {
        std::size_t i = pos + 1;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        const std::size_t num_start = i;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') {
            ++i;
        }
        if (i == num_start || i >= line.size() || line[i] != '/') {
            ++pos;
            continue;
        }
        long long step = 0;
        try {
            step = std::stoll(line.substr(num_start, i - num_start));
        } catch (...) {
            ++pos;
            continue;
        }
        ++i;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        const std::size_t den_start = i;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9') {
            ++i;
        }
        if (i == den_start || i >= line.size() || line[i] != ']') {
            ++pos;
            continue;
        }
        long long total = 0;
        try {
            total = std::stoll(line.substr(den_start, i - den_start));
        } catch (...) {
            ++pos;
            continue;
        }
        if (total <= 0) {
            ++pos;
            continue;
        }
        out.phase = "build";
        out.step = step;
        out.step_total = total;
        out.percent = step * 100 / total;
        out.last_line = line;
        return true;
    }
    return false;
}

std::string format_epoch_iso8601(std::chrono::system_clock::time_point tp) {
    const std::time_t raw = std::chrono::system_clock::to_time_t(tp);
    std::tm tm_value{};
#ifdef _WIN32
    gmtime_s(&tm_value, &raw);
#else
    gmtime_r(&raw, &tm_value);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_value, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string serialize_task_snapshot(const TaskSnapshot& snapshot) {
    parser::json::json_value::object_type data;
    data["generated_at"] = parser::json::json_value(snapshot.generated_at);

    parser::json::json_value::array_type models;
    for (const LiveModelView& model : snapshot.running_models) {
        parser::json::json_value::object_type obj;
        obj["model"] = parser::json::json_value(model.model);
        obj["state"] = parser::json::json_value(model.state);
        obj["port"] = parser::json::json_value(model.port);
        obj["pid"] = parser::json::json_value(static_cast<double>(model.pid));
        obj["run_token"] = parser::json::json_value(model.run_token);
        obj["last_access_at"] = parser::json::json_value(model.last_access_at);
        obj["idle_seconds"] = parser::json::json_value(model.idle_seconds);
        models.emplace_back(std::move(obj));
    }
    data["running_models"] = parser::json::json_value(std::move(models));

    parser::json::json_value::array_type tasks;
    for (const TaskJobView& task : snapshot.tasks) {
        parser::json::json_value::object_type obj;
        obj["task_id"] = parser::json::json_value(task.task_id);
        obj["kind"] = parser::json::json_value(task.kind);
        obj["target"] = parser::json::json_value(task.target);
        obj["state"] = parser::json::json_value(state_name(task.state));
        obj["created_at"] = parser::json::json_value(task.created_at);
        obj["updated_at"] = parser::json::json_value(task.updated_at);
        obj["error"] = parser::json::json_value(task.error);
        obj["download"] = download_to_json(task.download);
        obj["build"] = build_to_json(task.build);
        obj["result"] = parser::json::json_value(task.result);
        tasks.emplace_back(std::move(obj));
    }
    data["tasks"] = parser::json::json_value(std::move(tasks));

    parser::json::json_value::object_type root;
    root["code"] = parser::json::json_value(0);
    root["data"] = parser::json::json_value(std::move(data));
    return parser::json::json_value(std::move(root)).serialize();
}

bool task_api_method_allowed(const std::string& method) {
    const std::string upper = ascii_upper(method);
    return upper == "GET" || upper == "HEAD";
}

bool task_api_path_allowed(const std::string& url) {
    std::string path = url;
    const std::size_t qmark = path.find('?');
    if (qmark != std::string::npos) {
        path = path.substr(0, qmark);
    }
    const std::size_t hash = path.find('#');
    if (hash != std::string::npos) {
        path = path.substr(0, hash);
    }
    return path == "/api/task";
}

bool task_api_authorized(const std::string& auth_header, const std::string& ctl_token) {
    if (ctl_token.empty()) {
        return false;
    }
    const std::string prefix = "Bearer ";
    if (auth_header.size() <= prefix.size() ||
        auth_header.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    return constant_time_equal(auth_header.substr(prefix.size()), ctl_token);
}

} // namespace task
} // namespace lingshu
