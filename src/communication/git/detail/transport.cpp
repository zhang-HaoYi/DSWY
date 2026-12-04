/**
 * @file transport.cpp
 * @brief git 下层执行层实现（ProcessPipe argv 化执行 + argv 构造 + 错误归一化）
 */

#include "communication/git/detail/transport.hpp"
#include "communication/process_pipe.hpp"

#include <chrono>
#include <string>
#include <utility>
#include <vector>

namespace comm::git::detail {
namespace {

using steady_clock = std::chrono::steady_clock;

/// 默认单次命令超时（毫秒，clone 大仓库需要较长预算）
constexpr int kDefaultTimeoutMs = 120000;
/// 默认输出上限（字节）
constexpr std::size_t kDefaultMaxOutputBytes = 8 * 1024 * 1024;
/// stderr 摘要上限（只用于错误信息）
constexpr std::size_t kMaxErrSummary = 2048;
/// 归一化错误信息里摘要的截断长度
constexpr std::size_t kMaxFailureSummary = 1024;

/// 是否含控制字符（NUL/CR/LF/其余 C0 与 DEL）
bool has_control_char(const std::string& text) {
    for (const unsigned char c : text) {
        if (c < 0x20 || c == 0x7f) {
            return true;
        }
    }
    return false;
}

/// 统一的参数校验失败构造
GitResult<std::vector<std::string>> reject_argument(const std::string& what) {
    return GitResult<std::vector<std::string>>::failure(GitError::invalid_argument, what);
}

} // namespace

// ============================================================================
// argv 构造（纯函数）
// ============================================================================

GitResult<std::vector<std::string>> make_clone_argv(const std::string& url,
                                                     const std::string& destination,
                                                     const CloneOptions& options) {
    if (url.empty()) {
        return reject_argument("clone 仓库地址为空");
    }
    if (has_control_char(url)) {
        return reject_argument("clone 仓库地址含控制字符");
    }
    if (destination.empty()) {
        return reject_argument("clone 目标目录为空");
    }
    if (has_control_char(destination)) {
        return reject_argument("clone 目标目录含控制字符");
    }
    if (has_control_char(options.branch)) {
        return reject_argument("clone 分支名含控制字符");
    }

    std::vector<std::string> argv;
    argv.reserve(7);
    argv.emplace_back("clone");
    if (options.bare) {
        argv.emplace_back("--bare");
    }
    if (!options.branch.empty()) {
        argv.emplace_back("--branch");
        argv.emplace_back(options.branch);
    }
    // 位置参数前插 --，防止以 - 开头的地址/目录被 git 当成选项
    argv.emplace_back("--");
    argv.emplace_back(url);
    argv.emplace_back(destination);
    return GitResult<std::vector<std::string>>::success(std::move(argv));
}

GitResult<std::vector<std::string>> make_pull_argv(const std::string& repo_dir,
                                                    const PullOptions& options) {
    if (repo_dir.empty()) {
        return reject_argument("pull 工作区目录为空");
    }
    if (has_control_char(repo_dir)) {
        return reject_argument("pull 工作区目录含控制字符");
    }

    std::vector<std::string> argv;
    argv.reserve(5);
    argv.emplace_back("-C");
    argv.emplace_back(repo_dir);
    argv.emplace_back("pull");
    if (options.ff_only) {
        argv.emplace_back("--ff-only");
    }
    return GitResult<std::vector<std::string>>::success(std::move(argv));
}

GitResult<std::vector<std::string>> make_version_argv() {
    std::vector<std::string> argv;
    argv.emplace_back("--version");
    return GitResult<std::vector<std::string>>::success(std::move(argv));
}

// ============================================================================
// 错误归一化
// ============================================================================

GitResult<void> normalize(const std::string& operation, const ExecResult& value) {
    if (value.timed_out) {
        return GitResult<void>::failure(GitError::timeout,
                                         "git " + operation + " 执行超时");
    }
    if (value.exit_code != 0) {
        std::string summary = value.err.empty() ? value.out : value.err;
        if (summary.empty()) {
            summary = "无输出";
        }
        if (summary.size() > kMaxFailureSummary) {
            summary.resize(kMaxFailureSummary);
        }
        return GitResult<void>::failure(
            GitError::nonzero_exit,
            "git " + operation + " 退出码 " + std::to_string(value.exit_code) + ": " + summary);
    }
    return GitResult<void>::success();
}

// ============================================================================
// ProcessRunner
// ============================================================================

GitResult<ExecResult> ProcessRunner::run(const std::string& executable,
                                            const std::vector<std::string>& argv,
                                            int timeout_ms,
                                            std::size_t max_output_bytes) {
    if (executable.empty()) {
        return GitResult<ExecResult>::failure(GitError::invalid_argument,
                                                "可执行文件路径为空");
    }
    if (argv.empty()) {
        return GitResult<ExecResult>::failure(GitError::invalid_argument, "启动参数为空");
    }
    const int timeout = timeout_ms > 0 ? timeout_ms : kDefaultTimeoutMs;
    const std::size_t max_output =
        max_output_bytes > 0 ? max_output_bytes : kDefaultMaxOutputBytes;

    comm::ProcessPipe pipe(executable, argv);
    pipe.set_max_buffer_size(max_output);
    auto started = pipe.start();
    if (!started.ok()) {
        return GitResult<ExecResult>::failure(GitError::process_start_failed,
                                                started.error_string());
    }

    ExecResult result;
    const auto deadline = steady_clock::now() + std::chrono::milliseconds(timeout);
    bool over_limit = false;
    while (true) {
        std::string chunk = pipe.read_output(20);
        if (!chunk.empty()) {
            result.out += chunk;
            if (result.out.size() > max_output) {
                over_limit = true;
                break;
            }
        }
        if (!pipe.is_running() && chunk.empty()) {
            break;
        }
        if (steady_clock::now() >= deadline) {
            if (!pipe.is_running() && chunk.empty()) {
                break;
            }
            result.timed_out = true;
            break;
        }
    }

    // 正常结束/超时前再排空已到达的数据
    std::string tail = pipe.read_output(0);
    if (!tail.empty()) {
        result.out += tail;
        if (result.out.size() > max_output) {
            over_limit = true;
        }
    }
    result.err = pipe.read_error(0);
    if (result.err.size() > kMaxErrSummary) {
        result.err.resize(kMaxErrSummary);
    }
    result.exit_code = pipe.get_exit_code();
    pipe.stop();

    if (over_limit) {
        return GitResult<ExecResult>::failure(
            GitError::output_limit_exceeded,
            "命令输出超过上限（" + std::to_string(max_output) + " 字节），已中止子进程");
    }
    return GitResult<ExecResult>::success(std::move(result));
}

} // namespace comm::git::detail
