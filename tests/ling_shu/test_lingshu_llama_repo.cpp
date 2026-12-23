/// @file test_lingshu_llama_repo.cpp
/// @brief 灵枢 llama.cpp 仓库链路单元测试（debug::test 框架，全程离线不依赖外网）
///
/// 覆盖 T6 质量门的测试项：
/// - GitHub releases 响应解析（2026-12-03 真实 HTTP 录制样例的节选，字段结构未改动）
/// - 403 限速/其他错误的友好报错（人读原因，不崩）
/// - 版本推断：git describe 输出解析（tag / tag-N-gsha / dirty / 空串 / 非版本）
/// - 装/未装状态判定：inspect_llama 对不存在源目录明确报未安装，不崩
/// - llama_run_config 生成：未安装态与已构建态的字段/参数建议
/// - --install llama 判定表：decide_llama_install 纯函数覆盖 skip/build_local/
///   clean_clone_build/clone_build/pull_build 全分支（--update 与 exe 存在性 OR）
///
/// C10：本 TU 不包含任何 JSON 头（JSON 细节封装在 llama_repo_client.cpp 内）。

#include <debug/test.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "llama_repo/llama_repo_client.h"

namespace fs = std::filesystem;

namespace {

// 2026-12-03 22:xx+08 真实 GET https://api.github.com/repos/ggml-org/llama.cpp/releases
// ?per_page=1 的响应节选（去掉 author/uploader 等大段无关字段，保留被测结构）。
const char* k_releases_fixture = R"JSON(
[
  {
    "url": "https://api.github.com/repos/ggml-org/llama.cpp/releases/467899111",
    "html_url": "https://github.com/ggml-org/llama.cpp/releases/tag/b12952",
    "tag_name": "b12952",
    "name": "b12952",
    "draft": false,
    "prerelease": true,
    "created_at": "2026-12-03T06:31:53Z",
    "published_at": "2026-12-03T14:53:52Z",
    "assets": [
      {
        "name": "llama-b12952-bin-win-cpu-x64.zip",
        "size": 25596074,
        "browser_download_url": "https://github.com/ggml-org/llama.cpp/releases/download/b12952/llama-b12952-bin-win-cpu-x64.zip"
      },
      {
        "name": "llama-b12952-bin-ubuntu-x64.tar.gz",
        "size": 23764371,
        "browser_download_url": "https://github.com/ggml-org/llama.cpp/releases/download/b12952/llama-b12952-bin-ubuntu-x64.tar.gz"
      }
    ]
  }
]
)JSON";

// 独立临时目录（不污染仓库树）
fs::path make_test_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

} // namespace

// ==================== GitHub releases 响应解析（录制样例） ====================

DEBUG_TEST(lingshu_llama_repo, parse_releases_fixture) {
    std::vector<lingshu::LlamaRelease> releases;
    DEBUG_ASSERT_TRUE(lingshu::parse_llama_releases(k_releases_fixture, releases));
    DEBUG_EXPECT_EQ(releases.size(), std::size_t(1));
    DEBUG_EXPECT_EQ(releases[0].tag_name, std::string("b12952"));
    DEBUG_EXPECT_EQ(releases[0].name, std::string("b12952"));
    DEBUG_EXPECT_FALSE(releases[0].draft);
    DEBUG_EXPECT_TRUE(releases[0].prerelease);
    DEBUG_EXPECT_EQ(releases[0].published_at, std::string("2026-12-03T14:53:52Z"));
    DEBUG_EXPECT_EQ(releases[0].assets.size(), std::size_t(2));
    DEBUG_EXPECT_EQ(releases[0].assets[0].name, std::string("llama-b12952-bin-win-cpu-x64.zip"));
    DEBUG_EXPECT_EQ(releases[0].assets[0].size, 25596074LL);
    DEBUG_EXPECT_TRUE(releases[0].assets[0].browser_download_url.find("download/b12952/") !=
                      std::string::npos);
}

// 非数组（错误对象）/ 截断 JSON 一律判失败
DEBUG_TEST(lingshu_llama_repo, parse_releases_rejects_errors) {
    std::vector<lingshu::LlamaRelease> out;
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_releases(
        "{\"message\":\"API rate limit exceeded\"}", out));
    DEBUG_EXPECT_TRUE(out.empty());
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_releases("[{\"tag_name\":", out));
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_releases("", out));
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_releases("{}", out));
    // 空数组合法（结果 0 条）
    DEBUG_EXPECT_TRUE(lingshu::parse_llama_releases("[]", out));
    DEBUG_EXPECT_TRUE(out.empty());
}

// 数组中混入非对象项/资产缺字段：跳过非法项但保留合法项
DEBUG_TEST(lingshu_llama_repo, parse_releases_skips_malformed_entries) {
    std::vector<lingshu::LlamaRelease> out;
    DEBUG_EXPECT_TRUE(lingshu::parse_llama_releases(
        "[null, 123, {\"tag_name\":\"b1\",\"assets\":[null,{\"name\":\"a.bin\"}]}]", out));
    DEBUG_EXPECT_EQ(out.size(), std::size_t(1));
    DEBUG_EXPECT_EQ(out[0].tag_name, std::string("b1"));
    DEBUG_EXPECT_EQ(out[0].assets.size(), std::size_t(1));
    DEBUG_EXPECT_EQ(out[0].assets[0].name, std::string("a.bin"));
}

// ==================== GitHub API 友好报错 ====================

DEBUG_TEST(lingshu_llama_repo, github_error_message_403_rate_limit) {
    const std::string msg = lingshu::github_error_message(
        403, "{\"message\":\"API rate limit exceeded for 1.2.3.4.\"}");
    DEBUG_EXPECT_TRUE(msg.find("403") != std::string::npos);
    DEBUG_EXPECT_TRUE(msg.find("限速") != std::string::npos);
    DEBUG_EXPECT_TRUE(msg.find("API rate limit exceeded") != std::string::npos);
    DEBUG_EXPECT_TRUE(msg.find("重试") != std::string::npos);
}

DEBUG_TEST(lingshu_llama_repo, github_error_message_other_status) {
    const std::string msg = lingshu::github_error_message(
        404, "{\"message\":\"Not Found\"}");
    DEBUG_EXPECT_TRUE(msg.find("404") != std::string::npos);
    DEBUG_EXPECT_TRUE(msg.find("Not Found") != std::string::npos);
    // 非 JSON 体也不崩，退化为截断原文
    const std::string plain = lingshu::github_error_message(500, "internal error");
    DEBUG_EXPECT_TRUE(plain.find("internal error") != std::string::npos);
}

// ==================== 版本推断：git describe 输出解析 ====================

DEBUG_TEST(lingshu_llama_repo, parse_git_describe_variants) {
    DEBUG_EXPECT_EQ(lingshu::parse_git_describe_version("b12952"), std::string("b12952"));
    DEBUG_EXPECT_EQ(lingshu::parse_git_describe_version("b12952-3-gabc1234"),
                    std::string("b12952"));
    DEBUG_EXPECT_EQ(lingshu::parse_git_describe_version("v1.2.3-4-gdeadbee"),
                    std::string("v1.2.3"));
    DEBUG_EXPECT_EQ(lingshu::parse_git_describe_version("b12952-dirty"),
                    std::string("b12952"));
    DEBUG_EXPECT_EQ(lingshu::parse_git_describe_version("  b12952\n"),
                    std::string("b12952"));
}

DEBUG_TEST(lingshu_llama_repo, parse_git_describe_invalid) {
    DEBUG_EXPECT_TRUE(lingshu::parse_git_describe_version("").empty());
    DEBUG_EXPECT_TRUE(lingshu::parse_git_describe_version("   \r\n").empty());
    DEBUG_EXPECT_TRUE(lingshu::parse_git_describe_version("master").empty());  // 无数字不猜
}

// ==================== 装/未装状态判定 ====================

DEBUG_TEST(lingshu_llama_repo, inspect_uninstalled_reports_clearly) {
    const fs::path dir = make_test_dir("lingshu_llama_repo_uninstalled");
    // 绕过真实 %TEMP%/lingshu/llama.cpp：本用例只保证对空 exe 目录的推断不崩且
    // 给出明确字段（安装状态取决于本机是否真装过；安装的字段亦须自洽）。
    lingshu::LlamaInstallInfo info;
    // inspect_llama 契约：不访问网络、不改文件系统、不抛异常；直接调用即可
    lingshu::inspect_llama(dir, info);
    DEBUG_EXPECT_FALSE(info.source_dir.empty());
    DEBUG_EXPECT_FALSE(info.bin_dir.empty());
    DEBUG_EXPECT_FALSE(info.build_note.empty());
    if (!info.installed) {
        DEBUG_EXPECT_TRUE(info.version.empty());
        DEBUG_EXPECT_FALSE(info.built);
        DEBUG_EXPECT_TRUE(info.version_source.empty());
    } else {
        DEBUG_EXPECT_FALSE(info.version_source.empty());
    }
}

DEBUG_TEST(lingshu_llama_repo, source_dir_follows_temp_convention) {
    const std::string dir = lingshu::llama_source_dir_utf8();
    DEBUG_EXPECT_TRUE(dir.find("lingshu") != std::string::npos);
    DEBUG_EXPECT_TRUE(dir.find("llama.cpp") != std::string::npos);
    // 绝对路径（Windows 盘符或 POSIX 根）
    DEBUG_EXPECT_TRUE(dir.find(':') != std::string::npos || dir[0] == '/');
}

// ==================== llama_run_config 生成 ====================

DEBUG_TEST(lingshu_llama_repo, run_config_not_installed) {
    lingshu::LlamaInstallInfo info;  // installed=false
    info.bin_dir = "E:/fake/bin";
    const std::string json = lingshu::make_llama_run_config("E:/models/Qwen_Qwen", info);
    DEBUG_EXPECT_TRUE(json.find("not_installed") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("install") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("E:/models/Qwen_Qwen") != std::string::npos);
}

// run_config：suggested_args 已删（用户裁定），字段口径 = status/version/exe/model/note
DEBUG_TEST(lingshu_llama_repo, run_config_built_no_suggested_args) {
    lingshu::LlamaInstallInfo info;
    info.installed = true;
    info.built = true;
    info.version = "b12952";
    info.version_source = "git_describe";
    info.bin_dir = "E:/fake/bin";
    const std::string json = lingshu::make_llama_run_config("E:/models/Qwen_Qwen", info);
    DEBUG_EXPECT_TRUE(json.find("built") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("b12952") != std::string::npos);
    // 新口径：无 suggested_args 字段，无参数建议残留
    DEBUG_EXPECT_TRUE(json.find("suggested_args") == std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("--port 8080") == std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("--ctx-size") == std::string::npos);
    // note 为占位口径
    DEBUG_EXPECT_TRUE(json.find("当前阶段不支持模型运行") != std::string::npos);
    // exe 路径字段保留仍有参考价值
    DEBUG_EXPECT_TRUE(json.find("exe") != std::string::npos);
}

DEBUG_TEST(lingshu_llama_repo, run_config_source_only_no_suggested_args) {
    lingshu::LlamaInstallInfo info;
    info.installed = true;
    info.built = false;  // 源已就位但未构建
    info.version = "b12952";
    info.bin_dir = "E:/fake/bin";
    const std::string json = lingshu::make_llama_run_config("E:/models/M", info);
    DEBUG_EXPECT_TRUE(json.find("source_only") != std::string::npos);
    // 新口径：无 suggested_args 字段，note 为占位文案（未构建提示仍在）
    DEBUG_EXPECT_TRUE(json.find("suggested_args") == std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("当前阶段不支持模型运行") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("未构建") != std::string::npos);
}

// ==================== 完整工作区判定（跳过 pull 的依据） ====================

DEBUG_TEST(lingshu_llama_repo, complete_checkout_requires_git_and_cmakelists) {
    const fs::path dir = make_test_dir("lingshu_llama_repo_complete_checkout");
    // 非目录/空目录：都不完整
    DEBUG_EXPECT_FALSE(lingshu::has_complete_checkout(dir / "nonexistent"));
    DEBUG_EXPECT_FALSE(lingshu::has_complete_checkout(dir));

    // 只有 .git 骨架（半截残目录）：不完整，调用方应先清理再 clone
    const fs::path half = dir / "half";
    fs::create_directories(half / ".git");
    DEBUG_EXPECT_FALSE(lingshu::has_complete_checkout(half));

    // 只有 CMakeLists.txt 无 .git：不完整
    const fs::path only_cmake = dir / "only_cmake";
    fs::create_directories(only_cmake);
    { std::ofstream out(only_cmake / "CMakeLists.txt"); out << "cmake_minimum_required(VERSION 3.10)\n"; }
    DEBUG_EXPECT_FALSE(lingshu::has_complete_checkout(only_cmake));

    // .git + CMakeLists.txt 同时存在：完整工作区，可跳过 pull 直接构建
    const fs::path full = dir / "full";
    fs::create_directories(full / ".git");
    { std::ofstream out(full / "CMakeLists.txt"); out << "cmake_minimum_required(VERSION 3.10)\n"; }
    DEBUG_EXPECT_TRUE(lingshu::has_complete_checkout(full));
}

// ==================== 加速栈探测（注入式，不依赖真机） ====================

DEBUG_TEST(lingshu_llama_repo, gpu_stack_signals_none) {
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(false, false, "", false, false) ==
                      lingshu::GpuStack::none);
}

DEBUG_TEST(lingshu_llama_repo, gpu_stack_signals_cuda) {
    // nvcc / nvidia-smi / CUDA_PATH 任一命中即为 CUDA
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(true, false, "", false, false) ==
                      lingshu::GpuStack::cuda);
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(false, true, "", false, false) ==
                      lingshu::GpuStack::cuda);
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(false, false, "C:/CUDA/v13.2", false, false) ==
                      lingshu::GpuStack::cuda);
}

DEBUG_TEST(lingshu_llama_repo, gpu_stack_signals_rocm) {
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(false, false, "", true, false) ==
                      lingshu::GpuStack::rocm);
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(false, false, "", false, true) ==
                      lingshu::GpuStack::rocm);
}

DEBUG_TEST(lingshu_llama_repo, gpu_stack_signals_cuda_precedes_rocm) {
    // 两者都有时 CUDA 优先（避免双栈同时开导致 cmake 冲突）
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(true, false, "", true, true) ==
                      lingshu::GpuStack::cuda);
    DEBUG_EXPECT_TRUE(lingshu::gpu_stack_from_signals(false, false, "C:/CUDA", true, true) ==
                      lingshu::GpuStack::cuda);
}

// ==================== --install llama 判定表（纯函数） ====================

DEBUG_TEST(lingshu_llama_repo, install_gate_no_update_existing_exe_skips) {
    // 无 --update 且 bin/ 已有产物：零 git/cmake，直接返回已装
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(true, false, true, true) ==
                      lingshu::LlamaInstallAction::skip);
    // 即使源目录半截/缺失，也不影响 skip 判定（bin 产物是刚需口径）
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(true, false, false, true) ==
                      lingshu::LlamaInstallAction::skip);
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(true, false, false, false) ==
                      lingshu::LlamaInstallAction::skip);
}

DEBUG_TEST(lingshu_llama_repo, install_gate_no_update_missing_exe_uses_local_source) {
    // 无 --update、bin/ 无产物：完整仓库直接用本地源码构建（不 pull）
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(false, false, true, true) ==
                      lingshu::LlamaInstallAction::build_local);
    // 半截残目录（有 .git 无 CMakeLists）：清理后 clone 再构建
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(false, false, false, true) ==
                      lingshu::LlamaInstallAction::clean_clone_build);
    // 仓库缺失：clone 后构建
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(false, false, false, false) ==
                      lingshu::LlamaInstallAction::clone_build);
}

DEBUG_TEST(lingshu_llama_repo, install_gate_update_overrides_exe) {
    // 带 --update：即使 bin/ 已有产物也走更新+构建（两触发条件 OR 关系）
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(true, true, true, true) ==
                      lingshu::LlamaInstallAction::pull_build);
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(true, true, false, true) ==
                      lingshu::LlamaInstallAction::clean_clone_build);
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(true, true, false, false) ==
                      lingshu::LlamaInstallAction::clone_build);
    // 无产物 + 带 --update：同样以更新为准
    DEBUG_EXPECT_TRUE(lingshu::decide_llama_install(false, true, true, true) ==
                      lingshu::LlamaInstallAction::pull_build);
}

// ==================== 产物清单纯函数（造假构建树，不跑 cmake/不碰 System32） ====================

namespace {

/// 造一个空文件（父目录不存在则建）；只碰 %TEMP% 下的临时树
void touch_file(const fs::path& p) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary);
    out << "";
}

/// 文件名列表里是否含某个名字
bool has_name(const std::vector<fs::path>& paths, const char* name) {
    for (const fs::path& p : paths) {
        if (p.filename().string() == name) {
            return true;
        }
    }
    return false;
}

/// 字符串集合里是否含某个名字
bool has_string(const std::vector<std::string>& names, const char* name) {
    for (const std::string& n : names) {
        if (n == name) {
            return true;
        }
    }
    return false;
}

/// 环境变量作用域守卫：析构时按原值恢复（原来没有该变量则清空＝移除）
class EnvGuard {
public:
    explicit EnvGuard(const char* name) : name_(name) {
        const char* value = std::getenv(name);
        had_value_ = value != nullptr;
        if (had_value_) {
            old_value_ = value;
        }
    }
    ~EnvGuard() {
        set(name_, had_value_ ? old_value_.c_str() : "");
    }
    EnvGuard(const EnvGuard&) = delete;
    EnvGuard& operator=(const EnvGuard&) = delete;

    /// 写入环境变量（空串表示移除，与 _putenv_s 语义一致）
    static void set(const char* name, const char* value) {
#ifdef _WIN32
        _putenv_s(name, value);
#else
        if (value == nullptr || *value == '\0') {
            unsetenv(name);
        } else {
            setenv(name, value, 1);
        }
#endif
    }

private:
    const char* name_;
    bool had_value_ = false;
    std::string old_value_;
};

/// PATH 分隔符（与实现侧保持一致便于拼测试值）
char path_separator() {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

/// 由若干目录拼一条 PATH 值（测试目录名全 ASCII，path::string 与实现侧 UTF-8 口径一致）
std::string join_path(const std::vector<fs::path>& dirs) {
    std::string text;
    for (const fs::path& dir : dirs) {
        if (!text.empty()) {
            text.push_back(path_separator());
        }
        text += dir.string();
    }
    return text;
}

} // namespace

DEBUG_TEST(lingshu_llama_repo, collect_bin_artifacts_picks_multi_config_dir) {
    const fs::path root = make_test_dir("lingshu_bin_artifacts_test_multi");
    const fs::path build = root / "build";
    // VS 多配置口径：build/bin/Release 下 exe + 运行库 + 无关文件（llava/readme 不该被收）
    const fs::path out_dir = build / "bin" / "Release";
    touch_file(out_dir / "llama-server.exe");
    touch_file(out_dir / "llama-server-impl.dll");
    touch_file(out_dir / "ggml-base.dll");
    touch_file(out_dir / "ggml-cpu.dll");
    touch_file(out_dir / "llama.dll");
    touch_file(out_dir / "llama-common.dll");
    touch_file(out_dir / "mtmd.dll");
    touch_file(out_dir / "llava.dll");
    touch_file(out_dir / "readme.txt");
    // 同时造 build/llama-server.exe：多配置目录优先，根目录这份不应被选中
    touch_file(build / "llama-server.exe");

    const lingshu::LlamaBinArtifacts artifacts = lingshu::collect_bin_artifacts(build);
    DEBUG_EXPECT_EQ(artifacts.output_dir, out_dir);
    DEBUG_EXPECT_EQ(artifacts.executables.size(), std::size_t(1));
    if (artifacts.executables.size() == 1) {
        DEBUG_EXPECT_EQ(artifacts.executables[0].filename().string(),
                        std::string("llama-server.exe"));
    }
    // 运行时 DLL：llama*/ggml*/mtmd* 全收，llava.dll 与 readme.txt 排除
    DEBUG_EXPECT_EQ(artifacts.runtime_dlls.size(), std::size_t(6));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "ggml-base.dll"));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "ggml-cpu.dll"));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "llama.dll"));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "llama-common.dll"));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "mtmd.dll"));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "llama-server-impl.dll"));
    DEBUG_EXPECT_FALSE(has_name(artifacts.runtime_dlls, "llava.dll"));
    DEBUG_EXPECT_FALSE(has_name(artifacts.runtime_dlls, "readme.txt"));
    // 按文件名升序（清单可复现）
    bool sorted = true;
    for (std::size_t i = 1; i < artifacts.runtime_dlls.size(); ++i) {
        if (artifacts.runtime_dlls[i - 1].filename().string() >
            artifacts.runtime_dlls[i].filename().string()) {
            sorted = false;
            break;
        }
    }
    DEBUG_EXPECT_TRUE(sorted);
}

DEBUG_TEST(lingshu_llama_repo, collect_bin_artifacts_falls_back) {
    const fs::path root = make_test_dir("lingshu_bin_artifacts_test_fallback");
    const fs::path build = root / "build";
    fs::create_directories(build);
    // 只有 build 根目录有 exe：命中 build
    touch_file(build / "llama-server.exe");
    lingshu::LlamaBinArtifacts artifacts = lingshu::collect_bin_artifacts(build);
    DEBUG_EXPECT_EQ(artifacts.output_dir, build);
    DEBUG_EXPECT_EQ(artifacts.executables.size(), std::size_t(1));
    // 再造 build/Release/llama-server.exe：命中更靠前的 build/Release
    touch_file(build / "Release" / "llama-server.exe");
    artifacts = lingshu::collect_bin_artifacts(build);
    DEBUG_EXPECT_EQ(artifacts.output_dir, build / "Release");
    DEBUG_EXPECT_EQ(artifacts.executables.size(), std::size_t(1));
}

DEBUG_TEST(lingshu_llama_repo, collect_bin_artifacts_empty_when_absent) {
    const fs::path root = make_test_dir("lingshu_bin_artifacts_test_absent");
    const fs::path build = root / "build";
    fs::create_directories(build);
    // 空构建树：三个容器全空、output_dir 为空（调用方据此报"产物未找到"）
    const lingshu::LlamaBinArtifacts artifacts = lingshu::collect_bin_artifacts(build);
    DEBUG_EXPECT_TRUE(artifacts.executables.empty());
    DEBUG_EXPECT_TRUE(artifacts.runtime_dlls.empty());
    DEBUG_EXPECT_TRUE(artifacts.output_dir.empty());
    // 目录本身不存在也不抛、同样全空
    const lingshu::LlamaBinArtifacts missing = lingshu::collect_bin_artifacts(root / "nope");
    DEBUG_EXPECT_TRUE(missing.executables.empty());
    DEBUG_EXPECT_TRUE(missing.runtime_dlls.empty());
    DEBUG_EXPECT_TRUE(missing.output_dir.empty());
}

DEBUG_TEST(lingshu_llama_repo, missing_required_runtime_dlls_reports_absent) {
    const fs::path root = make_test_dir("lingshu_bin_artifacts_test_missing");
    const fs::path bin = root / "bin";
    fs::create_directories(bin);
    touch_file(bin / "llama-server.exe");
    touch_file(bin / "ggml-base.dll");  // 只放 1/5
    std::vector<std::string> missing = lingshu::missing_required_runtime_dlls(bin);
    // 不依赖顺序：比集合大小 + 成员
    DEBUG_EXPECT_EQ(missing.size(), std::size_t(4));
    DEBUG_EXPECT_TRUE(has_string(missing, "ggml.dll"));
    DEBUG_EXPECT_TRUE(has_string(missing, "llama-common.dll"));
    DEBUG_EXPECT_TRUE(has_string(missing, "llama.dll"));
    DEBUG_EXPECT_TRUE(has_string(missing, "mtmd.dll"));
    DEBUG_EXPECT_FALSE(has_string(missing, "ggml-base.dll"));

    // 五个必需 DLL 都放齐：返回空
    touch_file(bin / "ggml.dll");
    touch_file(bin / "llama-common.dll");
    touch_file(bin / "llama.dll");
    touch_file(bin / "mtmd.dll");
    DEBUG_EXPECT_TRUE(lingshu::missing_required_runtime_dlls(bin).empty());

    // bin/ 无 exe（未安装）：原样返回全集 5 个，调用方按需过滤
    const fs::path empty_bin = root / "empty_bin";
    fs::create_directories(empty_bin);
    const std::vector<std::string> all = lingshu::missing_required_runtime_dlls(empty_bin);
    DEBUG_EXPECT_EQ(all.size(), std::size_t(5));
    DEBUG_EXPECT_TRUE(has_string(all, "ggml-base.dll"));
}

DEBUG_TEST(lingshu_llama_repo, collect_vc_runtime_dlls_from_seed) {
    const fs::path root = make_test_dir("lingshu_bin_artifacts_test_vc");
    const fs::path seed = root / "seed";
    fs::create_directories(seed);
    // seed_dir 内已有运行库（部分生成器就地放一份）：优先复用，不扫工具链
    touch_file(seed / "MSVCP140.dll");
    touch_file(seed / "VCRUNTIME140.dll");
    touch_file(seed / "llama.dll");  // 非 VC 运行库，不该混进来
    const std::vector<fs::path> found = lingshu::collect_vc_runtime_dlls(seed);
    DEBUG_EXPECT_EQ(found.size(), std::size_t(2));
    DEBUG_EXPECT_TRUE(has_name(found, "MSVCP140.dll"));
    DEBUG_EXPECT_TRUE(has_name(found, "VCRUNTIME140.dll"));

    // 空 seed、无工具链环境、PATH 为空：返回空且不抛（绝不去 System32 取系统 DLL）
    const fs::path empty_seed = root / "empty_seed";
    fs::create_directories(empty_seed);
    const bool has_redist_env = std::getenv("VCToolsRedistDir") != nullptr;
    const bool has_install_env = std::getenv("VCToolsInstallDir") != nullptr;
    {
        // PATH 也清空，隔离本机工具链（该来源由下面单独的用例覆盖）
        EnvGuard path_guard("PATH");
        EnvGuard::set("PATH", "");
        const std::vector<fs::path> none = lingshu::collect_vc_runtime_dlls(empty_seed);
        if (!has_redist_env && !has_install_env) {
            // 无工具链环境时唯一合法结果就是空（系统目录不可作为来源）
            DEBUG_EXPECT_TRUE(none.empty());
        } else {
            // 有工具链环境时允许命中 redist，但只允许 VC 运行库名
            bool only_vc = true;
            for (const fs::path& p : none) {
                const std::string name = p.filename().string();
                if (name.find("msvcp140") == std::string::npos &&
                    name.find("vcruntime140") == std::string::npos) {
                    only_vc = false;
                    break;
                }
            }
            DEBUG_EXPECT_TRUE(only_vc);
        }
        // 目录不存在也不抛、返回空（PATH 仍为空，隔离本机工具链）
        DEBUG_EXPECT_TRUE(lingshu::collect_vc_runtime_dlls(root / "nope").empty());
    }
}

DEBUG_TEST(lingshu_llama_repo, collect_vc_runtime_dlls_from_path) {
    const fs::path root = make_test_dir("lingshu_bin_artifacts_test_vc_path");
    const fs::path seed = root / "seed";
    fs::create_directories(seed);
    // 无工具链环境变量：本用例只验证 PATH 这一路来源
    EnvGuard redist_guard("VCToolsRedistDir");
    EnvGuard install_guard("VCToolsInstallDir");
    EnvGuard path_guard("PATH");
    EnvGuard::set("VCToolsRedistDir", "");
    EnvGuard::set("VCToolsInstallDir", "");

    // 工具链形态目录（模拟 VC/Tools/MSVC/<ver>/bin/Hostx64/x64）与一个普通的软件目录，
    // 两边都放 VC 运行库：工具链目录命中优先，普通目录只作替补。
    const fs::path toolchain_dir = root / "VC" / "Tools" / "MSVC" / "14.44.35207" / "bin" /
                                   "Hostx64" / "x64";
    const fs::path other_dir = root / "some_app";
    fs::create_directories(toolchain_dir);
    fs::create_directories(other_dir);
    touch_file(toolchain_dir / "VCRUNTIME140.dll");
    touch_file(toolchain_dir / "VCRUNTIME140_1.dll");
    touch_file(toolchain_dir / "MSVCP140.dll");
    touch_file(toolchain_dir / "llama.dll");  // 非 VC 名，不该被收
    touch_file(other_dir / "vcruntime140_1.dll");
    touch_file(other_dir / "libfoo.dll");

    // PATH 里工具链目录排在普通目录之后，仍应优先取工具链那份
    EnvGuard::set("PATH", join_path({other_dir, toolchain_dir}).c_str());
    const std::vector<fs::path> found = lingshu::collect_vc_runtime_dlls(seed);
    DEBUG_EXPECT_EQ(found.size(), std::size_t(3));
    DEBUG_EXPECT_TRUE(has_name(found, "VCRUNTIME140.dll"));
    DEBUG_EXPECT_TRUE(has_name(found, "VCRUNTIME140_1.dll"));
    DEBUG_EXPECT_TRUE(has_name(found, "MSVCP140.dll"));
    DEBUG_EXPECT_FALSE(has_name(found, "llama.dll"));
    DEBUG_EXPECT_FALSE(has_name(found, "libfoo.dll"));
    // 命中项必须来自工具链目录而不是替补目录（同名按小写去重后只留一份）
    bool from_toolchain = false;
    for (const fs::path& p : found) {
        if (p.parent_path() == toolchain_dir) {
            from_toolchain = true;
            break;
        }
    }
    DEBUG_EXPECT_TRUE(from_toolchain);

    // 只有普通目录（无工具链）时也允许命中，但仅限 VC 运行库名
    EnvGuard::set("PATH", join_path({other_dir}).c_str());
    const std::vector<fs::path> fallback = lingshu::collect_vc_runtime_dlls(seed);
    DEBUG_EXPECT_EQ(fallback.size(), std::size_t(1));
    DEBUG_EXPECT_TRUE(has_name(fallback, "vcruntime140_1.dll"));

    // PATH 条目带引号与空白也应正确解析（PATH 值常见 "C:\...";D:\... 混排）
    EnvGuard::set("PATH", (std::string("\"") + toolchain_dir.string() + "\";  ").c_str());
    const std::vector<fs::path> quoted = lingshu::collect_vc_runtime_dlls(seed);
    DEBUG_EXPECT_EQ(quoted.size(), std::size_t(3));

    // PATH 全空：仍返回空，不抛
    EnvGuard::set("PATH", "");
    DEBUG_EXPECT_TRUE(lingshu::collect_vc_runtime_dlls(seed).empty());
}

/// 纯函数直测：系统目录判定（造假树，绝不碰真实 System32）
DEBUG_TEST(lingshu_llama_repo, is_system_dll_dir_excludes_system_tree) {
    const fs::path root = make_test_dir("lingshu_sysdir_test");
    const fs::path fake_windows = root / "fake_windows";
    const fs::path system32 = fake_windows / "System32";
    const fs::path wbem = system32 / "Wbem";
    const fs::path ps = system32 / "WindowsPowerShell" / "v1.0";
    const fs::path ordinary = root / "third_party_app";
    fs::create_directories(system32);
    fs::create_directories(wbem);
    fs::create_directories(ps);
    fs::create_directories(ordinary);

    // 系统根本身与其下各级目录都判为系统目录
    DEBUG_EXPECT_TRUE(lingshu::is_system_dll_dir(fake_windows, fake_windows));
    DEBUG_EXPECT_TRUE(lingshu::is_system_dll_dir(system32, fake_windows));
    DEBUG_EXPECT_TRUE(lingshu::is_system_dll_dir(wbem, fake_windows));
    DEBUG_EXPECT_TRUE(lingshu::is_system_dll_dir(ps, fake_windows));
    // 大小写不敏感（Windows 路径语义）
    const fs::path upper = root / "FAKE_WINDOWS" / "SYSTEM32";
    DEBUG_EXPECT_TRUE(lingshu::is_system_dll_dir(upper, fake_windows));
    // 尾部反斜杠/点段差异不影响判定
    DEBUG_EXPECT_TRUE(lingshu::is_system_dll_dir(system32 / ".", fake_windows));
    // 普通第三方目录不是系统目录
    DEBUG_EXPECT_FALSE(lingshu::is_system_dll_dir(ordinary, fake_windows));
    // 前缀相同的兄弟目录不得被误判（Windows2 不是 Windows 之下）
    const fs::path sibling = root / "fake_windows2" / "System32";
    fs::create_directories(sibling);
    DEBUG_EXPECT_FALSE(lingshu::is_system_dll_dir(sibling, fake_windows));
    // 参数缺失时宁放行不误杀
    DEBUG_EXPECT_FALSE(lingshu::is_system_dll_dir(fs::path(), fake_windows));
    DEBUG_EXPECT_FALSE(lingshu::is_system_dll_dir(system32, fs::path()));
}

/// PATH 收集链：系统目录必须被排除（造假 SystemRoot 指向临时树，不读真实系统文件）
DEBUG_TEST(lingshu_llama_repo, collect_vc_runtime_dlls_excludes_system_dirs) {
    const fs::path root = make_test_dir("lingshu_vc_path_sysdir");
    const fs::path seed = root / "seed";
    fs::create_directories(seed);
    EnvGuard redist_guard("VCToolsRedistDir");
    EnvGuard install_guard("VCToolsInstallDir");
    EnvGuard path_guard("PATH");
    EnvGuard root_guard("SystemRoot");
    EnvGuard windir_guard("windir");
    EnvGuard::set("VCToolsRedistDir", "");
    EnvGuard::set("VCToolsInstallDir", "");

    const fs::path fake_windows = root / "fake_windows";
    const fs::path system32 = fake_windows / "System32";
    const fs::path third_party = root / "third_party_app";
    fs::create_directories(system32);
    fs::create_directories(third_party);
    // 系统目录里放一批"系统 DLL"（全是造假空文件）
    touch_file(system32 / "vcruntime140_1.dll");
    touch_file(system32 / "msvcp140.dll");
    touch_file(third_party / "vcruntime140_1.dll");

    EnvGuard::set("SystemRoot", fake_windows.string().c_str());
    EnvGuard::set("windir", fake_windows.string().c_str());

    // 1) PATH 只有系统目录：必须返回空，绝不把系统 DLL 当运行库来源
    EnvGuard::set("PATH", join_path({system32}).c_str());
    DEBUG_EXPECT_TRUE(lingshu::collect_vc_runtime_dlls(seed).empty());

    // 2) PATH = 系统目录 + 普通第三方目录：只取第三方目录那一份
    EnvGuard::set("PATH", join_path({system32, third_party}).c_str());
    const std::vector<fs::path> found = lingshu::collect_vc_runtime_dlls(seed);
    DEBUG_EXPECT_EQ(found.size(), std::size_t(1));
    DEBUG_EXPECT_TRUE(has_name(found, "vcruntime140_1.dll"));
    for (const fs::path& p : found) {
        DEBUG_EXPECT_TRUE(p.parent_path() == third_party);
    }

    // 3) PATH 里只有 %SystemRoot% 之下的深层系统目录（WindowsPowerShell）：仍返回空
    const fs::path ps_dir = system32 / "WindowsPowerShell" / "v1.0";
    fs::create_directories(ps_dir);
    touch_file(ps_dir / "msvcp140.dll");
    EnvGuard::set("PATH", join_path({ps_dir}).c_str());
    DEBUG_EXPECT_TRUE(lingshu::collect_vc_runtime_dlls(seed).empty());
}

// ==================== T3 后端解析、cmake 开关与 token 剥离（纯函数） ====================

DEBUG_TEST(lingshu_llama_repo, resolve_backend_from_config_values) {
    using lingshu::LlamaBuildBackend;
    DEBUG_EXPECT_TRUE(lingshu::resolve_llama_build_backend("auto") == LlamaBuildBackend::auto_detect);
    DEBUG_EXPECT_TRUE(lingshu::resolve_llama_build_backend("cuda") == LlamaBuildBackend::cuda);
    DEBUG_EXPECT_TRUE(lingshu::resolve_llama_build_backend("rocm") == LlamaBuildBackend::rocm);
    DEBUG_EXPECT_TRUE(lingshu::resolve_llama_build_backend("vk") == LlamaBuildBackend::vulkan);
    DEBUG_EXPECT_TRUE(lingshu::resolve_llama_build_backend("cpu") == LlamaBuildBackend::cpu);
    DEBUG_EXPECT_TRUE(lingshu::resolve_llama_build_backend("metal") == LlamaBuildBackend::auto_detect);
}

DEBUG_TEST(lingshu_llama_repo, backend_name_mappings) {
    using lingshu::LlamaBuildBackend;
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_config_value(LlamaBuildBackend::auto_detect), "auto");
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_config_value(LlamaBuildBackend::vulkan), "vk");
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_token(LlamaBuildBackend::vulkan), "--vk");
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_token(LlamaBuildBackend::auto_detect), "");
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_dir_name(LlamaBuildBackend::cuda), "cuda");
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_dir_name(LlamaBuildBackend::rocm), "rocm");
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_dir_name(LlamaBuildBackend::vulkan), "vk");
    DEBUG_EXPECT_STREQ(lingshu::llama_backend_dir_name(LlamaBuildBackend::cpu), "cpu");
    DEBUG_EXPECT_EQ(lingshu::llama_build_dir_name(LlamaBuildBackend::vulkan), std::string("build_vk"));
    DEBUG_EXPECT_EQ(lingshu::llama_build_dir_name(LlamaBuildBackend::cpu), std::string("build_cpu"));
}

DEBUG_TEST(lingshu_llama_repo, cmake_args_auto_keeps_legacy_regression) {
    using lingshu::LlamaBuildBackend;
    const std::vector<std::string> cuda_args =
        lingshu::cmake_args_for_backend(LlamaBuildBackend::auto_detect, lingshu::GpuStack::cuda);
    const std::vector<std::string> rocm_args =
        lingshu::cmake_args_for_backend(LlamaBuildBackend::auto_detect, lingshu::GpuStack::rocm);
    DEBUG_EXPECT_EQ(cuda_args.size(), std::size_t(1));
    DEBUG_EXPECT_STREQ(cuda_args.empty() ? "" : cuda_args[0].c_str(), "-DGGML_CUDA=ON");
    DEBUG_EXPECT_EQ(rocm_args.size(), std::size_t(1));
    DEBUG_EXPECT_STREQ(rocm_args.empty() ? "" : rocm_args[0].c_str(), "-DGGML_HIP=ON");
    DEBUG_EXPECT_TRUE(lingshu::cmake_args_for_backend(LlamaBuildBackend::auto_detect,
                                                      lingshu::GpuStack::none).empty());
}

DEBUG_TEST(lingshu_llama_repo, cmake_args_forced_switch_off_others) {
    using lingshu::LlamaBuildBackend;
    const std::vector<std::string> cuda_args =
        lingshu::cmake_args_for_backend(LlamaBuildBackend::cuda, lingshu::GpuStack::none);
    const std::vector<std::string> rocm_args =
        lingshu::cmake_args_for_backend(LlamaBuildBackend::rocm, lingshu::GpuStack::cuda);
    const std::vector<std::string> vk_args =
        lingshu::cmake_args_for_backend(LlamaBuildBackend::vulkan, lingshu::GpuStack::cuda);
    const std::vector<std::string> cpu_args =
        lingshu::cmake_args_for_backend(LlamaBuildBackend::cpu, lingshu::GpuStack::rocm);
    auto expect_args = [](const std::vector<std::string>& got,
                          const char* a, const char* b, const char* c) {
        DEBUG_EXPECT_EQ(got.size(), std::size_t(3));
        if (got.size() == 3) {
            DEBUG_EXPECT_STREQ(got[0].c_str(), a);
            DEBUG_EXPECT_STREQ(got[1].c_str(), b);
            DEBUG_EXPECT_STREQ(got[2].c_str(), c);
        }
    };
    expect_args(cuda_args, "-DGGML_CUDA=ON", "-DGGML_HIP=OFF", "-DGGML_VULKAN=OFF");
    expect_args(rocm_args, "-DGGML_HIP=ON", "-DGGML_CUDA=OFF", "-DGGML_VULKAN=OFF");
    expect_args(vk_args, "-DGGML_VULKAN=ON", "-DGGML_CUDA=OFF", "-DGGML_HIP=OFF");
    expect_args(cpu_args, "-DGGML_CUDA=OFF", "-DGGML_HIP=OFF", "-DGGML_VULKAN=OFF");
}

DEBUG_TEST(lingshu_llama_repo, effective_exe_exists_forced_backend_never_skips) {
    using lingshu::LlamaBuildBackend;
    DEBUG_EXPECT_TRUE(lingshu::effective_llama_exe_exists(true, LlamaBuildBackend::auto_detect));
    DEBUG_EXPECT_FALSE(lingshu::effective_llama_exe_exists(true, LlamaBuildBackend::cuda));
    DEBUG_EXPECT_FALSE(lingshu::effective_llama_exe_exists(true, LlamaBuildBackend::vulkan));
    DEBUG_EXPECT_FALSE(lingshu::effective_llama_exe_exists(true, LlamaBuildBackend::cpu));
    DEBUG_EXPECT_FALSE(lingshu::effective_llama_exe_exists(false, LlamaBuildBackend::auto_detect));
}

DEBUG_TEST(lingshu_llama_repo, parse_install_tokens_order_and_backend) {
    using lingshu::LlamaBuildBackend;
    std::vector<std::string> args = {"llama", "--update", "--vk"};
    lingshu::LlamaInstallTokens tokens;
    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::parse_llama_install_tokens(args, tokens, error));
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(tokens.allow_update);
    DEBUG_EXPECT_TRUE(tokens.backend_explicit);
    DEBUG_EXPECT_TRUE(tokens.backend == LlamaBuildBackend::vulkan);
    DEBUG_EXPECT_EQ(args.size(), std::size_t(1));
    DEBUG_EXPECT_STREQ(args[0].c_str(), "llama");

    args = {"llama", "--cpu"};
    DEBUG_EXPECT_TRUE(lingshu::parse_llama_install_tokens(args, tokens, error));
    DEBUG_EXPECT_FALSE(tokens.allow_update);
    DEBUG_EXPECT_TRUE(tokens.backend == LlamaBuildBackend::cpu);
    args = {"llama", "--update"};
    DEBUG_EXPECT_TRUE(lingshu::parse_llama_install_tokens(args, tokens, error));
    DEBUG_EXPECT_TRUE(tokens.allow_update);
    DEBUG_EXPECT_FALSE(tokens.backend_explicit);
}

DEBUG_TEST(lingshu_llama_repo, parse_install_tokens_rejects_invalid_tails) {
    lingshu::LlamaInstallTokens tokens;
    std::string error;
    std::vector<std::string> conflict = {"llama", "--vk", "--cpu"};
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_install_tokens(conflict, tokens, error));
    DEBUG_EXPECT_FALSE(error.empty());
    std::vector<std::string> duplicated = {"llama", "--cuda", "--cuda"};
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_install_tokens(duplicated, tokens, error));
    std::vector<std::string> twice = {"llama", "--update", "--update"};
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_install_tokens(twice, tokens, error));
    std::vector<std::string> unknown = {"llama", "--force"};
    DEBUG_EXPECT_FALSE(lingshu::parse_llama_install_tokens(unknown, tokens, error));
    DEBUG_EXPECT_TRUE(error.find("--force") != std::string::npos);
}

DEBUG_TEST(lingshu_llama_repo, parse_git_download_progress_lines) {
    lingshu::task::DownloadProgress progress;
    DEBUG_EXPECT_TRUE(lingshu::parse_git_download_progress_line(
        "Receiving objects: 100% (2156/2156), 12.50 MiB | 2.00 MiB/s, done.", progress));
    DEBUG_EXPECT_EQ(progress.percent, 100);
    DEBUG_EXPECT_EQ(progress.files_done, 2156);
    DEBUG_EXPECT_EQ(progress.files_total, 2156);
    DEBUG_EXPECT_EQ(progress.bytes_received, 12LL * 1024 * 1024 + 512 * 1024);
    DEBUG_EXPECT_EQ(progress.bytes_total, -1);
    lingshu::task::DownloadProgress deltas;
    DEBUG_EXPECT_TRUE(lingshu::parse_git_download_progress_line(
        "Resolving deltas: 100% (800/800), completed with 120 local objects.", deltas));
    DEBUG_EXPECT_EQ(deltas.files_done, 800);
    DEBUG_EXPECT_EQ(deltas.percent, 100);
    DEBUG_EXPECT_EQ(deltas.bytes_received, -1);
    DEBUG_EXPECT_FALSE(lingshu::parse_git_download_progress_line("hint: using git", deltas));
}

// ggml-vulkan.dll 属 ggml* 变体，须与 ggml-cpu / ggml-cuda 一样被运行时 DLL 清单收录
DEBUG_TEST(lingshu_llama_repo, collect_bin_artifacts_includes_ggml_vulkan) {
    const fs::path root = make_test_dir("lingshu_bin_artifacts_test_vulkan");
    const fs::path out_dir = root / "build_vk" / "bin" / "Release";
    touch_file(out_dir / "llama-server.exe");
    touch_file(out_dir / "ggml-vulkan.dll");
    touch_file(out_dir / "ggml-base.dll");
    const lingshu::LlamaBinArtifacts artifacts = lingshu::collect_bin_artifacts(root / "build_vk");
    DEBUG_EXPECT_EQ(artifacts.executables.size(), std::size_t(1));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "ggml-vulkan.dll"));
    DEBUG_EXPECT_TRUE(has_name(artifacts.runtime_dlls, "ggml-base.dll"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
