/**
 * @file git_client.cpp
 * @brief git 客户端门面实现（clone/pull 子集、参数与目录前置校验、执行器注入）
 * @details 执行链：argv 构造（detail::make_*_argv）→ 目录前置校验 → 路径解析 →
 *          执行器（注入的 mock 或默认 ProcessRunner）→ 错误归一化（detail::normalize）。
 *          所有子进程启动均为 argv 数组，不经文本 shell。
 */

#include "communication/git/git_client.hpp"
#include "communication/git/git_config.hpp"
#include "communication/git/detail/path_text.hpp"
#include "communication/git/detail/transport.hpp"
#include "message/print.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace comm::git {
namespace {

namespace fs = std::filesystem;

/**
 * @brief clone 目标目录前置校验
 * @details git clone 只允许克隆进「不存在」或「存在但为空」的目录；
 *          已存在且非空直接报 destination_exists，不浪费一次子进程启动。
 */
GitResult<void> ensure_clone_destination(const std::string& destination) {
    const fs::path path = detail::path_text::from_utf8(destination);
    if (path.empty()) {
        return GitResult<void>::failure(
            GitError::invalid_argument,
            "clone 目标目录编码非法（UTF-8/ANSI 均无法解码）: " + destination);
    }
    std::error_code ec;
    const bool exists = fs::exists(path, ec);
    if (ec) {
        return GitResult<void>::failure(GitError::internal_error,
                                         "clone 目标目录检查失败: " + destination + "（" +
                                             ec.message() + "）");
    }
    if (!exists) {
        return GitResult<void>::success();
    }
    const bool is_dir = fs::is_directory(path, ec);
    if (ec || !is_dir) {
        return GitResult<void>::failure(GitError::destination_exists,
                                         "clone 目标已存在且不是目录: " + destination);
    }
    fs::directory_iterator it(path, ec);
    if (ec) {
        return GitResult<void>::failure(GitError::internal_error,
                                         "clone 目标目录遍历失败: " + destination + "（" +
                                             ec.message() + "）");
    }
    if (it != fs::directory_iterator()) {
        return GitResult<void>::failure(GitError::destination_exists,
                                         "clone 目标目录已存在且非空: " + destination);
    }
    return GitResult<void>::success();
}

/**
 * @brief pull 工作区前置校验
 * @details 目录必须存在且含 .git（文件或目录均可，兼容子模块/工作树），否则
 *          返回 not_a_repository，避免把非仓库目录交给 git 报含糊错误。
 */
GitResult<void> ensure_pull_target(const std::string& repo_dir) {
    const fs::path path = detail::path_text::from_utf8(repo_dir);
    if (path.empty()) {
        return GitResult<void>::failure(
            GitError::invalid_argument,
            "pull 工作区目录编码非法（UTF-8/ANSI 均无法解码）: " + repo_dir);
    }
    std::error_code ec;
    const bool is_dir = fs::is_directory(path, ec);
    if (ec) {
        return GitResult<void>::failure(GitError::internal_error,
                                         "pull 工作区目录检查失败: " + repo_dir + "（" +
                                             ec.message() + "）");
    }
    if (!is_dir) {
        return GitResult<void>::failure(GitError::not_a_repository,
                                         "pull 工作区目录不存在或不是目录: " + repo_dir);
    }
    const bool has_git = fs::exists(path / ".git", ec);
    if (ec) {
        return GitResult<void>::failure(GitError::internal_error,
                                         "pull 工作区 .git 检查失败: " + repo_dir + "（" +
                                             ec.message() + "）");
    }
    if (!has_git) {
        return GitResult<void>::failure(GitError::not_a_repository,
                                         "pull 目标不是 git 工作区（缺少 .git）: " + repo_dir);
    }
    return GitResult<void>::success();
}

/// 去掉首尾空白与换行（version 输出归一化）
std::string trim_text(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    auto is_pad = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    while (begin < end && is_pad(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && is_pad(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

} // namespace

// ============================================================================
// GitClient::Impl
// ============================================================================

struct GitClient::Impl {
    GitConfig config;
    std::shared_ptr<detail::CommandRunner> runner;

    Impl(GitConfig c, std::shared_ptr<detail::CommandRunner> r)
        : config(std::move(c)),
          runner(r ? std::move(r) : std::make_shared<detail::ProcessRunner>()) {}
};

// ============================================================================
// GitClient
// ============================================================================

GitClient::GitClient(GitConfig config, std::shared_ptr<detail::CommandRunner> runner)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(runner))) {}

GitClient::~GitClient() = default;

GitClient::GitClient(GitClient&&) noexcept = default;

GitClient& GitClient::operator=(GitClient&&) noexcept = default;

GitResult<void> GitClient::clone(const std::string& url, const std::string& destination,
                                   const CloneOptions& options) {
    if (!impl_) {
        return GitResult<void>::failure(GitError::internal_error, "git 客户端未初始化");
    }
    auto argv = detail::make_clone_argv(url, destination, options);
    if (!argv.ok()) {
        return GitResult<void>::failure(argv.error(), argv.message());
    }
    auto dest_check = ensure_clone_destination(destination);
    if (!dest_check.ok()) {
        return dest_check;
    }
    auto resolved = resolve_git_path(impl_->config.git_path);
    if (!resolved.ok()) {
        return GitResult<void>::failure(resolved.error(), resolved.message());
    }
    print(MES::_log, "<git> clone: " + url + " -> " + destination);
    auto ran = impl_->runner->run_with_progress(resolved.value(), argv.value(),
                                                impl_->config.exec_timeout_ms,
                                                impl_->config.max_output_bytes,
                                                options.on_progress);
    if (!ran.ok()) {
        return GitResult<void>::failure(ran.error(), ran.message());
    }
    auto normalized = detail::normalize("clone", ran.value());
    if (!normalized.ok()) {
        print(MES::_war, "<git> " + normalized.message());
    }
    return normalized;
}

GitResult<void> GitClient::pull(const std::string& repo_dir, const PullOptions& options) {
    if (!impl_) {
        return GitResult<void>::failure(GitError::internal_error, "git 客户端未初始化");
    }
    auto argv = detail::make_pull_argv(repo_dir, options);
    if (!argv.ok()) {
        return GitResult<void>::failure(argv.error(), argv.message());
    }
    auto target_check = ensure_pull_target(repo_dir);
    if (!target_check.ok()) {
        return target_check;
    }
    auto resolved = resolve_git_path(impl_->config.git_path);
    if (!resolved.ok()) {
        return GitResult<void>::failure(resolved.error(), resolved.message());
    }
    print(MES::_log, "<git> pull: " + repo_dir);
    auto ran = impl_->runner->run_with_progress(resolved.value(), argv.value(),
                                                impl_->config.exec_timeout_ms,
                                                impl_->config.max_output_bytes,
                                                options.on_progress);
    if (!ran.ok()) {
        return GitResult<void>::failure(ran.error(), ran.message());
    }
    auto normalized = detail::normalize("pull", ran.value());
    if (!normalized.ok()) {
        print(MES::_war, "<git> " + normalized.message());
    }
    return normalized;
}

GitResult<std::string> GitClient::version() {
    if (!impl_) {
        return GitResult<std::string>::failure(GitError::internal_error, "git 客户端未初始化");
    }
    auto argv = detail::make_version_argv();
    if (!argv.ok()) {
        return GitResult<std::string>::failure(argv.error(), argv.message());
    }
    auto resolved = resolve_git_path(impl_->config.git_path);
    if (!resolved.ok()) {
        return GitResult<std::string>::failure(resolved.error(), resolved.message());
    }
    auto ran = impl_->runner->run(resolved.value(), argv.value(),
                                  impl_->config.exec_timeout_ms,
                                  impl_->config.max_output_bytes);
    if (!ran.ok()) {
        return GitResult<std::string>::failure(ran.error(), ran.message());
    }
    auto normalized = detail::normalize("--version", ran.value());
    if (!normalized.ok()) {
        return GitResult<std::string>::failure(normalized.error(), normalized.message());
    }
    return GitResult<std::string>::success(trim_text(ran.value().out));
}

std::string GitClient::git_path() const {
    if (!impl_) {
        return {};
    }
    auto resolved = resolve_git_path(impl_->config.git_path);
    return resolved.ok() ? resolved.value() : std::string();
}

GitResult<void> GitClient::set_git_path(const std::string& path) {
    if (!impl_) {
        return GitResult<void>::failure(GitError::internal_error, "git 客户端未初始化");
    }
    auto validated = validate_git_executable(path);
    if (!validated.ok()) {
        return validated;
    }
    impl_->config.git_path = path;
    return GitResult<void>::success();
}

} // namespace comm::git
