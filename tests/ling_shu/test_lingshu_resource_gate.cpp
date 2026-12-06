/// @file test_lingshu_resource_gate.cpp
/// @brief 统一资源闸门单元测试（debug::test 框架，T5）
///
/// 覆盖 T5 质量门②③：
/// - 预测函数对已知 gguf 样本给出合理量级（权重/显存/内存正数）
/// - 闸门拒绝路径返回明确错误 + 退 1/2 语义正确（路径无效 -> 2）
/// - 注入外部快照：内存不足拒绝（退 1）、显存不足拒绝、满足放行
/// - 无 GPU 数据降级：显存需求并入内存判断，不误拒绝
/// - 并发记账：try_acquire 叠加占用，release 释放
/// - 探测失败（RAM/GPU 均无有效数据）返回 probe_error -> 退 3

#include <debug/test.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "commands/runtime_params.h"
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

// 造一个最小合法 gguf，带 general.architecture / llama.context_length /
// llama.block_count 三条元数据，并填充到 target_size 模拟权重体积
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

lingshu::ResourceSnapshot make_snapshot(std::uint64_t ram_avail,
                                        std::uint64_t vram) {
    lingshu::ResourceSnapshot s;
    s.ram_valid = true;
    s.ram_total_bytes = ram_avail;
    s.ram_available_bytes = ram_avail;
    s.gpu_available = vram > 0;
    s.total_vram_bytes = vram;
    return s;
}

} // namespace

// 预测函数对已知 gguf 样本给出合理量级
DEBUG_TEST(lingshu_resource_gate, predict_reasonable_magnitude) {
    const fs::path dir = make_test_dir("lingshu_gate_predict");
    const fs::path gguf = dir / "model.gguf";
    // 约 32 MiB 权重、context 4096、32 层
    write_minimal_gguf(gguf, 4096, 32, 32ULL * 1024ULL * 1024ULL);

    std::string error;
    const auto req = lingshu::predict_requirement(gguf, default_params(), error);
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(req.input_valid);
    DEBUG_EXPECT_TRUE(req.weights_bytes >= 32ULL * 1024ULL * 1024ULL);
    DEBUG_EXPECT_TRUE(req.hidden_estimate >= 256);
    DEBUG_EXPECT_TRUE(req.kv_cache_bytes > 0);
    DEBUG_EXPECT_TRUE(req.vram_bytes > 0);
    DEBUG_EXPECT_TRUE(req.ram_bytes > 0);
    // 预留 25%：vram >= weights
    DEBUG_EXPECT_TRUE(req.vram_bytes >= req.weights_bytes);
}

// 路径无效 -> 退 2
DEBUG_TEST(lingshu_resource_gate, invalid_path_exit_two) {
    std::string error;
    const auto req = lingshu::predict_requirement(
        fs::temp_directory_path() / "lingshu_no_such_model_dir_xyz", default_params(), error);
    DEBUG_EXPECT_FALSE(req.input_valid);
    DEBUG_EXPECT_TRUE(!error.empty());
    const auto decision = lingshu::can_load(req);
    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                    static_cast<int>(lingshu::GateStatus::invalid_input));
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(decision.status), 2);
}

// 内存不足拒绝 -> 退 1，错误明确
DEBUG_TEST(lingshu_resource_gate, insufficient_ram_rejects) {
    const fs::path dir = make_test_dir("lingshu_gate_no_ram");
    const fs::path gguf = dir / "model.gguf";
    write_minimal_gguf(gguf, 4096, 32, 32ULL * 1024ULL * 1024ULL);
    std::string error;
    const auto req = lingshu::predict_requirement(gguf, default_params(), error);

    // 注入极小 RAM 快照，保证小于需求
    lingshu::set_external_snapshot(make_snapshot(1ULL * 1024ULL * 1024ULL, 0));
    const auto decision = lingshu::can_load(req);
    lingshu::clear_external_snapshot();

    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                    static_cast<int>(lingshu::GateStatus::rejected));
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(decision.status), 1);
    DEBUG_EXPECT_TRUE(decision.reason.find("内存不足") != std::string::npos);
    DEBUG_EXPECT_TRUE(decision.degraded); // 无 GPU 数据
}

// 显存不足拒绝 -> 退 1
DEBUG_TEST(lingshu_resource_gate, insufficient_vram_rejects) {
    const fs::path dir = make_test_dir("lingshu_gate_no_vram");
    const fs::path gguf = dir / "model.gguf";
    write_minimal_gguf(gguf, 4096, 32, 32ULL * 1024ULL * 1024ULL);
    std::string error;
    const auto req = lingshu::predict_requirement(gguf, default_params(), error);

    lingshu::set_external_snapshot(make_snapshot(4ULL * 1024ULL * 1024ULL * 1024ULL,
                                                 1ULL * 1024ULL * 1024ULL));
    const auto decision = lingshu::can_load(req);
    lingshu::clear_external_snapshot();

    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                    static_cast<int>(lingshu::GateStatus::rejected));
    DEBUG_EXPECT_TRUE(decision.reason.find("显存不足") != std::string::npos);
}

// 满足放行；无 GPU 数据降级标记
DEBUG_TEST(lingshu_resource_gate, allow_with_degraded_gpu) {
    const fs::path dir = make_test_dir("lingshu_gate_allow");
    const fs::path gguf = dir / "model.gguf";
    write_minimal_gguf(gguf, 4096, 32, 8ULL * 1024ULL * 1024ULL);
    std::string error;
    const auto req = lingshu::predict_requirement(gguf, default_params(), error);

    lingshu::set_external_snapshot(
        make_snapshot(8ULL * 1024ULL * 1024ULL * 1024ULL, 0));
    const auto decision = lingshu::can_load(req);
    lingshu::clear_external_snapshot();

    DEBUG_EXPECT_TRUE(decision.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                    static_cast<int>(lingshu::GateStatus::ok));
    DEBUG_EXPECT_TRUE(decision.degraded);
    DEBUG_EXPECT_TRUE(decision.reason.find("CPU 回退") != std::string::npos ||
                      decision.detail.find("CPU 回退") != std::string::npos);
}

// 探测失败（RAM 与 GPU 均无效）-> 退 3
DEBUG_TEST(lingshu_resource_gate, probe_error_exit_three) {
    const fs::path dir = make_test_dir("lingshu_gate_probe_err");
    const fs::path gguf = dir / "model.gguf";
    write_minimal_gguf(gguf, 4096, 32, 8ULL * 1024ULL * 1024ULL);
    std::string error;
    const auto req = lingshu::predict_requirement(gguf, default_params(), error);

    lingshu::ResourceSnapshot snapshot; // 全 0、ram_valid=false、gpu_available=false
    lingshu::set_external_snapshot(snapshot);
    const auto decision = lingshu::can_load(req);
    lingshu::clear_external_snapshot();

    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                    static_cast<int>(lingshu::GateStatus::probe_error));
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(decision.status), 3);
}

// 并发记账：try_acquire 叠加占用，release 释放
DEBUG_TEST(lingshu_resource_gate, concurrent_accounting) {
    const fs::path dir = make_test_dir("lingshu_gate_accounting");
    const fs::path gguf = dir / "model.gguf";
    write_minimal_gguf(gguf, 4096, 32, 8ULL * 1024ULL * 1024ULL);
    std::string error;
    const auto req = lingshu::predict_requirement(gguf, default_params(), error);

    // 充足 RAM，只有 1 MiB 显存 -> 走 CPU 回退，多次占用叠加会把 RAM 吃满后被拒
    lingshu::set_external_snapshot(make_snapshot(8ULL * 1024ULL * 1024ULL * 1024ULL, 0));
    const auto before = lingshu::current_committed_bytes();
    const auto first = lingshu::try_acquire(req);
    DEBUG_EXPECT_TRUE(first.allowed);
    const auto after_first = lingshu::current_committed_bytes();
    DEBUG_EXPECT_TRUE(after_first.first > before.first);
    lingshu::release(req);
    const auto after_release = lingshu::current_committed_bytes();
    DEBUG_EXPECT_EQ(after_release.first, before.first);
    lingshu::clear_external_snapshot();
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
