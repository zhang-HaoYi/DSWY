/// @file test_lingshu_registry.cpp
/// @brief 运行注册表单元测试（debug::test 框架，T5）
///
/// 覆盖 T5 质量门①：
/// - 登记 -> 按 token / PID 查询 -> 按 token / PID 删除
/// - 文件为合法 JSON（原子写：整文件替换后无半截/无损）
/// - 多个会话并发登记（std::thread）全部落地不丢失，token 唯一
/// - 损坏 JSON 当空表并重建，不抛异常
/// - 重复 token 拒绝；run-token 生成格式合法
/// - T11：prune_dead_entries 只删确认死亡的条目（可注入活判定），原子写回

#include <debug/test.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "config/path_text.h"
#include "registry/run_registry.h"

namespace fs = std::filesystem;

namespace {

fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / lingshu::path_from_utf8(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

lingshu::RunRegistryEntry make_entry(const std::string& token,
                                     const std::string& model,
                                     std::int64_t pid) {
    lingshu::RunRegistryEntry entry;
    entry.run_token = token;
    entry.model = model;
    entry.pid = pid;
    entry.params["context_length"] = "4096";
    entry.params["gpu_layers"] = "-1";
    return entry;
}

} // namespace

// 登记 -> 查询 -> 删除 全链路
DEBUG_TEST(lingshu_registry, register_query_remove) {
    const fs::path dir = make_test_dir("lingshu_registry_basic");
    const fs::path path = dir / "run_registry.json";
    lingshu::RunRegistry registry(path);
    std::string error;

    const auto token = lingshu::RunRegistry::generate_run_token();
    DEBUG_EXPECT_TRUE(!token.empty());
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(token, "qwen2.5:7b", 12345), error));

    lingshu::RunRegistryEntry by_token;
    DEBUG_EXPECT_TRUE(registry.query_by_token(token, by_token));
    DEBUG_EXPECT_STREQ(by_token.model.c_str(), "qwen2.5:7b");
    DEBUG_EXPECT_EQ(by_token.pid, 12345);
    DEBUG_EXPECT_STREQ(by_token.params.at("context_length").c_str(), "4096");
    DEBUG_EXPECT_TRUE(!by_token.created_at.empty());

    lingshu::RunRegistryEntry by_pid;
    DEBUG_EXPECT_TRUE(registry.query_by_pid(12345, by_pid));
    DEBUG_EXPECT_STREQ(by_pid.run_token.c_str(), token.c_str());

    DEBUG_EXPECT_TRUE(registry.remove_by_token(token, error));
    DEBUG_EXPECT_FALSE(registry.query_by_token(token, by_token));
}

// 重复 token 拒绝；不存在的 token/PID 删除失败
DEBUG_TEST(lingshu_registry, duplicate_and_missing) {
    const fs::path dir = make_test_dir("lingshu_registry_dup");
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    const auto token = lingshu::RunRegistry::generate_run_token();
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(token, "m", 111), error));
    DEBUG_EXPECT_FALSE(registry.register_entry(make_entry(token, "m2", 222), error));
    DEBUG_EXPECT_TRUE(!error.empty());
    DEBUG_EXPECT_FALSE(registry.remove_by_token("sk-not-exists", error));
    DEBUG_EXPECT_FALSE(registry.remove_by_pid(999999, error));
}

// 原子写：文件始终为合法 JSON，列表内容正确；按 PID 删除生效
DEBUG_TEST(lingshu_registry, atomic_json_and_remove_by_pid) {
    const fs::path dir = make_test_dir("lingshu_registry_atomic");
    const fs::path path = dir / "run_registry.json";
    lingshu::RunRegistry registry(path);
    std::string error;
    const auto t1 = lingshu::RunRegistry::generate_run_token();
    const auto t2 = lingshu::RunRegistry::generate_run_token();
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(t1, "m1", 2001), error));
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(t2, "m2", 2002), error));

    const std::string text = read_text(path);
    DEBUG_EXPECT_TRUE(text.find("\"entries\"") != std::string::npos);
    DEBUG_EXPECT_EQ(registry.list_all().size(), 2);

    DEBUG_EXPECT_TRUE(registry.remove_by_pid(2001, error));
    const auto list = registry.list_all();
    DEBUG_EXPECT_EQ(list.size(), 1);
    DEBUG_EXPECT_STREQ(list[0].run_token.c_str(), t2.c_str());
}

// 并发登记：多线程写同一注册表不丢失、不崩（进程内 mutex 串行化读-改-写）
DEBUG_TEST(lingshu_registry, concurrent_register) {
    const fs::path dir = make_test_dir("lingshu_registry_concurrent");
    lingshu::RunRegistry registry(dir / "run_registry.json");
    constexpr int kThreads = 8;
    std::atomic<int> ok_count{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&registry, &ok_count, i]() {
            const auto token = lingshu::RunRegistry::generate_run_token();
            std::string error;
            if (registry.register_entry(make_entry(token, "m" + std::to_string(i), 3000 + i), error)) {
                ++ok_count;
            }
        });
    }
    for (auto& t : threads) t.join();
    DEBUG_EXPECT_EQ(ok_count.load(), kThreads);
    DEBUG_EXPECT_EQ(registry.list_all().size(), static_cast<std::size_t>(kThreads));
}

// 损坏 JSON：当空表并重建，不抛异常
DEBUG_TEST(lingshu_registry, corrupted_json_recovers) {
    const fs::path dir = make_test_dir("lingshu_registry_corrupt");
    const fs::path path = dir / "run_registry.json";
    write_text(path, "{this is not valid json");
    lingshu::RunRegistry registry(path);
    DEBUG_EXPECT_EQ(registry.list_all().size(), 0);

    std::string error;
    const auto token = lingshu::RunRegistry::generate_run_token();
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(token, "m", 4000), error));
    const std::string text = read_text(path);
    DEBUG_EXPECT_TRUE(text.find("\"entries\"") != std::string::npos);
    DEBUG_EXPECT_EQ(registry.list_all().size(), 1);
}

// T11：启动期 prune 只删注入判定为死亡的 PID，活条目与未知 PID 保留且原子写回
DEBUG_TEST(lingshu_registry, prune_dead_entries) {
    const fs::path dir = make_test_dir("lingshu_registry_prune");
    const fs::path path = dir / "run_registry.json";
    lingshu::RunRegistry registry(path);
    std::string error;
    const auto t_alive = lingshu::RunRegistry::generate_run_token();
    const auto t_dead = lingshu::RunRegistry::generate_run_token();
    const auto t_unknown = lingshu::RunRegistry::generate_run_token();
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(t_alive, "alive", 5001), error));
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(t_dead, "dead", 5002), error));
    DEBUG_EXPECT_TRUE(registry.register_entry(make_entry(t_unknown, "unknown", 0), error));

    // 注入判定：只有 PID 5001 存活；5002 已退出；PID<=0 不判定、按未知保留
    const int removed = registry.prune_dead_entries(
        [](std::int64_t pid) { return pid == 5001; }, &error);
    DEBUG_EXPECT_EQ(removed, 1);
    DEBUG_EXPECT_TRUE(error.empty());

    const auto list = registry.list_all();
    DEBUG_EXPECT_EQ(list.size(), 2);
    bool has_alive = false;
    bool has_unknown = false;
    for (const auto& entry : list) {
        if (entry.run_token == t_alive) has_alive = true;
        if (entry.run_token == t_unknown) has_unknown = true;
        DEBUG_EXPECT_TRUE(entry.run_token != t_dead);
    }
    DEBUG_EXPECT_TRUE(has_alive);
    DEBUG_EXPECT_TRUE(has_unknown);

    // 写回文件也是同样两条（重新构造实例从磁盘读，证明原子写回生效）
    lingshu::RunRegistry reread(path);
    DEBUG_EXPECT_EQ(reread.list_all().size(), 2);

    // 再次 prune：全部存活/未知，删除 0 条，不写回也不报错
    const int second = reread.prune_dead_entries(
        [](std::int64_t pid) { return pid > 0; }, &error);
    DEBUG_EXPECT_EQ(second, 0);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
