/// @file test_lingshu_runtime_params.cpp
/// @brief 灵枢 T4 运行参数单元测试（debug::test 框架）
///
/// 覆盖 T4 质量门：
/// - 九个运行参数键白名单可写可读回（--set 落盘 + --show 展示源）
/// - 未知运行参数键被 config 白名单拒绝
/// - 损坏 JSON 的 parse 异常路径走缺省，不崩（C10）
/// - 固定内参校验基准：ctx 不超训练上限、gpu 层数不超总层数；
///   缺上限键跳过校验；空/损坏 gguf 目录降级不崩
///
/// C10：本 TU 不包含任何 JSON 头。临时目录小写 lingshu。

#include <debug/test.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "commands/runtime_params.h"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"

namespace fs = std::filesystem;

namespace {

fs::path make_param_test_dir() {
    const fs::path dir = fs::temp_directory_path() / "lingshu_param_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void put_u32(std::ofstream& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        const char byte = static_cast<char>((value >> (i * 8)) & 0xFF);
        out.write(&byte, 1);
    }
}

void put_u64(std::ofstream& out, uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        const char byte = static_cast<char>((value >> (i * 8)) & 0xFF);
        out.write(&byte, 1);
    }
}

void put_key(std::ofstream& out, const std::string& key) {
    put_u64(out, static_cast<uint64_t>(key.size()));
    out.write(key.data(), static_cast<std::streamsize>(key.size()));
}

// 造最小合法 GGUF：24 字节头 + 三条元数据（arch / ctx / 层数），
// 字节布局与 gguf_parser.h 一致（小端 uint32 类型、u64 长度前缀字符串）
void write_minimal_gguf(const fs::path& path, uint32_t ctx, uint32_t layers) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    put_u32(out, 0x46554747);  // GGUF magic
    put_u32(out, 3);           // version
    put_u64(out, 0);           // tensor_count
    put_u64(out, 3);           // metadata_kv_count

    put_key(out, "general.architecture");
    put_u32(out, 8);           // STRING
    const std::string arch = "llama";
    put_u64(out, static_cast<uint64_t>(arch.size()));
    out.write(arch.data(), static_cast<std::streamsize>(arch.size()));

    put_key(out, "llama.context_length");
    put_u32(out, 4);           // UINT32
    put_u32(out, ctx);

    put_key(out, "llama.block_count");
    put_u32(out, 4);           // UINT32
    put_u32(out, layers);
}

} // namespace

// 九个运行参数键全部在白名单内，缺省值齐备
DEBUG_TEST(lingshu_runtime_params, key_whitelist_and_defaults) {
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("context_length"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("gpu_layers"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("thread_count"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("n_batch"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("mlock"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("offload_kv_to_gpu"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("flash_attn"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("kv_cache_type"));
    DEBUG_EXPECT_TRUE(lingshu::is_runtime_param_key("cil_max_history"));
    DEBUG_EXPECT_FALSE(lingshu::is_runtime_param_key("n_gpu_layers"));

    const auto& defaults = lingshu::runtime_param_defaults();
    DEBUG_EXPECT_EQ(defaults.size(), static_cast<std::size_t>(9));
    DEBUG_EXPECT_EQ(defaults.at("kv_cache_type"), std::string("f16"));
    DEBUG_EXPECT_EQ(defaults.at("cil_max_history"), std::string("8"));
}

// 未知运行参数键被 write_config_pairs 白名单拒绝
DEBUG_TEST(lingshu_runtime_params, unknown_runtime_key_rejected) {
    const fs::path dir = make_param_test_dir();
    std::string error;
    const bool ok =
        lingshu::write_config_pairs(dir, {{"n_gpu_layers", "32"}}, error);
    DEBUG_EXPECT_FALSE(ok);
    DEBUG_EXPECT_TRUE(error.find("n_gpu_layers") != std::string::npos);
}

// 九个运行参数键可写可读回（T1：--set model= 落盘 params.json + 展示源）
DEBUG_TEST(lingshu_runtime_params, runtime_keys_roundtrip) {
    const fs::path dir = make_param_test_dir();
    const std::vector<std::pair<std::string, std::string>> kvs = {
        {"context_length", "8192"},   {"gpu_layers", "12"},
        {"thread_count", "6"},        {"n_batch", "1024"},
        {"mlock", "1"},               {"offload_kv_to_gpu", "0"},
        {"flash_attn", "1"},          {"kv_cache_type", "q8_0"},
        {"cil_max_history", "3"},
    };
    std::string error;
    DEBUG_EXPECT_TRUE(
        lingshu::write_model_params(dir, "Qwen/Qwen2.5-7B-Instruct", kvs, error));

    // config.json 未被触碰（运行参数键已改道 params.json）
    DEBUG_EXPECT_TRUE(!fs::exists(lingshu::config_file_path(dir)));

    std::vector<std::string> warnings;
    const auto params =
        lingshu::load_runtime_params(dir, "Qwen/Qwen2.5-7B-Instruct", warnings);
    DEBUG_EXPECT_TRUE(warnings.empty());
    DEBUG_EXPECT_EQ(params.at("context_length"), std::string("8192"));
    DEBUG_EXPECT_EQ(params.at("gpu_layers"), std::string("12"));
    DEBUG_EXPECT_EQ(params.at("thread_count"), std::string("6"));
    DEBUG_EXPECT_EQ(params.at("n_batch"), std::string("1024"));
    DEBUG_EXPECT_EQ(params.at("mlock"), std::string("1"));
    DEBUG_EXPECT_EQ(params.at("offload_kv_to_gpu"), std::string("0"));
    DEBUG_EXPECT_EQ(params.at("flash_attn"), std::string("1"));
    DEBUG_EXPECT_EQ(params.at("kv_cache_type"), std::string("q8_0"));
    DEBUG_EXPECT_EQ(params.at("cil_max_history"), std::string("3"));
}

// 损坏 JSON 的 parse 异常路径：params.json 损坏时走缺省且记 warning，不崩（C10）
DEBUG_TEST(lingshu_runtime_params, corrupted_json_falls_back_to_defaults) {
    const fs::path dir = make_param_test_dir();
    std::error_code ec;
    fs::create_directories(lingshu::model_params_dir(dir, "my-local-model"), ec);
    write_text(lingshu::model_params_file(dir, "my-local-model"), "{not valid json");

    std::vector<std::string> warnings;
    const auto params = lingshu::load_runtime_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_FALSE(warnings.empty());
    DEBUG_EXPECT_EQ(params.at("context_length"), std::string("4096"));
    DEBUG_EXPECT_EQ(params.at("gpu_layers"), std::string("-1"));
    DEBUG_EXPECT_EQ(params.at("kv_cache_type"), std::string("f16"));
}

// 非法形态在写入层被拒（T1：params.json 写入复用 config 层校验口径）
DEBUG_TEST(lingshu_runtime_params, invalid_value_rejected) {
    const fs::path dir = make_param_test_dir();
    std::string error;
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"context_length", "-1"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"gpu_layers", "-2"}}, error));
    DEBUG_EXPECT_FALSE(
        lingshu::write_model_params(dir, "my-local-model", {{"mlock", "2"}}, error));
    DEBUG_EXPECT_FALSE(
        lingshu::write_model_params(dir, "my-local-model", {{"n_batch", "abc"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_type", ""}}, error));
    // T10b：cil_max_history 0/负/非数字被拒，正数被接受
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"cil_max_history", "0"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"cil_max_history", "-1"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"cil_max_history", "abc"}}, error));
    DEBUG_EXPECT_TRUE(lingshu::write_model_params(
        dir, "my-local-model", {{"cil_max_history", "2"}}, error));
    // 键面外键（port 属全局键）被拒且不写进已存在的 params.json
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"port", "9000"}}, error));
    DEBUG_EXPECT_TRUE(error.find("params.json") != std::string::npos);
    {
        std::ifstream in(lingshu::model_params_file(dir, "my-local-model"),
                         std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
        DEBUG_EXPECT_TRUE(content.find("\"port\"") == std::string::npos);
    }
}

// T10b：有效上下文 token 推导三条路径 + 字符预算/轮数上限纯函数
DEBUG_TEST(lingshu_runtime_params, effective_context_and_history_budget) {
    // 1) context_length 显式设置（非默认 4096）优先
    DEBUG_EXPECT_EQ(lingshu::effective_context_tokens({{"context_length", "8192"}}, 32768), 8192);
    // 2) context_length 缺省或显式 4096（无法区分）→ gguf 上限兜底
    DEBUG_EXPECT_EQ(lingshu::effective_context_tokens({}, 32768), 32768);
    DEBUG_EXPECT_EQ(lingshu::effective_context_tokens({{"context_length", "4096"}}, 16384), 16384);
    // 3) 两者都缺 → 回落 4096（非法形态也回落）
    DEBUG_EXPECT_EQ(lingshu::effective_context_tokens({}, 0), 4096);
    DEBUG_EXPECT_EQ(lingshu::effective_context_tokens({{"context_length", "abc"}}, 0), 4096);
    DEBUG_EXPECT_EQ(lingshu::effective_context_tokens({{"context_length", "0"}}, 0), 4096);

    // 字符预算：1.5 字节/token（UTF-8 中文偏保守估算）
    DEBUG_EXPECT_EQ(lingshu::history_char_budget(4096), static_cast<std::size_t>(6144));
    DEBUG_EXPECT_EQ(lingshu::history_char_budget(8192), static_cast<std::size_t>(12288));
    DEBUG_EXPECT_EQ(lingshu::history_char_budget(0), static_cast<std::size_t>(6144));

    // 轮数上限：默认 8、显式 3、非法回落
    DEBUG_EXPECT_EQ(lingshu::max_history_turns_from_params({}), static_cast<std::size_t>(8));
    DEBUG_EXPECT_EQ(lingshu::max_history_turns_from_params({{"cil_max_history", "3"}}),
                    static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(lingshu::max_history_turns_from_params({{"cil_max_history", "x"}}),
                    static_cast<std::size_t>(8));
}

// 固定内参基准：ctx 不超训练上限、gpu 层数不超总层数；缺上限键跳过校验
DEBUG_TEST(lingshu_runtime_params, fixed_param_bounds_validation) {
    using lingshu::ModelFixedParams;
    ModelFixedParams fixed;
    fixed.model = "Qwen/Qwen2.5-0.5B-Instruct";
    fixed.source = "gguf";
    fixed.max_context_length = 32768;
    fixed.total_layers = 24;

    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"context_length", "8192"}}, fixed, error));
    DEBUG_EXPECT_FALSE(lingshu::validate_runtime_params({{"context_length", "32769"}}, fixed, error));
    DEBUG_EXPECT_TRUE(error.find("context_length") != std::string::npos);
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"gpu_layers", "-1"}}, fixed, error));
    DEBUG_EXPECT_FALSE(lingshu::validate_runtime_params({{"gpu_layers", "25"}}, fixed, error));
    DEBUG_EXPECT_TRUE(error.find("gpu_layers") != std::string::npos);

    // 缺上限键：校验跳过（不报错）
    ModelFixedParams unknown;
    unknown.source = "not_found";
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"context_length", "999999"}}, unknown, error));
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"gpu_layers", "999"}}, unknown, error));

    // 非校验键一律跳过
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"n_batch", "16384"}}, fixed, error));
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"kv_cache_type", "q8_0"}}, fixed, error));
}

// 有效最小 gguf：固定内参读取到 ctx/层数上限，越界值被 --set 校验拒绝
DEBUG_TEST(lingshu_runtime_params, valid_gguf_bounds_read_and_enforced) {
    const fs::path dir = make_param_test_dir();
    write_minimal_gguf(dir / "model.gguf", 2048, 16);

    const lingshu::ModelFixedParams fixed =
        lingshu::inspect_model_fixed_params_in_dir("test/model", dir);
    DEBUG_EXPECT_EQ(fixed.source, std::string("gguf"));
    DEBUG_EXPECT_EQ(fixed.max_context_length, 2048);
    DEBUG_EXPECT_EQ(fixed.total_layers, 16);

    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"context_length", "2048"}}, fixed, error));
    DEBUG_EXPECT_FALSE(lingshu::validate_runtime_params({{"context_length", "4096"}}, fixed, error));
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"gpu_layers", "16"}}, fixed, error));
    DEBUG_EXPECT_FALSE(lingshu::validate_runtime_params({{"gpu_layers", "17"}}, fixed, error));
}

// 空目录/损坏 gguf 降级：inspect 不崩，来源标记且上限为 0（校验跳过）
DEBUG_TEST(lingshu_runtime_params, missing_gguf_degrades) {
    const fs::path dir = make_param_test_dir();
    const lingshu::ModelFixedParams missing =
        lingshu::inspect_model_fixed_params_in_dir("Qwen/Qwen2.5-0.5B-Instruct", dir);
    DEBUG_EXPECT_EQ(missing.source, std::string("not_found"));
    DEBUG_EXPECT_EQ(missing.max_context_length, 0);
    DEBUG_EXPECT_EQ(missing.total_layers, 0);
    DEBUG_EXPECT_FALSE(missing.note.empty());

    // 损坏 gguf：魔数校验失败，同样降级不崩
    write_text(dir / "broken.gguf", "not a gguf file");
    const lingshu::ModelFixedParams broken =
        lingshu::inspect_model_fixed_params_in_dir("broken", dir);
    DEBUG_EXPECT_EQ(broken.source, std::string("not_found"));
    DEBUG_EXPECT_EQ(broken.max_context_length, 0);

    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::validate_runtime_params({{"context_length", "9999"}}, broken, error));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
