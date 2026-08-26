/**
 * @file training_ipc.cpp
 * @brief 训练子进程生命周期与 IPC 回调装配（从 main.cpp 上移）
 */

#include "src/server/training_ipc.h"

#include <fstream>
#include <memory>

#include "src/common/log_ring.h"
#include "src/server/training_parser.h"

#include "communication/process_pipe.hpp"

namespace app {

namespace {

/// 训练进程句柄（需在后台存活，故以共享指针保存在全局）
std::shared_ptr<comm::ProcessPipe> g_train_pipe;

}  // namespace

std::filesystem::path get_training_tool_path() {
    return get_exe_dir() / "tools" / ("train_models" + exe_suffix());
}

/// 训练进程退出回调（释放互斥锁 + 清理临时配置文件）
namespace {
void on_train_exit(unsigned long /*exit_code*/) {
    {
        std::lock_guard<std::mutex> lock(g_training.mtx);
        g_training.running = false;
        if (g_training.current.is_object()) {
            g_training.current["status"] = "finished";
        }
        g_training.history.push_back(g_training.current);
        // 清理临时配置文件
        if (!g_training.config_path.empty()) {
            std::error_code ec;
            std::filesystem::remove(g_training.config_path, ec);
            g_training.config_path.clear();
        }
    }
    // 注意：此回调运行在 ProcessPipe 的读线程内部，不能在这里 g_train_pipe.reset()——
    // 那会从读线程自身析构该管道，触发 self-join 导致 std::terminate 使服务端崩溃。
    // 旧管道交由下一次训练任务（start_training_task 末尾 g_train_pipe = pipe）或进程退出时释放。
    g_log_ring.add("INFO", "train", "训练进程已退出");
}
}  // namespace

bool start_training_task(const json& config) {
    std::lock_guard<std::mutex> lock(g_training.mtx);
    if (g_training.running) return false;

    std::filesystem::path tool_path = get_training_tool_path();
    if (!std::filesystem::exists(tool_path) ||
        !std::filesystem::is_regular_file(tool_path)) {
        g_log_ring.add("ERROR", "train", "训练工具不存在: " + tool_path.string());
        return false;
    }

    // 从配置构建命令行参数（全部默认经 JSON 配置文件传入，见下方 config 文件）
    // 写临时配置文件到 tools 目录（用相对路径传参，绕过 Windows Unicode 传参问题）
    auto tools_dir = get_exe_dir() / "tools";
    auto config_path =
        tools_dir / ("train_config_" + std::to_string(g_training.task_id) + ".json");
    {
        std::ofstream ofs(config_path, std::ios::binary);
        ofs << config.serialize();
        ofs.close();
    }

    // 用相对路径传参（工作目录设为 tools/，train_models 从相对路径读取配置）
    std::string config_rel =
        "train_config_" + std::to_string(g_training.task_id) + ".json";
    std::vector<std::string> args;
    args.push_back("--config");
    args.push_back(config_rel);

    // 创建并启动进程（工作目录设为 tools/，使 train_models 的相对路径正确解析）
    auto pipe = std::make_shared<comm::ProcessPipe>();
    pipe->init(tool_path.string(), args, tools_dir.string());
    pipe->set_output_callback(handle_train_output);
    // stderr 也归入同一解析入口：防止子进程将日志打到 stderr（如 argparse 报错、库告警）
    // 而未被 stdout 回调捕获，导致实时日志缺失、进度解析不出。
    pipe->set_error_callback(handle_train_output);
    pipe->set_exit_callback(on_train_exit);

    auto res = pipe->start();
    if (!res.ok()) {
        g_train_pipe.reset();
        g_log_ring.add("ERROR", "train", "启动训练进程失败: " + res.error_string());
        return false;
    }

    // 切换解析上下文到当前工具，并复位状态库到空闲态
    set_active_tool("train_models");
    g_training.current = json(json::object_type{});
    g_training.history.clear();
    g_training.raw_lines.clear();
    g_training.running = false;

    ++g_training.task_id;
    g_training.running = true;
    g_training.current["task_id"] = g_training.task_id;
    g_training.current["status"] = "running";
    g_training.config_path = config_path.string();
    g_train_pipe = pipe;

    g_log_ring.add("INFO", "api:train",
                   "训练任务 #" + std::to_string(g_training.task_id) + " 已启动: " +
                       tool_path.string());
    return true;
}

}  // namespace app