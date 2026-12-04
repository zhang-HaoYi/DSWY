/**
 * @file llama_server.cpp
 * @brief llama-server 子进程生命周期实现
 * @details 状态机 + 三段式操作：start（argv 拉起）/ wait_ready（health 轮询
 *          叠加进程存活检测）/ stop（HTTP 优雅停机 + 强制兜底）。进程机械
 *          动作在 detail/server_process，HTTP 在 LlamaApi，本文件只做编排。
 */

#include "communication/llama/llama_server.hpp"

#include "communication/llama/detail/server_process.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>

namespace fs = std::filesystem;

namespace comm::llama {
namespace {

/// 停止等待的轮询粒度
constexpr int kStopPollIntervalMs = 50;

/// 强制停止后等待确认退出的上限（terminate 内部已含等待与强杀）
constexpr int kForceConfirmTimeoutMs = 5000;

/// UTF-8 路径转 filesystem 路径（Windows 走 u8string，避开本地代码页）
fs::path utf8_to_path(const std::string& text) {
#ifdef _WIN32
    const std::u8string u8(text.begin(), text.end());
    return fs::path(u8);
#else
    return fs::path(text);
#endif
}

} // namespace

struct LlamaServer::Impl {
    ServerConfig config;
    ServerState state = ServerState::idle;
    detail::ServerProcess process;
};

LlamaServer::LlamaServer() : impl_(std::make_unique<Impl>()) {}

LlamaServer::~LlamaServer() {
    if (impl_ && impl_->process.alive()) {
        impl_->process.terminate();  // 强停兜底，不发 HTTP，析构快速返回
    }
}

LlamaServer::LlamaServer(LlamaServer&& other) noexcept = default;

LlamaServer& LlamaServer::operator=(LlamaServer&& other) noexcept = default;

llama_result<void> LlamaServer::start(const ServerConfig& config) {
    if (config.executable_path.empty()) {
        return llama_result<void>::failure(LlamaError::invalid_argument,
                                           "executable_path 为空");
    }
    if (config.port == 0) {
        return llama_result<void>::failure(LlamaError::invalid_argument,
                                           "port 必须在 1..65535");
    }
    if (impl_->process.spawned() && impl_->process.alive()) {
        return llama_result<void>::failure(LlamaError::invalid_state,
                                           "llama-server 进程已在运行");
    }
    std::error_code ec;
    if (!fs::exists(utf8_to_path(config.executable_path), ec)) {
        return llama_result<void>::failure(
            LlamaError::executable_not_found,
            "可执行文件不存在：" + config.executable_path);
    }
    const std::vector<std::string> argv = detail::build_server_argv(config);
    auto spawned = impl_->process.spawn(config.executable_path, argv, config.working_dir);
    if (!spawned.ok()) {
        impl_->state = ServerState::failed;
        return llama_result<void>::failure(LlamaError::process_start_failed,
                                           spawned.error_string());
    }
    impl_->config = config;
    impl_->state = ServerState::running;
    return llama_result<void>::success();
}

llama_result<void> LlamaServer::wait_ready() {
    return wait_ready(impl_->config.ready_timeout_ms, impl_->config.ready_interval_ms, nullptr);
}

llama_result<void> LlamaServer::wait_ready(int timeout_ms, int interval_ms,
                                           std::shared_ptr<HttpTransport> transport) {
    if (impl_->state != ServerState::running) {
        return llama_result<void>::failure(LlamaError::invalid_state,
                                           "当前状态不允许等待就绪（先 start）");
    }
    if (timeout_ms <= 0 || interval_ms <= 0) {
        return llama_result<void>::failure(LlamaError::invalid_argument,
                                           "timeout_ms/interval_ms 必须为正");
    }
    LlamaApi api(impl_->config.host, impl_->config.port, std::move(transport));
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    int attempts = 0;
    std::string last;
    for (;;) {
        if (!impl_->process.alive()) {
            impl_->state = ServerState::failed;
            return llama_result<void>::failure(
                LlamaError::process_not_running,
                "子进程已退出（exit_code=" + std::to_string(impl_->process.exit_code()) + "）");
        }
        ++attempts;
        auto report = api.health();
        if (report.ok()) {
            if (report.value().ready) {
                return llama_result<void>::success();
            }
            last = "HTTP " + std::to_string(report.value().status_code) + " 未就绪";
        } else {
            last = report.error_string();  // 传输错误按「尚未就绪」重试
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) break;
        const auto remain =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int sleep_ms = (interval_ms < remain) ? interval_ms : static_cast<int>(remain);
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
    return llama_result<void>::failure(
        LlamaError::timeout, "等待 llama-server 就绪超时：attempts=" +
                                 std::to_string(attempts) + "，最后状态：" + last);
}

llama_result<StopReport> LlamaServer::stop() {
    if (impl_->state == ServerState::idle) {
        return llama_result<StopReport>::failure(LlamaError::invalid_state,
                                                 "未启动，无可停止的进程");
    }
    StopReport report;
    if (!impl_->process.alive()) {
        // 已自行退出或上一轮已停：只做资源回收，幂等成功
        impl_->process.terminate();
        impl_->state = ServerState::stopped;
        report.graceful = false;
        report.was_running = false;
        return llama_result<StopReport>::success(std::move(report));
    }

    report.was_running = true;
    impl_->state = ServerState::stopping;

    // 优雅：POST shutdown 端点；端点缺失/失败/超时不空等，直接进强停
    if (!impl_->config.shutdown_path.empty()) {
        LlamaApi api(impl_->config.host, impl_->config.port);
        auto response = api.post(impl_->config.shutdown_path, "");
        if (response.ok() && response.value().ok()) {
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(impl_->config.stop_grace_ms);
            while (std::chrono::steady_clock::now() < deadline) {
                if (!impl_->process.alive()) {
                    report.graceful = true;
                    break;
                }
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(kStopPollIntervalMs));
            }
        }
    }

    // 强制兜底（优雅路径命中时此调用仅回收已退出进程的句柄）
    impl_->process.terminate();
    const auto confirm_deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(kForceConfirmTimeoutMs);
    while (impl_->process.alive() && std::chrono::steady_clock::now() < confirm_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(kStopPollIntervalMs));
    }
    if (impl_->process.alive()) {
        impl_->state = ServerState::failed;
        return llama_result<StopReport>::failure(LlamaError::internal_error,
                                                 "强制停止后进程仍存活");
    }
    impl_->state = ServerState::stopped;
    return llama_result<StopReport>::success(std::move(report));
}

ServerState LlamaServer::state() const noexcept {
    return impl_->state;
}

bool LlamaServer::process_alive() const {
    return impl_->process.alive();
}

unsigned long LlamaServer::process_exit_code() const {
    return impl_->process.exit_code();
}

unsigned long LlamaServer::process_id() const {
    return impl_->process.process_id();
}

void* LlamaServer::native_process_handle() const {
    return impl_->process.native_handle();
}

const ServerConfig& LlamaServer::config() const noexcept {
    return impl_->config;
}

LlamaApi LlamaServer::api(std::shared_ptr<HttpTransport> transport) const {
    return LlamaApi(impl_->config.host, impl_->config.port, std::move(transport));
}

} // namespace comm::llama
