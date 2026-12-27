/**
 * @file test_git.cpp
 * @brief communication/git 子模块测试（argv 构造 / 路径解析 / mock 执行层 / 本机 git fixture）
 * @details 全部用例在无网络环境下可独立通过：
 *          - argv 构造与参数校验为纯函数用例；
 *          - 门面行为与错误归一化用注入的 mock 执行器覆盖（依赖注入，不依赖本机 git）；
 *          - clone/pull 端到端用本机 git 在系统临时目录自建本地仓库夹具（无远端网络），
 *            本机无 git 时跳过并打印原因（不算失败）。
 */

#include <debug/test.hpp>

#include <communication/git/git_client.hpp>
#include <communication/git/git_config.hpp>
#include <communication/git/git_error.hpp>
#include <communication/git/git_types.hpp>
#include <communication/git/detail/path_text.hpp>
#include <communication/git/detail/transport.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#else
#include <unistd.h>
#endif

namespace {

using namespace comm::git;
// 用例直接使用实现层（argv 构造 / 归一化 / 执行器），显式引入 detail 命名空间
using namespace comm::git::detail;
namespace fs = std::filesystem;

/// 被 SKIP 的用例数（本机无 git 环境下的显式跳过，运行结束打印）
int g_skipped = 0;

/// 打印 SKIP 行并计数（测试程序输出通道，与 debug::test 运行器一致用 std::cout）
void print_skip(const std::string& reason) {
    ++g_skipped;
    std::cout << "[   SKIP   ] " << reason << "\n" << std::flush;
}

// ============================================================================
// 基础工具
// ============================================================================

/// argv 列表拼成可打印文本（DEBUG_EXPECT_EQ 需要可流输出的类型）
std::string join_argv(const std::vector<std::string>& argv) {
    std::string out;
    for (const auto& item : argv) {
        if (!out.empty()) {
            out += "|";
        }
        out += item;
    }
    return out;
}

/// 取测试程序自身可执行文件路径（UTF-8；失败返回空串）
std::string self_executable_path() {
#ifdef _WIN32
    std::vector<wchar_t> buffer(1024, L'\0');
    for (;;) {
        const DWORD len =
            GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) {
            return {};
        }
        if (len < buffer.size()) {
            const std::wstring wide(buffer.data(), len);
            return detail::path_text::to_utf8(wide);
        }
        buffer.resize(buffer.size() * 2);
    }
#else
    char buffer[4096];
    const ssize_t len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (len <= 0) {
        return {};
    }
    buffer[len] = '\0';
    return std::string(buffer);
#endif
}

/// 读环境变量（未设置返回空串）
/// 说明：Windows 环境变量内部为 UTF-16，这里用宽字符 API 读取再转 UTF-8，
/// 避免含中文的路径被按 ACP 来回转码变成乱码。
std::string get_env_var(const char* name) {
    std::string value;
#ifdef _WIN32
    const auto read_wide = [](const std::string& key) {
        const wchar_t* raw = _wgetenv(std::wstring(key.begin(), key.end()).c_str());
        return raw == nullptr ? std::string() : detail::path_text::to_utf8(std::wstring(raw));
    };
    value = read_wide(name);
    const std::string key(name);
    if (value.empty() && key.compare(0, 5, "DSWY_") == 0) {
        value = read_wide("MYLIB_" + key.substr(5));
    }
#else
    const char* raw = std::getenv(name);
    if (raw != nullptr) value = raw;
    const std::string key(name);
    if (value.empty() && key.compare(0, 5, "DSWY_") == 0) {
        const char* legacy = std::getenv(("MYLIB_" + key.substr(5)).c_str());
        if (legacy != nullptr) value = legacy;
    }
#endif
    return value;
}

/// 写环境变量（空串等价于删除该变量；Windows 走宽字符 API，见 get_env_var 说明）
void set_env_var(const char* name, const std::string& value) {
    const std::string key(name);
    if (key.compare(0, 5, "DSWY_") == 0) {
        // 同步清理同源 MYLIB_* 旧键，避免回退读取干扰测试确定性
        set_env_var(("MYLIB_" + key.substr(5)).c_str(), "");
    }
#ifdef _WIN32
    const std::wstring wide_name(name, name + std::char_traits<char>::length(name));
    if (value.empty()) {
        _wputenv_s(wide_name.c_str(), L"");
        return;
    }
    const fs::path wide_value = detail::path_text::from_utf8(value);
    _wputenv_s(wide_name.c_str(), wide_value.wstring().c_str());
#else
    if (value.empty()) {
        unsetenv(name);
    } else {
        setenv(name, value.c_str(), 1);
    }
#endif
}

/// 唯一临时根目录（系统临时目录下，不落仓库内）
fs::path unique_root(const char* tag) {
    static unsigned counter = 0;
#ifdef _WIN32
    const std::string pid = std::to_string(GetCurrentProcessId());
#else
    const std::string pid = std::to_string(getpid());
#endif
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (ec || base.empty()) {
        base = fs::current_path(ec);
    }
    const std::string name =
        std::string("lingshu_git_test_") + tag + "_" + pid + "_" + std::to_string(counter++);
    return base / name;
}

/// 临时目录 RAII 守卫：构造前清场，析构时清理
struct temp_dir_guard {
    fs::path root;

    explicit temp_dir_guard(fs::path r) : root(std::move(r)) {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    ~temp_dir_guard() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    temp_dir_guard(const temp_dir_guard&) = delete;
    temp_dir_guard& operator=(const temp_dir_guard&) = delete;
};

/// 写文本文件
bool write_text_file(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return out.good();
}

/// 读文本文件（失败返回空串）
std::string read_text_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// ============================================================================
// mock 执行器（依赖注入点覆盖：不依赖本机 git）
// ============================================================================

class fake_runner final : public detail::CommandRunner {
public:
    struct call_record {
        std::string executable;
        std::vector<std::string> argv;
        int timeout_ms = 0;
        std::size_t max_output_bytes = 0;
    };

    GitResult<detail::ExecResult> run(const std::string& executable,
                                        const std::vector<std::string>& argv,
                                        int timeout_ms,
                                        std::size_t max_output_bytes) override {
        calls.push_back(call_record{executable, argv, timeout_ms, max_output_bytes});
        if (use_scripted_result) {
            return scripted_result;
        }
        return GitResult<detail::ExecResult>::success(next_result);
    }

    GitResult<detail::ExecResult> run_with_progress(const std::string& executable,
                                                    const std::vector<std::string>& argv,
                                                    int timeout_ms,
                                                    std::size_t max_output_bytes,
                                                    const GitProgressFn& on_progress) override {
        if (on_progress) {
            for (const auto& chunk : progress_chunks) {
                on_progress(chunk);
            }
        }
        return run(executable, argv, timeout_ms, max_output_bytes);
    }

    std::vector<call_record> calls;
    detail::ExecResult next_result;          ///< 脚本化返回（默认 exit_code = 0）
    bool use_scripted_result = false;        ///< 是否直接返回脚本化 GitResult（用于失败路径）
    GitResult<detail::ExecResult> scripted_result;
    std::vector<std::string> progress_chunks;  ///< 脚本化进度块（按序回调）
};

/// 用注入执行器构造客户端（git_path 指向本测试程序自身，仅为通过路径校验）
GitClient make_mock_client(const std::shared_ptr<fake_runner>& runner) {
    GitConfig config;
    config.git_path = self_executable_path();
    return GitClient(config, runner);
}

// ============================================================================
// 本机 git 夹具（真实 clone/pull，无远端网络）
// ============================================================================

std::string g_git_exe;   ///< 已探测可用的 git 路径
bool g_git_probed = false;

/// 探测本机 git（解析 PATH 并实跑 git --version）
bool git_available() {
    if (!g_git_probed) {
        g_git_probed = true;
        auto resolved = resolve_git_path("");
        if (resolved.ok()) {
            detail::ProcessRunner runner;
            auto probe = runner.run(resolved.value(), {"--version"}, 30000, 64 * 1024);
            if (probe.ok() && !probe.value().timed_out && probe.value().exit_code == 0) {
                g_git_exe = resolved.value();
            }
        }
    }
    return !g_git_exe.empty();
}

/// 跑一条 git 子命令；失败时 why 带原因（夹具装配用）
bool run_git(const std::vector<std::string>& argv, std::string* why = nullptr) {
    detail::ProcessRunner runner;
    auto ran = runner.run(g_git_exe, argv, 60000, 4 * 1024 * 1024);
    if (!ran.ok()) {
        if (why != nullptr) {
            *why = ran.error_string();
        }
        return false;
    }
    const detail::ExecResult& value = ran.value();
    if (value.timed_out) {
        if (why != nullptr) {
            *why = "git 子命令超时";
        }
        return false;
    }
    if (value.exit_code != 0) {
        if (why != nullptr) {
            *why = value.err.empty() ? value.out : value.err;
        }
        return false;
    }
    return true;
}

/// 在 origin 里造一次提交（init + 写文件 + add + commit）
bool make_origin(const fs::path& origin, const std::string& file_name,
                 const std::string& content, std::string* why) {
    const std::string origin_str = detail::path_text::to_utf8(origin);
    if (!run_git({"init", origin_str}, why)) {
        return false;
    }
    if (!write_text_file(origin / file_name, content)) {
        if (why != nullptr) {
            *why = "写入夹具文件失败: " + file_name;
        }
        return false;
    }
    if (!run_git({"-C", origin_str, "add", "."}, why)) {
        return false;
    }
    return run_git({"-C", origin_str, "-c", "user.email=git_test@example.com", "-c",
                    "user.name=t1_git_test", "commit", "-m", "init commit"},
                   why);
}

// ============================================================================
// argv 构造（纯函数）
// ============================================================================

DEBUG_TEST(git_argv, clone_defaults) {
    auto argv = make_clone_argv("https://example.com/repo.git", "C:/tmp/dest", {});
    DEBUG_EXPECT_TRUE(argv.ok());
    if (argv.ok()) {
        DEBUG_EXPECT_EQ(join_argv(argv.value()),
                        std::string("clone|--|https://example.com/repo.git|C:/tmp/dest"));
    }
}

DEBUG_TEST(git_argv, clone_options) {
    CloneOptions options;
    options.branch = "main";
    options.bare = true;
    auto argv = make_clone_argv("https://example.com/repo.git", "C:/tmp/dest", options);
    DEBUG_EXPECT_TRUE(argv.ok());
    if (argv.ok()) {
        DEBUG_EXPECT_EQ(join_argv(argv.value()),
                        std::string("clone|--bare|--branch|main|--|https://example.com/repo.git|"
                                    "C:/tmp/dest"));
    }
}

DEBUG_TEST(git_argv, clone_with_progress_forces_flag) {
    CloneOptions options;
    options.on_progress = [](const std::string&) {};
    auto argv = make_clone_argv("https://example.com/repo.git", "C:/tmp/dest", options);
    DEBUG_EXPECT_TRUE(argv.ok());
    if (argv.ok()) {
        DEBUG_EXPECT_EQ(join_argv(argv.value()),
                        std::string("clone|--progress|--|https://example.com/repo.git|C:/tmp/dest"));
    }
}

DEBUG_TEST(git_argv, clone_rejects_bad_arguments) {
    auto empty_url = make_clone_argv("", "C:/tmp/dest", {});
    DEBUG_EXPECT_FALSE(empty_url.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(empty_url.error()),
                    static_cast<int>(GitError::invalid_argument));

    auto empty_dest = make_clone_argv("https://example.com/repo.git", "", {});
    DEBUG_EXPECT_FALSE(empty_dest.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(empty_dest.error()),
                    static_cast<int>(GitError::invalid_argument));

    auto newline_url = make_clone_argv("https://example.com/a\nb", "C:/tmp/dest", {});
    DEBUG_EXPECT_FALSE(newline_url.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(newline_url.error()),
                    static_cast<int>(GitError::invalid_argument));

    auto cr_dest = make_clone_argv("https://example.com/repo.git", "C:/tmp\rdest", {});
    DEBUG_EXPECT_FALSE(cr_dest.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(cr_dest.error()),
                    static_cast<int>(GitError::invalid_argument));
}

DEBUG_TEST(git_argv, pull_and_version) {
    auto pull = make_pull_argv("C:/tmp/clone", {});
    DEBUG_EXPECT_TRUE(pull.ok());
    if (pull.ok()) {
        DEBUG_EXPECT_EQ(join_argv(pull.value()), std::string("-C|C:/tmp/clone|pull"));
    }

    PullOptions options;
    options.ff_only = true;
    auto ff_pull = make_pull_argv("C:/tmp/clone", options);
    DEBUG_EXPECT_TRUE(ff_pull.ok());
    if (ff_pull.ok()) {
        DEBUG_EXPECT_EQ(join_argv(ff_pull.value()), std::string("-C|C:/tmp/clone|pull|--ff-only"));
    }

    PullOptions progress_options;
    progress_options.on_progress = [](const std::string&) {};
    auto progress_pull = make_pull_argv("C:/tmp/clone", progress_options);
    DEBUG_EXPECT_TRUE(progress_pull.ok());
    if (progress_pull.ok()) {
        DEBUG_EXPECT_EQ(join_argv(progress_pull.value()),
                        std::string("-C|C:/tmp/clone|pull|--progress"));
    }

    auto empty_dir = make_pull_argv("", {});
    DEBUG_EXPECT_FALSE(empty_dir.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(empty_dir.error()),
                    static_cast<int>(GitError::invalid_argument));

    auto newline_dir = make_pull_argv("C:/tmp\nclone", {});
    DEBUG_EXPECT_FALSE(newline_dir.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(newline_dir.error()),
                    static_cast<int>(GitError::invalid_argument));

    auto version = make_version_argv();
    DEBUG_EXPECT_TRUE(version.ok());
    if (version.ok()) {
        DEBUG_EXPECT_EQ(join_argv(version.value()), std::string("--version"));
    }
}

// ============================================================================
// 错误类型与归一化
// ============================================================================

DEBUG_TEST(git_error, to_dswy_mapping) {
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(GitError::success)),
                    static_cast<int>(dswy::error_code::success));
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(GitError::timeout)),
                    static_cast<int>(dswy::error_code::timeout));
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(GitError::nonzero_exit)),
                    static_cast<int>(dswy::error_code::io_error));
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(GitError::destination_exists)),
                    static_cast<int>(dswy::error_code::already_exists));
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(GitError::not_a_repository)),
                    static_cast<int>(dswy::error_code::not_found));
    DEBUG_EXPECT_EQ(static_cast<int>(to_dswy_error(GitError::git_not_found)),
                    static_cast<int>(dswy::error_code::not_found));
    // 旧名别名内联转发到规范名
    DEBUG_EXPECT_EQ(static_cast<int>(to_mylib_error(GitError::timeout)),
                    static_cast<int>(to_dswy_error(GitError::timeout)));
    DEBUG_EXPECT_FALSE(error_message(GitError::success).empty());
    DEBUG_EXPECT_FALSE(error_message(GitError::internal_error).empty());
}

DEBUG_TEST(git_normalize, timeout_exit_and_success) {
    detail::ExecResult timed_out;
    timed_out.timed_out = true;
    timed_out.exit_code = 1;
    auto timeout_result = detail::normalize("clone", timed_out);
    DEBUG_EXPECT_FALSE(timeout_result.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(timeout_result.error()),
                    static_cast<int>(GitError::timeout));

    detail::ExecResult failed;
    failed.exit_code = 128;
    failed.err = "fatal: repository not found";
    auto failed_result = detail::normalize("clone", failed);
    DEBUG_EXPECT_FALSE(failed_result.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(failed_result.error()),
                    static_cast<int>(GitError::nonzero_exit));
    DEBUG_EXPECT_TRUE(failed_result.message().find("退出码 128") != std::string::npos);
    DEBUG_EXPECT_TRUE(failed_result.message().find("repository not found") != std::string::npos);

    detail::ExecResult silent;
    silent.exit_code = 3;
    auto silent_result = detail::normalize("pull", silent);
    DEBUG_EXPECT_FALSE(silent_result.ok());
    DEBUG_EXPECT_TRUE(silent_result.message().find("无输出") != std::string::npos);

    detail::ExecResult ok_value;
    ok_value.exit_code = 0;
    ok_value.out = "Cloning into ...\n";
    auto ok_result = detail::normalize("clone", ok_value);
    DEBUG_EXPECT_TRUE(ok_result.ok());
}

// ============================================================================
// 路径解析（显式 > DSWY_GIT_PATH > PATH）
// ============================================================================

DEBUG_TEST(git_config, validate_executable) {
    DEBUG_EXPECT_FALSE(validate_git_executable("").ok());
    DEBUG_EXPECT_EQ(static_cast<int>(validate_git_executable("").error()),
                    static_cast<int>(GitError::git_path_invalid));

    DEBUG_EXPECT_FALSE(validate_git_executable("X:/no/such/git.exe").ok());

    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_config.validate_executable: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    DEBUG_EXPECT_TRUE(validate_git_executable(self).ok());
}

DEBUG_TEST(git_config, resolve_priority_env_and_explicit) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_config.resolve_priority_env_and_explicit: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // 1) 显式路径优先（存在即成功）
    auto explicit_hit = resolve_git_path(self);
    DEBUG_EXPECT_TRUE(explicit_hit.ok());
    if (explicit_hit.ok()) {
        DEBUG_EXPECT_EQ(explicit_hit.value(), self);
    }

    // 2) 显式路径非法：直接失败不回退
    auto explicit_miss = resolve_git_path("X:/no/such/git.exe");
    DEBUG_EXPECT_FALSE(explicit_miss.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(explicit_miss.error()),
                    static_cast<int>(GitError::git_path_invalid));

    // 3) 环境变量 DSWY_GIT_PATH 覆盖 PATH（测试内设置并还原）
    const std::string saved = get_env_var("DSWY_GIT_PATH");
    set_env_var("DSWY_GIT_PATH", self);
    auto env_hit = resolve_git_path("");
    set_env_var("DSWY_GIT_PATH", saved);
    DEBUG_EXPECT_TRUE(env_hit.ok());
    if (env_hit.ok()) {
        DEBUG_EXPECT_EQ(env_hit.value(), self);
    }

    // 4) 环境变量非法：失败不回退到 PATH
    set_env_var("DSWY_GIT_PATH", "X:/no/such/git.exe");
    auto env_miss = resolve_git_path("");
    set_env_var("DSWY_GIT_PATH", saved);
    DEBUG_EXPECT_FALSE(env_miss.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(env_miss.error()),
                    static_cast<int>(GitError::git_path_invalid));

    // 5) PATH 搜索：命中返回路径，未命中报 git_not_found（不判死本机环境）
    auto path_search = resolve_git_path("");
    if (path_search.ok()) {
        DEBUG_EXPECT_FALSE(path_search.value().empty());
    } else {
        DEBUG_EXPECT_EQ(static_cast<int>(path_search.error()),
                        static_cast<int>(GitError::git_not_found));
    }
}

// ============================================================================
// 门面 + mock 执行器（无 git 环境也可覆盖）
// ============================================================================

DEBUG_TEST(git_client_mock, clone_success_records_argv) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_client_mock.clone_success_records_argv: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    GitClient client = make_mock_client(runner);

    const fs::path dest = unique_root("mock_clone_dest");
    temp_dir_guard guard(dest);

    auto cloned = client.clone("https://example.com/repo.git", detail::path_text::to_utf8(dest));
    DEBUG_EXPECT_TRUE(cloned.ok());
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(1));
    if (!runner->calls.empty()) {
        const fake_runner::call_record& call = runner->calls.front();
        DEBUG_EXPECT_EQ(call.executable, self);
        DEBUG_EXPECT_EQ(join_argv(call.argv),
                        std::string("clone|--|https://example.com/repo.git|") +
                            detail::path_text::to_utf8(dest));
        DEBUG_EXPECT_GT(call.timeout_ms, 0);
        DEBUG_EXPECT_GT(call.max_output_bytes, static_cast<std::size_t>(0));
    }
    // mock 不落盘：目标目录不应被创建
    DEBUG_EXPECT_FALSE(fs::exists(dest));
}

DEBUG_TEST(git_client_mock, clone_failure_maps_error) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_client_mock.clone_failure_maps_error: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    runner->next_result.exit_code = 128;
    runner->next_result.err = "fatal: repository not found";
    GitClient client = make_mock_client(runner);

    const fs::path dest = unique_root("mock_clone_fail");
    temp_dir_guard guard(dest);

    auto cloned = client.clone("https://example.com/missing.git", detail::path_text::to_utf8(dest));
    DEBUG_EXPECT_FALSE(cloned.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(cloned.error()), static_cast<int>(GitError::nonzero_exit));
    DEBUG_EXPECT_TRUE(cloned.message().find("repository not found") != std::string::npos);

    // 超时路径
    runner->next_result = detail::ExecResult{};
    runner->next_result.timed_out = true;
    auto timed = client.clone("https://example.com/missing.git", detail::path_text::to_utf8(dest));
    DEBUG_EXPECT_FALSE(timed.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(timed.error()), static_cast<int>(GitError::timeout));
}

DEBUG_TEST(git_client_mock, clone_destination_conflict_skips_runner) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_client_mock.clone_destination_conflict_skips_runner: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    GitClient client = make_mock_client(runner);

    const fs::path dest = unique_root("mock_clone_conflict");
    temp_dir_guard guard(dest);
    std::error_code ec;
    fs::create_directories(dest, ec);
    DEBUG_ASSERT_TRUE(!ec);
    DEBUG_ASSERT_TRUE(write_text_file(dest / "occupied.txt", "x"));

    auto cloned = client.clone("https://example.com/repo.git", detail::path_text::to_utf8(dest));
    DEBUG_EXPECT_FALSE(cloned.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(cloned.error()),
                    static_cast<int>(GitError::destination_exists));
    // 前置校验拦截：不应启动任何子进程
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(0));
}

DEBUG_TEST(git_client_mock, pull_validates_and_records_argv) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_client_mock.pull_validates_and_records_argv: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    GitClient client = make_mock_client(runner);

    // 非工作区目录：not_a_repository，不启动子进程
    const fs::path plain_dir = unique_root("mock_pull_plain");
    temp_dir_guard plain_guard(plain_dir);
    std::error_code ec;
    fs::create_directories(plain_dir, ec);
    DEBUG_ASSERT_TRUE(!ec);
    auto plain = client.pull(detail::path_text::to_utf8(plain_dir));
    DEBUG_EXPECT_FALSE(plain.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(plain.error()), static_cast<int>(GitError::not_a_repository));
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(0));

    // 含 .git 的目录：正常走执行层
    const fs::path work_dir = unique_root("mock_pull_work");
    temp_dir_guard work_guard(work_dir);
    fs::create_directories(work_dir, ec);
    DEBUG_ASSERT_TRUE(!ec);
    DEBUG_ASSERT_TRUE(write_text_file(work_dir / ".git", "gitdir: fake\n"));
    auto ok_pull = client.pull(detail::path_text::to_utf8(work_dir));
    DEBUG_EXPECT_TRUE(ok_pull.ok());
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(1));
    if (!runner->calls.empty()) {
        DEBUG_EXPECT_EQ(join_argv(runner->calls.front().argv),
                        std::string("-C|") + detail::path_text::to_utf8(work_dir) + "|pull");
    }

    // ff_only 选项
    PullOptions options;
    options.ff_only = true;
    auto ff_pull = client.pull(detail::path_text::to_utf8(work_dir), options);
    DEBUG_EXPECT_TRUE(ff_pull.ok());
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(2));
    if (runner->calls.size() == 2) {
        DEBUG_EXPECT_EQ(join_argv(runner->calls.back().argv),
                        std::string("-C|") + detail::path_text::to_utf8(work_dir) +
                            "|pull|--ff-only");
    }
}

DEBUG_TEST(git_client_mock, version_success_and_failure) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_client_mock.version_success_and_failure: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    GitClient client = make_mock_client(runner);

    runner->next_result.out = "git version 2.51.0.windows.2\n";
    auto version = client.version();
    DEBUG_EXPECT_TRUE(version.ok());
    if (version.ok()) {
        DEBUG_EXPECT_EQ(version.value(), std::string("git version 2.51.0.windows.2"));
    }

    runner->next_result = detail::ExecResult{};
    runner->next_result.exit_code = 1;
    auto broken = client.version();
    DEBUG_EXPECT_FALSE(broken.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(broken.error()), static_cast<int>(GitError::nonzero_exit));
}

// ============================================================================
// 进度回调（mock 注入 + 真实进程输出流）
// ============================================================================

DEBUG_TEST(git_progress, clone_mock_receives_chunks) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_progress.clone_mock_receives_chunks: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    runner->progress_chunks = {"Cloning into ...\n", "Receiving objects: 10%\n",
                               "Receiving objects: 100%\n"};
    GitClient client = make_mock_client(runner);

    const fs::path dest = unique_root("mock_progress_clone");
    temp_dir_guard guard(dest);

    std::vector<std::string> chunks;
    CloneOptions options;
    options.on_progress = [&](const std::string& chunk) { chunks.push_back(chunk); };
    auto cloned = client.clone("https://example.com/repo.git",
                               detail::path_text::to_utf8(dest), options);
    DEBUG_EXPECT_TRUE(cloned.ok());
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(chunks.size(), runner->progress_chunks.size());
    std::string received;
    std::string expected;
    for (const auto& chunk : chunks) {
        received += chunk;
    }
    for (const auto& chunk : runner->progress_chunks) {
        expected += chunk;
    }
    DEBUG_EXPECT_EQ(received, expected);
}

DEBUG_TEST(git_progress, pull_mock_receives_chunks) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_progress.pull_mock_receives_chunks: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    runner->progress_chunks = {"Updating files:  50%\n", "Updating files: 100%\n"};
    GitClient client = make_mock_client(runner);

    const fs::path work_dir = unique_root("mock_progress_pull");
    temp_dir_guard guard(work_dir);
    std::error_code ec;
    fs::create_directories(work_dir, ec);
    DEBUG_ASSERT_TRUE(!ec);
    DEBUG_ASSERT_TRUE(write_text_file(work_dir / ".git", "gitdir: fake\n"));

    std::vector<std::string> chunks;
    PullOptions options;
    options.on_progress = [&](const std::string& chunk) { chunks.push_back(chunk); };
    auto pulled = client.pull(detail::path_text::to_utf8(work_dir), options);
    DEBUG_EXPECT_TRUE(pulled.ok());
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(1));
    DEBUG_EXPECT_EQ(chunks.size(), runner->progress_chunks.size());
    if (!chunks.empty()) {
        DEBUG_EXPECT_EQ(chunks.front(), std::string("Updating files:  50%\n"));
    }
}

DEBUG_TEST(git_progress, no_callback_and_small_output_limit) {
    const std::string self = self_executable_path();
    if (self.empty()) {
        print_skip("git_progress.no_callback_and_small_output_limit: 取不到测试程序自身路径");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    auto runner = std::make_shared<fake_runner>();
    runner->progress_chunks = {"chunk-one\n", "chunk-two\n"};
    GitClient client = make_mock_client(runner);

    const fs::path dest = unique_root("mock_progress_limit");
    temp_dir_guard guard(dest);
    const std::string dest_str = detail::path_text::to_utf8(dest);

    // 未设置回调：行为与旧版一致，不产生任何额外副作用
    auto plain = client.clone("https://example.com/repo.git", dest_str);
    DEBUG_EXPECT_TRUE(plain.ok());
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(1));

    // 输出上限很小且执行器报 output_limit_exceeded：已发出的回调不受影响
    GitConfig config;
    config.git_path = self;
    config.max_output_bytes = 8;
    GitClient small_client(config, runner);
    runner->use_scripted_result = true;
    runner->scripted_result =
        GitResult<detail::ExecResult>::failure(GitError::output_limit_exceeded, "输出超限");
    std::vector<std::string> chunks;
    CloneOptions options;
    options.on_progress = [&](const std::string& chunk) { chunks.push_back(chunk); };
    auto limited = small_client.clone("https://example.com/repo.git", dest_str, options);
    DEBUG_EXPECT_FALSE(limited.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(limited.error()),
                    static_cast<int>(GitError::output_limit_exceeded));
    DEBUG_EXPECT_EQ(chunks.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(runner->calls.size(), static_cast<std::size_t>(2));
    if (runner->calls.size() == 2) {
        DEBUG_EXPECT_EQ(runner->calls.back().max_output_bytes, static_cast<std::size_t>(8));
    }
}

DEBUG_TEST(git_progress, process_runner_streams_stdout_and_stderr) {
    if (!git_available()) {
        print_skip("git_progress.process_runner_streams_stdout_and_stderr: 本机无 git");
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // stdout 逐块回调：max_output_bytes 设为 4 触发截断，已发出的回调仍保留
    std::string stdout_stream;
    detail::ProcessRunner runner;
    auto version = runner.run_with_progress(
        g_git_exe, {"--version"}, 30000, 4,
        [&](const std::string& chunk) { stdout_stream += chunk; });
    DEBUG_EXPECT_TRUE(version.ok() ||
                      static_cast<int>(version.error()) ==
                          static_cast<int>(GitError::output_limit_exceeded));
    DEBUG_EXPECT_TRUE(stdout_stream.find("git version") != std::string::npos);

    // stderr 逐块回调：git 的致命错误输出走 stderr，不依赖 sh.exe 或远端仓库
    const fs::path missing_dir = unique_root("stderr_probe");
    std::string stderr_stream;
    auto bad = runner.run_with_progress(
        g_git_exe, {"-C", detail::path_text::to_utf8(missing_dir), "status"}, 30000,
        64 * 1024, [&](const std::string& chunk) { stderr_stream += chunk; });
    DEBUG_EXPECT_TRUE(stderr_stream.find("fatal:") != std::string::npos);
    if (bad.ok()) {
        DEBUG_EXPECT_TRUE(bad.value().err.find("fatal:") != std::string::npos);
    } else {
        DEBUG_EXPECT_EQ(static_cast<int>(bad.error()),
                        static_cast<int>(GitError::nonzero_exit));
    }
}

// ============================================================================
// 本机 git 夹具（真实 clone/pull，无远端网络）
// ============================================================================

DEBUG_TEST(git_fixture, version_output) {
    if (!git_available()) {
        print_skip("git_fixture.version_output: 本机无 git（PATH/DSWY_GIT_PATH 均未命中）");
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    GitClient client;
    auto version = client.version();
    DEBUG_EXPECT_TRUE(version.ok());
    if (version.ok()) {
        DEBUG_EXPECT_TRUE(version.value().find("git version") == 0);
    }
}

DEBUG_TEST(git_fixture, clone_then_pull_roundtrip) {
    if (!git_available()) {
        print_skip("git_fixture.clone_then_pull_roundtrip: 本机无 git（PATH/DSWY_GIT_PATH 均未命中）");
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    const fs::path root = unique_root("roundtrip");
    temp_dir_guard guard(root);
    const fs::path origin = root / "origin";
    const fs::path dest = root / "clone";
    const std::string origin_str = detail::path_text::to_utf8(origin);
    const std::string dest_str = detail::path_text::to_utf8(dest);

    std::string why;
    const bool origin_ready = make_origin(origin, "readme.txt", "v1\n", &why);
    if (!origin_ready) {
        std::cout << "夹具装配失败: " << why << "\n" << std::flush;
    }
    DEBUG_ASSERT_TRUE(origin_ready);

    GitClient client;
    auto cloned = client.clone(origin_str, dest_str);
    if (!cloned.ok()) {
        std::cout << "clone 失败: " << cloned.error_string() << "\n" << std::flush;
    }
    DEBUG_ASSERT_TRUE(cloned.ok());

    DEBUG_EXPECT_TRUE(fs::exists(dest / ".git"));
    // 行尾不作精确断言（本机 core.autocrlf 可能把 LF 检出为 CRLF）
    DEBUG_EXPECT_TRUE(read_text_file(dest / "readme.txt").find("v1") != std::string::npos);

    // 重复克隆同一目标：前置校验报 destination_exists
    auto again = client.clone(origin_str, dest_str);
    DEBUG_EXPECT_FALSE(again.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(again.error()),
                    static_cast<int>(GitError::destination_exists));

    // origin 追加一次提交后 pull
    DEBUG_ASSERT_TRUE(write_text_file(origin / "second.txt", "v2\n"));
    DEBUG_ASSERT_TRUE(run_git({"-C", origin_str, "add", "."}, &why));
    DEBUG_ASSERT_TRUE(run_git({"-C", origin_str, "-c", "user.email=git_test@example.com", "-c",
                               "user.name=t1_git_test", "commit", "-m", "second"},
                              &why));

    auto pulled = client.pull(dest_str);
    if (!pulled.ok()) {
        std::cout << "pull 失败: " << pulled.error_string() << "\n" << std::flush;
    }
    DEBUG_ASSERT_TRUE(pulled.ok());
    DEBUG_EXPECT_TRUE(fs::exists(dest / "second.txt"));
    DEBUG_EXPECT_TRUE(read_text_file(dest / "second.txt").find("v2") != std::string::npos);

    // ff_only 选项在真实 git 上可执行（已同步，仅快进不产生合并）
    PullOptions ff_options;
    ff_options.ff_only = true;
    auto ff_pull = client.pull(dest_str, ff_options);
    DEBUG_EXPECT_TRUE(ff_pull.ok());
}

DEBUG_TEST(git_fixture, clone_missing_source_reports_nonzero) {
    if (!git_available()) {
        print_skip("git_fixture.clone_missing_source_reports_nonzero: 本机无 git（PATH/DSWY_GIT_PATH 均未命中）");
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    const fs::path root = unique_root("missing_source");
    temp_dir_guard guard(root);

    GitClient client;
    auto cloned = client.clone(detail::path_text::to_utf8(root / "no_such_repo"),
                               detail::path_text::to_utf8(root / "dest"));
    DEBUG_EXPECT_FALSE(cloned.ok());
    DEBUG_EXPECT_EQ(static_cast<int>(cloned.error()), static_cast<int>(GitError::nonzero_exit));
    DEBUG_EXPECT_TRUE(cloned.message().find("退出码") != std::string::npos);
}

} // namespace

// ============================================================================
// 入口：debug::test 运行器
// ============================================================================

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests(config);
    std::cout << "[  SKIPPED ] " << g_skipped
              << " 个用例因环境缺失跳过（本机无 git；不算失败）\n"
              << std::flush;
    return rc;
}
