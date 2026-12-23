/// @file test_lingshu_model_config.cpp
/// @brief 每模型运行参数分目录读写测试（debug::test 框架，T1 模型参数分目录迁移）
///
/// 覆盖 T1 验收面：
/// - 两级（发布者/模型）与一级（裸名）路径拼装 + README.md 路径
/// - 目录或 params.json 缺失读内置默认且不写盘
/// - 写侧自动建目录、先写内置默认再合并 k=v、二次写入不丢键
/// - 键面外键与非法值拒绝写入（复用 config 层校验口径）
/// - 旧 config.json 的运行参数键不迁移、不读取（C4），全局键照常生效
/// - write_config_pairs 对运行参数键报错并提示带 model=
/// - 损坏 params.json 回默认并记告警（C10 不抛不崩）
///
/// C10：本 TU 不包含任何 JSON 头（JSON 细节封装在 model_config.cpp 内）。
/// 测试目录用 temp_directory_path 下的独立目录，不污染 exe 目录与仓库树。

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "commands/runtime_params.h"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"

namespace fs = std::filesystem;

namespace {

// 清空并重建独立临时目录（每次用例从干净状态开始）
fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / fs::path(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// 直接写文本文件（构造旧 config.json 与损坏 params.json）
void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

// 读回整个文本文件（键面断言用）
std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

// 路径拼装的期望值：与实现同一构造通道（path_from_utf8），避免平台分隔符差异
// 参数根固定多套一层 model（用户裁定），故期望值也带这一层
fs::path expected_params_file(const fs::path& exe_dir, const std::string& rel_file) {
    return exe_dir / lingshu::path_from_utf8("config") /
           lingshu::path_from_utf8("model") / lingshu::path_from_utf8(rel_file);
}

// 反斜杠归一：实现按段追加用平台分隔符，期望值按整串构造保留斜杠，
// 比较前统一成斜杠，只比对结构不比对分隔符写法
std::string norm_separators(std::string text) {
    for (char& c : text) {
        if (c == '\\') {
            c = '/';
        }
    }
    return text;
}

} // namespace

// 两级与一级路径拼装：相对名逐字精确，文件与 README 路径落在同目录
DEBUG_TEST(lingshu_model_config, path_assembly_two_level_and_one_level) {
    const fs::path dir = make_test_dir("lingshu_model_config_path");

    // 两级名展开两级目录（LM Studio hub/models 同构）
    DEBUG_EXPECT_EQ(lingshu::model_params_relative_dir("Qwen/Qwen2.5-7B-Instruct"),
                    std::string("Qwen/Qwen2.5-7B-Instruct"));
    DEBUG_EXPECT_EQ(
        norm_separators(
            lingshu::to_utf8(lingshu::model_params_file(dir, "Qwen/Qwen2.5-7B-Instruct"))),
        norm_separators(lingshu::to_utf8(
            expected_params_file(dir, "Qwen/Qwen2.5-7B-Instruct/params.json"))));
    DEBUG_EXPECT_EQ(
        norm_separators(
            lingshu::to_utf8(lingshu::model_params_dir(dir, "Qwen/Qwen2.5-7B-Instruct"))),
        norm_separators(
            lingshu::to_utf8(expected_params_file(dir, "Qwen/Qwen2.5-7B-Instruct"))));

    // 一级（裸名）展开单级目录
    DEBUG_EXPECT_EQ(lingshu::model_params_relative_dir("my-local-model"),
                    std::string("my-local-model"));
    DEBUG_EXPECT_EQ(
        norm_separators(lingshu::to_utf8(lingshu::model_params_file(dir, "my-local-model"))),
        norm_separators(
            lingshu::to_utf8(expected_params_file(dir, "my-local-model/params.json"))));

    // 同目录 README.md（内容回写归后续任务，本任务只提供路径）
    DEBUG_EXPECT_EQ(
        norm_separators(lingshu::to_utf8(lingshu::model_readme_file(dir, "my-local-model"))),
        norm_separators(
            lingshu::to_utf8(expected_params_file(dir, "my-local-model/README.md"))));

    // 畸形模型名：相对名为空、路径为空（不落盘、不逃出参数根）
    DEBUG_EXPECT_TRUE(lingshu::model_params_relative_dir("").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_params_relative_dir(".").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_params_relative_dir("..").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_params_relative_dir("a//b").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_params_relative_dir("a/b/c").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_params_relative_dir("/abs").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_params_file(dir, "").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_params_file(dir, "..").empty());
    DEBUG_EXPECT_TRUE(lingshu::model_readme_file(dir, "a/b/c").empty());
}

// 目录或 params.json 缺失：读内置默认值，不写盘、不记告警
DEBUG_TEST(lingshu_model_config, missing_dir_reads_defaults_and_writes_nothing) {
    const fs::path dir = make_test_dir("lingshu_model_config_missing");

    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "Qwen/Qwen2.5-7B-Instruct", warnings);

    // 11 键内置默认：9 运行参数 + 2 预算（0 = 不设限）
    DEBUG_EXPECT_EQ(params.size(), static_cast<std::size_t>(11));
    for (const auto& entry : lingshu::runtime_param_defaults()) {
        DEBUG_EXPECT_EQ(params.at(entry.first), entry.second);
    }
    DEBUG_EXPECT_EQ(params.at("kv_cache_budget_bytes"), std::string("0"));
    DEBUG_EXPECT_EQ(params.at("context_budget_tokens"), std::string("0"));
    DEBUG_EXPECT_TRUE(warnings.empty());
    // 读侧绝不生成目录或文件
    DEBUG_EXPECT_TRUE(!fs::exists(dir / lingshu::path_from_utf8("config")));
    DEBUG_EXPECT_TRUE(
        !fs::exists(lingshu::model_params_file(dir, "Qwen/Qwen2.5-7B-Instruct")));

    // 无模型上下文（空名 / 畸形名）同样回默认值
    std::vector<std::string> empty_warnings;
    const std::map<std::string, std::string> no_model =
        lingshu::load_model_params(dir, "", empty_warnings);
    DEBUG_EXPECT_EQ(no_model.size(), static_cast<std::size_t>(11));
    DEBUG_EXPECT_EQ(no_model.at("context_length"), std::string("4096"));
    DEBUG_EXPECT_TRUE(empty_warnings.empty());
}

// 写侧：自动建两级目录、首写即落完整键面（默认打底 + 合并）、二次写入不丢键
DEBUG_TEST(lingshu_model_config, write_creates_dirs_defaults_and_merges) {
    const fs::path dir = make_test_dir("lingshu_model_config_write");
    std::string error;

    const fs::path params_path =
        lingshu::model_params_file(dir, "Qwen/Qwen2.5-7B-Instruct");
    DEBUG_EXPECT_TRUE(lingshu::write_model_params(
        dir, "Qwen/Qwen2.5-7B-Instruct", {{"context_length", "8192"}}, error));
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(fs::is_regular_file(params_path));

    // 落盘键面 = 11 个模型参数键齐全（默认打底 + 本次 k=v），先按运行参数键面逐个核对
    const std::string text = read_text(params_path);
    for (const auto& entry : lingshu::runtime_param_defaults()) {
        DEBUG_EXPECT_TRUE(text.find(entry.first) != std::string::npos);
    }

    std::vector<std::string> warnings;
    const std::map<std::string, std::string> first =
        lingshu::load_model_params(dir, "Qwen/Qwen2.5-7B-Instruct", warnings);
    DEBUG_EXPECT_TRUE(warnings.empty());
    DEBUG_EXPECT_EQ(first.size(), static_cast<std::size_t>(11));
    DEBUG_EXPECT_EQ(first.at("context_length"), std::string("8192"));
    DEBUG_EXPECT_EQ(first.at("gpu_layers"), std::string("-1"));
    DEBUG_EXPECT_EQ(first.at("kv_cache_type"), std::string("f16"));
    DEBUG_EXPECT_EQ(first.at("cil_max_history"), std::string("8"));

    // 二次写入：合并不覆盖，上一次的值保留
    DEBUG_EXPECT_TRUE(lingshu::write_model_params(
        dir, "Qwen/Qwen2.5-7B-Instruct", {{"mlock", "1"}}, error));
    const std::map<std::string, std::string> second =
        lingshu::load_model_params(dir, "Qwen/Qwen2.5-7B-Instruct", warnings);
    DEBUG_EXPECT_EQ(second.at("context_length"), std::string("8192"));
    DEBUG_EXPECT_EQ(second.at("mlock"), std::string("1"));

    // README.md 只提供路径，本任务不写内容
    DEBUG_EXPECT_TRUE(!fs::exists(
        lingshu::model_readme_file(dir, "Qwen/Qwen2.5-7B-Instruct")));

    // 一级（裸名）写入同构
    DEBUG_EXPECT_TRUE(
        lingshu::write_model_params(dir, "my-local-model", {{"n_batch", "256"}}, error));
    DEBUG_EXPECT_TRUE(fs::is_regular_file(
        lingshu::model_params_file(dir, "my-local-model")));
    const std::map<std::string, std::string> bare =
        lingshu::load_model_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_EQ(bare.at("n_batch"), std::string("256"));
    DEBUG_EXPECT_EQ(bare.at("context_length"), std::string("4096"));
}

// 写侧把关：键面外键、非法值与畸形模型名一律拒绝且不落盘
DEBUG_TEST(lingshu_model_config, write_rejects_bad_keys_values_and_model) {
    const fs::path dir = make_test_dir("lingshu_model_config_reject");
    std::string error;

    // 键面外：全局键不进 params.json（预算键属模型键面，可写，见下方用例）
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"port", "9000"}}, error));
    DEBUG_EXPECT_TRUE(error.find("params.json") != std::string::npos);
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"n_gpu_layers", "32"}}, error));

    // 非法值：复用 config 层校验口径（开关越界 / 数值越界 / 字符串为空）
    DEBUG_EXPECT_FALSE(
        lingshu::write_model_params(dir, "my-local-model", {{"mlock", "2"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"context_length", "-1"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_type", ""}}, error));
    DEBUG_EXPECT_FALSE(
        lingshu::write_model_params(dir, "my-local-model", {{"cil_max_history", "0"}}, error));

    // 畸形模型名：拒绝且不建目录
    DEBUG_EXPECT_FALSE(
        lingshu::write_model_params(dir, "a/b/c", {{"mlock", "1"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(dir, "", {{"mlock", "1"}}, error));
    DEBUG_EXPECT_TRUE(!fs::exists(dir / lingshu::path_from_utf8("config")));

    // 拒绝后原文件不被破坏（此处本就没有文件）
    DEBUG_EXPECT_TRUE(!fs::exists(
        lingshu::model_params_file(dir, "my-local-model")));
}

// 预算键属模型参数键面（T1 从 config.json 迁入）：round-trip、大值不截断、写侧改道
DEBUG_TEST(lingshu_model_config, budget_keys_live_in_model_params) {
    const fs::path dir = make_test_dir("lingshu_model_config_budget");
    std::string error;

    DEBUG_EXPECT_EQ(lingshu::budget_config_keys().size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_TRUE(lingshu::is_budget_config_key("kv_cache_budget_bytes"));
    DEBUG_EXPECT_TRUE(lingshu::is_budget_config_key("context_budget_tokens"));
    DEBUG_EXPECT_TRUE(lingshu::is_model_param_key("kv_cache_budget_bytes"));
    DEBUG_EXPECT_FALSE(lingshu::is_runtime_param_key("kv_cache_budget_bytes"));

    // 写入读回：3 GiB 走 long long，不被 int 截断
    const std::string three_gib = "3221225472";
    DEBUG_EXPECT_TRUE(lingshu::write_model_params(
        dir, "my-local-model",
        {{"kv_cache_budget_bytes", three_gib}, {"context_budget_tokens", "8192"}},
        error));
    DEBUG_EXPECT_TRUE(error.empty());
    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_TRUE(warnings.empty());
    DEBUG_EXPECT_EQ(params.at("kv_cache_budget_bytes"), three_gib);
    DEBUG_EXPECT_EQ(params.at("context_budget_tokens"), std::string("8192"));
    {
        std::ifstream in(lingshu::model_params_file(dir, "my-local-model"),
                         std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        DEBUG_EXPECT_TRUE(text.find("3221225472") != std::string::npos);
    }

    // 非法值：0 / 负数 / 非数字 / ctx 超 1048576 上限一律拒绝
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_budget_bytes", "0"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_budget_bytes", "-1"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_budget_bytes", "abc"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"context_budget_tokens", "0"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"context_budget_tokens", "1048577"}}, error));

    // config.json 侧不再接受预算键（必须带 model=）
    DEBUG_EXPECT_FALSE(
        lingshu::write_config_pairs(dir, {{"kv_cache_budget_bytes", "1024"}}, error));
    DEBUG_EXPECT_TRUE(error.find("model=") != std::string::npos);
}

// C4 兼容裁定：旧 config.json 的运行参数键不迁移、不读取；全局键照常生效
DEBUG_TEST(lingshu_model_config, legacy_config_json_runtime_keys_ignored) {
    const fs::path dir = make_test_dir("lingshu_model_config_legacy");
    // 旧文件：全局键 + 运行参数键混写；预算键作为后端全局兜底仍可读（不再可写）
    write_text(lingshu::config_file_path(dir),
               "{\"port\": 9011, \"context_length\": 9999, "
               "\"gpu_layers\": 7, \"mlock\": 1, \"kv_cache_type\": \"q8_0\", "
               "\"kv_cache_budget_bytes\": 536870912, \"context_budget_tokens\": 16384}");

    // 读侧第二入口：运行参数一律回内置默认，旧值不作为参数来源
    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_runtime_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_EQ(params.size(), static_cast<std::size_t>(11));
    DEBUG_EXPECT_EQ(params.at("context_length"), std::string("4096"));
    DEBUG_EXPECT_EQ(params.at("gpu_layers"), std::string("-1"));
    DEBUG_EXPECT_EQ(params.at("kv_cache_type"), std::string("f16"));
    DEBUG_EXPECT_EQ(params.at("kv_cache_budget_bytes"), std::string("0"));
    DEBUG_EXPECT_EQ(params.at("context_budget_tokens"), std::string("0"));

    // load_config 对历史运行参数键记告警（不作为参数来源），全局键照常生效
    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.port, 9011);
    bool warned = false;
    for (const std::string& w : cfg.warnings) {
        if (w.find("context_length") != std::string::npos) {
            warned = true;
        }
    }
    DEBUG_EXPECT_TRUE(warned);

    // 预算键在 config.json 里仍作全局兜底可读（server 无模型上下文时用）
    DEBUG_EXPECT_EQ(cfg.kv_cache_budget_bytes, static_cast<std::uint64_t>(536870912ULL));
    DEBUG_EXPECT_EQ(cfg.context_budget_tokens, 16384);

    // T1 裁定告警：命中存量预算键即提示已降级为全局兜底并给出新写入位置
    bool budget_warned = false;
    for (const std::string& w : cfg.warnings) {
        if (w.find("kv_cache_budget_bytes") != std::string::npos &&
            w.find("全局兜底") != std::string::npos &&
            w.find("config/model/") != std::string::npos) {
            budget_warned = true;
        }
    }
    DEBUG_EXPECT_TRUE(budget_warned);

    // 写侧：运行参数键与预算键直接被 config.json 白名单拒绝并提示带 model=
    std::string error;
    DEBUG_EXPECT_FALSE(
        lingshu::write_config_pairs(dir, {{"context_length", "8192"}}, error));
    DEBUG_EXPECT_TRUE(error.find("model=") != std::string::npos);
    DEBUG_EXPECT_FALSE(
        lingshu::write_config_pairs(dir, {{"kv_cache_budget_bytes", "1024"}}, error));
    DEBUG_EXPECT_TRUE(error.find("model=") != std::string::npos);
    // 全局键照常可写可读
    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, {{"models_dir", "models"}}, error));
    const lingshu::LingshuConfig after = lingshu::load_config(dir);
    DEBUG_EXPECT_EQ(after.port, 9011);
    DEBUG_EXPECT_EQ(after.models_dir,
                    lingshu::to_utf8(dir / lingshu::path_from_utf8("models")));
}

// 全局键面不受分目录迁移影响：端口 / 模型目录 / 外部键 / v1 键仍走 config.json
DEBUG_TEST(lingshu_model_config, global_keys_stay_in_config_json) {
    const fs::path dir = make_test_dir("lingshu_model_config_global");
    std::string error;

    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, {{"port", "9046"}}, error));
    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(
        dir, {{"external_memory_control", "1"}}, error));
    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, {{"jit", "0"}}, error));
    DEBUG_EXPECT_TRUE(error.empty());

    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.from_file);
    DEBUG_EXPECT_EQ(cfg.port, 9046);
    DEBUG_EXPECT_TRUE(cfg.external_memory_control);
    DEBUG_EXPECT_FALSE(cfg.jit);
    DEBUG_EXPECT_TRUE(cfg.warnings.empty());
    DEBUG_EXPECT_TRUE(!fs::exists(dir / lingshu::path_from_utf8("config")));
}

// 损坏 params.json：回内置默认并记告警，不抛不崩（C10）
DEBUG_TEST(lingshu_model_config, corrupted_params_json_falls_back_with_warning) {
    const fs::path dir = make_test_dir("lingshu_model_config_corrupt");
    std::error_code ec;
    fs::create_directories(
        lingshu::model_params_dir(dir, "my-local-model"), ec);
    write_text(lingshu::model_params_file(dir, "my-local-model"),
               "{not valid json");

    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_EQ(params.size(), static_cast<std::size_t>(11));
    DEBUG_EXPECT_EQ(params.at("context_length"), std::string("4096"));
    DEBUG_EXPECT_EQ(params.at("kv_cache_budget_bytes"), std::string("0"));
    DEBUG_EXPECT_TRUE(!warnings.empty());

    // 单键类型非法：该键回默认、其余键照常读取
    write_text(lingshu::model_params_file(dir, "my-local-model"),
               "{\"context_length\": \"abc\", \"mlock\": 1}");
    warnings.clear();
    const std::map<std::string, std::string> mixed =
        lingshu::load_model_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_EQ(mixed.at("context_length"), std::string("4096"));
    DEBUG_EXPECT_EQ(mixed.at("mlock"), std::string("1"));
    DEBUG_EXPECT_TRUE(!warnings.empty());
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
