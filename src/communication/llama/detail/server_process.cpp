/**
 * @file server_process.cpp
 * @brief llama-server 子进程封装实现
 * @details argv 数组构建是纯函数（单测直接钉口径）；进程机械动作全部经
 *          comm::ProcessPipe（argv 化 CreateProcess/fork，不经文本 shell）。
 */

#include "communication/llama/detail/server_process.hpp"

#include "communication/process_pipe.hpp"

#include <cstdint>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace comm::llama::detail {

std::vector<std::string> build_server_argv(const ServerConfig& config) {
    std::vector<std::string> argv;
    argv.reserve(config.extra_args.size() + 8);
    if (!config.model_path.empty()) {
        argv.push_back("--model");
        argv.push_back(config.model_path);
    }
    argv.push_back("--host");
    argv.push_back(config.host.empty() ? std::string("127.0.0.1") : config.host);
    argv.push_back("--port");
    argv.push_back(std::to_string(config.port));
    if (config.ctx_size > 0) {
        argv.push_back("--ctx-size");
        argv.push_back(std::to_string(config.ctx_size));
    }
    if (config.threads > 0) {
        argv.push_back("--threads");
        argv.push_back(std::to_string(config.threads));
    }
    argv.insert(argv.end(), config.extra_args.begin(), config.extra_args.end());
    return argv;
}

ServerProcess::ServerProcess() = default;

ServerProcess::~ServerProcess() {
    terminate();  // 强停兜底：析构不发 HTTP，保证快速返回
}

llama_result<void> ServerProcess::spawn(const std::string& executable,
                                        const std::vector<std::string>& argv,
                                        const std::string& working_dir) {
    if (executable.empty()) {
        return llama_result<void>::failure(LlamaError::invalid_argument, "可执行文件路径为空");
    }
    if (pipe_) {
        pipe_->stop();  // 回收上一轮（已退出的进程此调用立即返回）
        pipe_.reset();
    }
    auto fresh = std::make_unique<comm::ProcessPipe>();
    fresh->init(executable, argv, working_dir);
    auto started = fresh->start();
    if (!started) {
        return llama_result<void>::failure(LlamaError::process_start_failed,
                                           started.error_string());
    }
    pipe_ = std::move(fresh);
    return llama_result<void>::success();
}

bool ServerProcess::spawned() const noexcept {
    return pipe_ != nullptr;
}

bool ServerProcess::alive() const {
    return pipe_ != nullptr && pipe_->is_process_alive();
}

unsigned long ServerProcess::exit_code() const {
    return pipe_ ? pipe_->get_exit_code() : 0;
}

void ServerProcess::terminate() {
    if (pipe_) {
        pipe_->stop();  // 幂等：等待 1s 后强制终止，随后关闭句柄
    }
}

void* ServerProcess::native_handle() const {
    return pipe_ ? pipe_->get_process_handle() : nullptr;
}

unsigned long ServerProcess::process_id() const {
    void* handle = native_handle();
    if (handle == nullptr) {
        return 0;
    }
#ifdef _WIN32
    return static_cast<unsigned long>(GetProcessId(static_cast<HANDLE>(handle)));
#else
    return static_cast<unsigned long>(reinterpret_cast<std::intptr_t>(handle));
#endif
}

} // namespace comm::llama::detail
