/// @file test_lingshu_memory_budget.cpp
/// @brief 资源预算上限测试（T4：KV 字节预算硬拒绝 + 上下文 token 预算钳制）
///
/// 覆盖 T4 质量门①③ 与四条坑位钉：
/// - 两预算键 params.json 读写 round-trip（T1 从 config.json 迁出），非法值写入侧拒绝，键表大小 2
/// - 大值不截断：kv_cache_budget_bytes = 3 GiB 写后读回仍精确相等
/// - runtime_param_defaults() 仍为 9 键且不含预算键（不污染运行参数键面）
/// - 手造超预算 requirement -> can_load/try_acquire 均 rejected（退 1，非 2）
/// - 拒绝不记账：current_committed_bytes 保持 {0,0}，release 不产生负值
/// - --ctx-size 被 context_budget_tokens 钳制且位置不变；预算 0 时行为不变
/// - predict 的 ctx 推导统一走 explicit_context_tokens 口径
/// - 先钳制 ctx 再算 KV：钳制后的 KV 与直接用钳制值计算的 KV 完全一致

#include <debug/test.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "commands/run_plan.h"
#include "commands/runtime_params.h"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"
#include "resource/resource_gate.h"

namespace fs = std::filesystem;

namespace {

fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / fs::path(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

void put_u32(std::ostream& out, std::uint32_t v) {
    const char bytes[4] = {static_cast<char>(v & 0xFF),
                           static_cast<char>((v >> 8) & 0xFF),
                           static_cast<char>((v >> 16) & 0xFF),
                           static_cast<char>((v >> 24) & 0xFF)};
    out.write(bytes, 4);
}

void put_u64(std::ostream& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.put(static_cast<char>((v >> (i * 8)) & 0xFF));
    }
}

void put_str(std::ostream& out, const std::string& s) {
    put_u64(out, s.size());
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
}

// 造一个最小合法 gguf：带 architecture / context_length / block_count 三条元数据
void write_minimal_gguf(const fs::path& path, int context_length, int layers,
                        std::uint64_t target_size) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.put('G');
    out.put('G');
    out.put('U');
    out.put('F');
    put_u32(out, 3);              // version
    put_u64(out, 0);              // tensor_count
    put_u64(out, 3);              // metadata_kv_count
    put_str(out, "general.architecture");
    put_u32(out, 8);              // STRING
    put_str(out, "llama");
    put_str(out, "llama.context_length");
    put_u32(out, 4);              // UINT32
    put_u32(out, static_cast<std::uint32_t>(context_length));
    put_str(out, "llama.block_count");
    put_u32(out, 4);              // UINT32
    put_u32(out, static_cast<std::uint32_t>(layers));
    const std::uint64_t used = static_cast<std::uint64_t>(out.tellp());
    if (target_size > used) {
        out.seekp(static_cast<std::streamoff>(target_size - 1), std::ios::beg);
        out.put('\0');
    }
}

std::map<std::string, std::string> default_params() {
    return {
        {"context_length", "4096"}, {"gpu_layers", "-1"}, {"thread_count", "4"},
        {"n_batch", "512"},         {"mlock", "0"},       {"offload_kv_to_gpu", "1"},
        {"flash_attn", "0"},        {"kv_cache_type", "f16"},
    };
}

lingshu::ResourceSnapshot make_snapshot(std::uint64_t ram_avail, std::uint64_t vram) {
    lingshu::ResourceSnapshot s;
    s.ram_valid = true;
    s.ram_total_bytes = ram_avail;
    s.ram_available_bytes = ram_avail;
    s.gpu_available = vram > 0;
    s.total_vram_bytes = vram;
    return s;
}

/// 取值：找不到返回空串（与既有测试同口径，按位置断言用）
std::string arg_value(const std::vector<std::string>& argv, const std::string& flag) {
    for (std::size_t i = 0; i + 1 < argv.size(); ++i) {
        if (argv[i] == flag) {
            return argv[i + 1];
        }
    }
    return std::string();
}

/// 预算键现值（T1 起读自模型 params.json）
std::string budget_params_text(const std::map<std::string, std::string>& params) {
    return params.at("kv_cache_budget_bytes") + "/" +
           params.at("context_budget_tokens");
}

} // namespace

// T1：两预算键写入 -> 读回一致；非法值写入侧拒绝；键表恰为 2 项
// （T1 起预算键落 config/model/<模型>/params.json，必须带 model= 的目标模型名）
DEBUG_TEST(lingshu_memory_budget, model_params_budget_keys_roundtrip) {
    const fs::path dir = make_test_dir("lingshu_budget_model_params");
    std::string error;

    DEBUG_EXPECT_EQ(lingshu::budget_config_keys().size(), static_cast<std::size_t>(2));

    const bool ok = lingshu::write_model_params(
        dir, "my-local-model",
        {{"kv_cache_budget_bytes", "1073741824"}, {"context_budget_tokens", "8192"}},
        error);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_TRUE(error.empty());

    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_TRUE(warnings.empty());
    DEBUG_EXPECT_EQ(params.at("kv_cache_budget_bytes"), std::string("1073741824"));
    DEBUG_EXPECT_EQ(params.at("context_budget_tokens"), std::string("8192"));

    // 非法值：0（不设限请直接删键）、负数、非数字、ctx 超上限一律拒绝写
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_budget_bytes", "0"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_budget_bytes", "-1"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"kv_cache_budget_bytes", "abc"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"context_budget_tokens", "0"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_model_params(
        dir, "my-local-model", {{"context_budget_tokens", "-8"}}, error));

    // 拒绝后原文件内容不变
    const std::map<std::string, std::string> after =
        lingshu::load_model_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_EQ(budget_params_text(after), std::string("1073741824/8192"));

    // config.json 侧改道：预算键必须带 model=，不再写入全局文件
    DEBUG_EXPECT_FALSE(
        lingshu::write_config_pairs(dir, {{"kv_cache_budget_bytes", "1073741824"}}, error));
    DEBUG_EXPECT_TRUE(error.find("model=") != std::string::npos);
}

// 大值不截断：3 GiB 预算写后读回仍精确等于 3221225472
// 钉死两处坑位：读取侧不能用 as_int()，写入侧不能用 stoi（T1 起落 params.json）
DEBUG_TEST(lingshu_memory_budget, model_params_large_bytes_not_truncated) {
    const fs::path dir = make_test_dir("lingshu_budget_large");
    std::string error;

    const std::uint64_t three_gib = 3221225472ULL;
    DEBUG_EXPECT_TRUE(lingshu::write_model_params(
        dir, "my-local-model",
        {{"kv_cache_budget_bytes", std::to_string(three_gib)}}, error));
    DEBUG_EXPECT_TRUE(error.empty());

    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "my-local-model", warnings);
    DEBUG_EXPECT_EQ(params.at("kv_cache_budget_bytes"), std::to_string(three_gib));
    // 3 GiB 若被 int 截断会落到 1073741824（或溢出为负），这里显式排除
    DEBUG_EXPECT_TRUE(params.at("kv_cache_budget_bytes") != std::string("1073741824"));

    // 落盘文本也应是完整十进制整数（不是 1e+09 之类的科学计数）
    std::ifstream in(lingshu::model_params_file(dir, "my-local-model"), std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    DEBUG_EXPECT_TRUE(text.find("3221225472") != std::string::npos);
}

// 预算键绝不进运行参数键面：defaults 仍为 9 键且不含两预算键
DEBUG_TEST(lingshu_memory_budget, runtime_defaults_untouched) {
    const auto& defaults = lingshu::runtime_param_defaults();
    DEBUG_EXPECT_EQ(defaults.size(), static_cast<std::size_t>(9));
    DEBUG_EXPECT_TRUE(defaults.find("kv_cache_budget_bytes") == defaults.end());
    DEBUG_EXPECT_TRUE(defaults.find("context_budget_tokens") == defaults.end());
    DEBUG_EXPECT_FALSE(lingshu::is_runtime_param_key("kv_cache_budget_bytes"));
    DEBUG_EXPECT_FALSE(lingshu::is_runtime_param_key("context_budget_tokens"));
}

// 超 KV 预算：can_load 返回 rejected（退 1），reason 含「KV 缓存预算」
DEBUG_TEST(lingshu_memory_budget, evaluate_kv_budget_rejects) {
    lingshu::set_external_snapshot(make_snapshot(64ULL * 1024 * 1024 * 1024,
                                                64ULL * 1024 * 1024 * 1024));

    lingshu::ResourceRequirement req;
    req.vram_bytes = 1ULL * 1024 * 1024 * 1024;
    req.ram_bytes = 1ULL * 1024 * 1024 * 1024;
    req.kv_cache_bytes = 2ULL * 1024 * 1024 * 1024;  // 2 GiB 预测需求
    req.kv_budget_bytes = 1ULL * 1024 * 1024 * 1024; // 1 GiB 预算

    const lingshu::GateDecision decision = lingshu::can_load(req);
    lingshu::clear_external_snapshot();

    DEBUG_EXPECT_EQ(static_cast<int>(decision.status), static_cast<int>(lingshu::GateStatus::rejected));
    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(decision.status), 1);
    DEBUG_EXPECT_TRUE(decision.reason.find("KV 缓存预算") != std::string::npos);
    // 绝不是 invalid_input（那会映射成退出码 2 / HTTP 400）
    DEBUG_EXPECT_TRUE(decision.status != lingshu::GateStatus::invalid_input);

    // 预算 0 表示不设限：同样的 KV 需求必须放行
    lingshu::set_external_snapshot(make_snapshot(64ULL * 1024 * 1024 * 1024,
                                                64ULL * 1024 * 1024 * 1024));
    lingshu::ResourceRequirement unlimited = req;
    unlimited.kv_budget_bytes = 0;
    const lingshu::GateDecision pass = lingshu::can_load(unlimited);
    lingshu::clear_external_snapshot();
    DEBUG_EXPECT_TRUE(pass.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(pass.status), static_cast<int>(lingshu::GateStatus::ok));
}

// 超 KV 预算走 try_acquire：拒绝且不累加记账；release 不产生负值
DEBUG_TEST(lingshu_memory_budget, try_acquire_budget_rejects_without_accounting) {
    lingshu::set_external_snapshot(make_snapshot(64ULL * 1024 * 1024 * 1024,
                                                64ULL * 1024 * 1024 * 1024));

    lingshu::ResourceRequirement req;
    req.vram_bytes = 512ULL * 1024 * 1024;
    req.ram_bytes = 512ULL * 1024 * 1024;
    req.kv_cache_bytes = 2ULL * 1024 * 1024 * 1024;
    req.kv_budget_bytes = 1ULL * 1024 * 1024 * 1024;

    const lingshu::GateDecision decision = lingshu::try_acquire(req);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status), static_cast<int>(lingshu::GateStatus::rejected));
    DEBUG_EXPECT_FALSE(decision.allowed);

    const std::pair<std::uint64_t, std::uint64_t> committed =
        lingshu::current_committed_bytes();
    DEBUG_EXPECT_EQ(committed.first, static_cast<std::uint64_t>(0));
    DEBUG_EXPECT_EQ(committed.second, static_cast<std::uint64_t>(0));

    // release 对未记账的需求不收负值（下限截 0）
    lingshu::release(req);
    const std::pair<std::uint64_t, std::uint64_t> after = lingshu::current_committed_bytes();
    DEBUG_EXPECT_EQ(after.first, static_cast<std::uint64_t>(0));
    DEBUG_EXPECT_EQ(after.second, static_cast<std::uint64_t>(0));

    lingshu::clear_external_snapshot();
}

// 上下文预算映射到 --ctx-size：钳制生效、仍是第一个 argv 对；预算 0 时行为不变
DEBUG_TEST(lingshu_memory_budget, ctx_size_mapped_to_budget) {
    std::map<std::string, std::string> params = default_params();
    params["context_length"] = "200000";

    const std::vector<std::string> with_budget =
        lingshu::build_server_extra_args(params, 8192);
    DEBUG_EXPECT_FALSE(with_budget.empty());
    DEBUG_EXPECT_EQ(with_budget[0], std::string("--ctx-size"));
    DEBUG_EXPECT_EQ(with_budget[1], std::string("8192"));

    // 预算 0（默认参数形态，等价既有 1 参调用）：不钳制
    const std::vector<std::string> default_budget = lingshu::build_server_extra_args(params);
    DEBUG_EXPECT_EQ(default_budget[0], std::string("--ctx-size"));
    DEBUG_EXPECT_EQ(default_budget[1], std::string("200000"));

    // 预算大于请求值时不放大请求值
    const std::vector<std::string> loose =
        lingshu::build_server_extra_args(params, 1048576);
    DEBUG_EXPECT_EQ(loose[1], std::string("200000"));
    DEBUG_EXPECT_EQ(arg_value(loose, "--ctx-size"), std::string("200000"));
}

// predict 的 ctx 推导走 explicit_context_tokens：显式合法值原样采用，4096 不作哨兵回落 gguf
DEBUG_TEST(lingshu_memory_budget, predict_uses_explicit_context) {
    const fs::path dir = make_test_dir("lingshu_budget_predict_ctx");
    const fs::path model_dir = dir / "ctxmodel";
    std::error_code ec;
    fs::create_directories(model_dir, ec);
    write_minimal_gguf(model_dir / "model.gguf", 4096, 16, 32ULL * 1024 * 1024);

    std::string error;
    // 显式 8192 + gguf 上限 4096 -> 8192（显式值优先，忽略 gguf 上限）
    std::map<std::string, std::string> params = default_params();
    params["context_length"] = "8192";
    const lingshu::ResourceRequirement explicit_req =
        lingshu::predict_requirement(model_dir, params, error);
    DEBUG_EXPECT_TRUE(explicit_req.input_valid);
    DEBUG_EXPECT_EQ(explicit_req.ctx_tokens_requested, static_cast<std::int64_t>(8192));
    DEBUG_EXPECT_FALSE(explicit_req.ctx_clamped);

    // 显式 4096（内置缺省同值）+ gguf 上限 4096 -> 4096
    params["context_length"] = "4096";
    const lingshu::ResourceRequirement sentinel_req =
        lingshu::predict_requirement(model_dir, params, error);
    DEBUG_EXPECT_TRUE(sentinel_req.input_valid);
    DEBUG_EXPECT_EQ(sentinel_req.ctx_tokens_requested, static_cast<std::int64_t>(4096));

    // 换一个 gguf 上限 32768 的模型：显式 4096 仍原样采用，不回落到 gguf 上限
    const fs::path wide_dir = dir / "widemodel";
    fs::create_directories(wide_dir, ec);
    write_minimal_gguf(wide_dir / "model.gguf", 32768, 16, 32ULL * 1024 * 1024);
    const lingshu::ResourceRequirement wide_req =
        lingshu::predict_requirement(wide_dir, params, error);
    DEBUG_EXPECT_TRUE(wide_req.input_valid);
    DEBUG_EXPECT_EQ(wide_req.ctx_tokens_requested, static_cast<std::int64_t>(4096));

    // 缺键与越界值一律回落内置缺省 4096，同样不回落到 gguf 上限
    std::map<std::string, std::string> missing = default_params();
    missing.erase("context_length");
    const lingshu::ResourceRequirement missing_req =
        lingshu::predict_requirement(wide_dir, missing, error);
    DEBUG_EXPECT_TRUE(missing_req.input_valid);
    DEBUG_EXPECT_EQ(missing_req.ctx_tokens_requested, static_cast<std::int64_t>(4096));

    params["context_length"] = "2000000";
    const lingshu::ResourceRequirement out_of_range_req =
        lingshu::predict_requirement(wide_dir, params, error);
    DEBUG_EXPECT_TRUE(out_of_range_req.input_valid);
    DEBUG_EXPECT_EQ(out_of_range_req.ctx_tokens_requested, static_cast<std::int64_t>(4096));
}

// 先钳制 ctx 再算 KV：钳制后的 KV 必须等于直接用钳制值算出的 KV
DEBUG_TEST(lingshu_memory_budget, predict_clamps_before_kv) {
    const fs::path dir = make_test_dir("lingshu_budget_predict_kv");
    const fs::path model_dir = dir / "kvmodel";
    std::error_code ec;
    fs::create_directories(model_dir, ec);
    write_minimal_gguf(model_dir / "model.gguf", 4096, 16, 32ULL * 1024 * 1024);

    std::string error;
    std::map<std::string, std::string> huge = default_params();
    huge["context_length"] = "200000";
    lingshu::MemoryBudget clamp_budget;
    clamp_budget.context_budget_tokens = 8192;
    const lingshu::ResourceRequirement clamped =
        lingshu::predict_requirement(model_dir, huge, clamp_budget, error);
    DEBUG_EXPECT_TRUE(clamped.input_valid);
    DEBUG_EXPECT_TRUE(clamped.ctx_clamped);
    DEBUG_EXPECT_EQ(clamped.ctx_tokens_requested, static_cast<std::int64_t>(200000));

    std::map<std::string, std::string> modest = default_params();
    modest["context_length"] = "8192";
    const lingshu::ResourceRequirement direct =
        lingshu::predict_requirement(model_dir, modest, error);
    DEBUG_EXPECT_TRUE(direct.input_valid);
    DEBUG_EXPECT_FALSE(direct.ctx_clamped);

    DEBUG_EXPECT_EQ(clamped.kv_cache_bytes, direct.kv_cache_bytes);
    // 若先算 KV 再钳制 ctx，钳制后的 KV 会停留在 200000 的量级（远大于直接计算）
    DEBUG_EXPECT_TRUE(clamped.kv_cache_bytes < direct.kv_cache_bytes * 2);

    // 预算键原样带入 requirement，供 evaluate 做唯一判定
    lingshu::MemoryBudget kv_budget;
    kv_budget.kv_cache_budget_bytes = 1ULL * 1024 * 1024 * 1024;
    const lingshu::ResourceRequirement with_kv =
        lingshu::predict_requirement(model_dir, modest, kv_budget, error);
    DEBUG_EXPECT_EQ(with_kv.kv_budget_bytes, kv_budget.kv_cache_budget_bytes);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
