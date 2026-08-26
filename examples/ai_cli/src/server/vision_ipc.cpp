/**
 * @file vision_ipc.cpp
 * @brief 视觉子进程生命周期与 IPC 回调装配
 */

#include "src/server/vision_ipc.h"

#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "src/common/log_ring.h"

#include "communication/process_pipe.hpp"
#include "parser/json/json_value.h"

namespace app {

namespace {

/// vision 运行状态
struct VisionRuntime {
    std::mutex mtx;
    std::condition_variable cv;
    std::shared_ptr<comm::ProcessPipe> pipe;  // 常驻进程管道
    bool running = false;
    std::string model_name;
    std::string device;
    double conf = 0.5;
    int next_task = 1;
    std::unordered_map<int, std::shared_ptr<struct VisionTask>> tasks;
};
struct VisionTask {
    int task_id = 0;
    bool done = false;
    bool error = false;
    std::string error_msg;
    json result;
    std::vector<std::string> stdout_lines;
};
VisionRuntime g_vision;

/// 结果协议行定界标记
constexpr const char* kResultOpen = "[result]";
constexpr const char* kResultClose = "[result/]";
constexpr const char* kErrorOpen = "[error]";
constexpr const char* kErrorClose = "[error/]";

/// 跨块残尾缓冲（输出回调可能按块到达）
std::string g_vision_buf;

/// 把一行分类并回填到当前待处理任务
void handle_vision_line(const std::string& line) {
    std::lock_guard<std::mutex> lock(g_vision.mtx);
    if (g_vision.tasks.empty()) return;

    // 找到未完成的最新 task 作为本次结果归属（工具串行处理，取 task_id 最小未完成者 = FIFO）
    std::shared_ptr<struct VisionTask> target;
    int best = 2147483647;
    for (const auto& kv : g_vision.tasks) {
        if (!kv.second->done && kv.first < best) {
            best = kv.first;
            target = kv.second;
        }
    }
    if (!target) return;

    target->stdout_lines.push_back(line);

    if (line.rfind(kResultOpen, 0) == 0 && line.rfind(kResultClose) != std::string::npos) {
        // 提取 [result] ... [result/] 之间的 JSON
        size_t b = std::string(kResultOpen).size();
        size_t e = line.rfind(kResultClose);
        std::string json_str = line.substr(b, e - b);
        auto parsed = json::parse(json_str);
        if (parsed.is_object()) target->result = std::move(parsed);
        else target->error_msg = "结果 JSON 解析失败";
        target->done = true;
        target->error = false;
        g_vision.cv.notify_all();
    } else if (line.rfind(kErrorOpen, 0) == 0 && line.rfind(kErrorClose) != std::string::npos) {
        size_t b = std::string(kErrorOpen).size();
        size_t e = line.rfind(kErrorClose);
        target->error_msg = line.substr(b, e - b);
        target->done = true;
        target->error = true;
        g_vision.cv.notify_all();
    }
}

/// 输出回调（stdout）：协议行切分 + 回填
void handle_vision_output(const std::string& chunk) {
    g_vision_buf += chunk;
    size_t pos;
    while ((pos = g_vision_buf.find('\n')) != std::string::npos) {
        std::string line = g_vision_buf.substr(0, pos);
        g_vision_buf.erase(0, pos + 1);
        if (!line.empty()) handle_vision_line(line);
    }
}

/// stderr 回调：归入服务端日志环
void handle_vision_error(const std::string& chunk) {
    g_vision_buf.append(chunk);
    size_t pos;
    std::string tail;
    std::string buf = g_vision_buf;
    g_vision_buf.clear();
    while ((pos = buf.find('\n')) != std::string::npos) {
        std::string line = buf.substr(0, pos);
        buf.erase(0, pos + 1);
        if (!line.empty()) tail += line + '\n';
    }
    // 保留下半行，等待后续块
    g_vision_buf = buf;
    if (!tail.empty()) {
        g_log_ring.add(
            tail.find("[error]") != std::string::npos ? "WARN" : "INFO",
            "vision", "工具: " + tail);
    }
}

}  // namespace

std::filesystem::path get_vision_tool_path() {
    return get_exe_dir() / "tools" / ("vision" + exe_suffix());
}

bool vision_tool_available() {
    auto p = get_vision_tool_path();
    return std::filesystem::exists(p) && std::filesystem::is_regular_file(p);
}

std::string vision_current_model() {
    std::lock_guard<std::mutex> lock(g_vision.mtx);
    return g_vision.running ? g_vision.model_name : std::string();
}

bool get_vision_task(int task_id, json& result, std::vector<std::string>& raw_stdout) {
    std::lock_guard<std::mutex> lock(g_vision.mtx);
    auto it = g_vision.tasks.find(task_id);
    if (it == g_vision.tasks.end()) return false;
    result = it->second->result;
    raw_stdout = it->second->stdout_lines;
    return true;
}

bool start_vision(const std::string& model_name, const std::string& device, double conf) {
    std::lock_guard<std::mutex> lock(g_vision.mtx);

    // 已在运行且模型/设备一致 → 复用
    if (g_vision.running && g_vision.pipe &&
        g_vision.model_name == model_name && g_vision.device == device) {
        g_vision.conf = conf;
        return true;
    }

    // 停旧
    if (g_vision.running && g_vision.pipe && g_vision.pipe->is_process_alive()) {
        g_vision.pipe->write("exit\n");
    }
    g_vision.pipe.reset();  // 释放旧管道（旧对象稍后随引用释放）
    g_vision.running = false;
    g_vision.tasks.clear();
    g_vision_buf.clear();

    // 校验工具
    auto tool_path = get_vision_tool_path();
    if (!std::filesystem::exists(tool_path) || !std::filesystem::is_regular_file(tool_path)) {
        g_log_ring.add("ERROR", "vision", "vision 工具不存在: " + tool_path.string());
        return false;
    }

    // 命令行参数（工作目录设为 tools/，vision 用 get_executable_path 定位 res/models）
    std::vector<std::string> args;
    args.push_back("--model");
    args.push_back(model_name);
    args.push_back("--device");
    args.push_back(device.empty() ? "cpu" : device);
    char conf_buf[64];
    std::snprintf(conf_buf, sizeof(conf_buf), "%.4f", conf);
    args.push_back("--conf");
    args.push_back(conf_buf);

    auto tools_dir = get_exe_dir() / "tools";
    auto pipe = std::make_shared<comm::ProcessPipe>();
    pipe->init(tool_path.string(), args, tools_dir.string());
    pipe->set_output_callback(handle_vision_output);
    pipe->set_error_callback(handle_vision_error);
    pipe->set_exit_callback([](unsigned long /*code*/) {
        std::lock_guard<std::mutex> lock(g_vision.mtx);
        g_vision.running = false;
        g_log_ring.add("WARN", "vision", "vision 进程已退出");
    });

    auto res = pipe->start();
    if (!res.ok()) {
        g_log_ring.add("ERROR", "vision", "启动 vision 进程失败: " + res.error_string());
        return false;
    }

    g_vision.pipe = pipe;
    g_vision.running = true;
    g_vision.model_name = model_name;
    g_vision.device = device.empty() ? "cpu" : device;
    g_vision.conf = conf;
    g_log_ring.add("INFO", "vision",
                   "vision 已启动: model=" + model_name + " device=" + g_vision.device);
    return true;
}

void stop_vision() {
    std::lock_guard<std::mutex> lock(g_vision.mtx);
    if (g_vision.running && g_vision.pipe && g_vision.pipe->is_process_alive()) {
        g_vision.pipe->write("exit\n");
    }
    g_vision.running = false;
}

int submit_vision_detect(const std::string& image_base64,
                         json& result,
                         std::vector<std::string>& raw_stdout,
                         std::string& error) {
    if (image_base64.empty()) {
        error = "图像 base64 为空";
        return -1;
    }

    std::shared_ptr<struct VisionTask> task;
    {
        std::lock_guard<std::mutex> lock(g_vision.mtx);
        if (!g_vision.running || !g_vision.pipe) {
            error = "vision 尚未加载模型";
            return -1;
        }
        if (!g_vision.pipe->is_process_alive()) {
            g_vision.running = false;
            error = "vision 进程已退出";
            return -1;
        }
        task = std::make_shared<VisionTask>();
        task->task_id = g_vision.next_task++;
        g_vision.tasks[task->task_id] = task;
    }

    // 写入图像 base64（带换行，触发工具帧处理）
    int written = g_vision.pipe->write(image_base64 + "\n");
    if (written < 0) {
        error = "向 vision 写入失败";
        return -1;
    }

    // 等待结果（带超时）
    std::unique_lock<std::mutex> lock(g_vision.mtx);
    bool timeout = !g_vision.cv.wait_for(lock, std::chrono::seconds(60),
                                         [&] { return task->done; });
    if (timeout) {
        task->error_msg = "检测超时（60s）";
        task->error = true;
    }

    raw_stdout = task->stdout_lines;
    lock.unlock();

    if (task->error) {
        error = task->error_msg.empty() ? "检测失败" : task->error_msg;
        return -1;
    }
    result = task->result;
    return task->task_id;
}

}  // namespace app