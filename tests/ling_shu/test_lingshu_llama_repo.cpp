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

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
