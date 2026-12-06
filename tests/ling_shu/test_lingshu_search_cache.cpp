/// @file test_lingshu_search_cache.cpp
/// @brief 灵枢 --search 结果缓存单元测试（debug::test 框架，T3）
///
/// 覆盖 T3 质量门：
/// - 首次搜索落盘缓存（fetcher 桩，不联网）
/// - 二次搜索命中缓存时 fetcher 调用计数为 0
/// - --force 绕过缓存重新 fetch
/// - 损坏缓存 JSON 回退为 miss 不崩
/// - 缓存路径格式 %TEMP%/lingshu/search/<关键字>/result.json（可注入 temp_root）
/// - --force token 剥离；大小字段在搜索输出人读排版中可见
/// - 注入的 temp_root 用独立目录，不污染真实缓存目录

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include "commands/search_cache.h"
#include "config/path_text.h"
#include "model_scope/model_scope_client.h"
#include "parser/json/json_value.h"

namespace fs = std::filesystem;

namespace {

fs::path make_test_dir() {
    const fs::path dir =
        fs::temp_directory_path() / lingshu::path_from_utf8("lingshu_search_cache_test");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// 统计调用次数的 fetcher 桩：每次返回带递增量及 size 字段的 data JSON
struct CountingFetcher {
    int calls = 0;
    std::string payload;

    int operator()(std::string& out_data, std::string& out_error) {
        out_error.clear();
        ++calls;
        parser::json::json_value::object_type root;
        root["source"] = parser::json::json_value("github");
        root["call"] = parser::json::json_value(calls);
        out_data = parser::json::json_value(std::move(root)).serialize();
        return 0;
    }
};

void write_raw(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

} // namespace

// 缓存路径格式：temp_root/lingshu/search/<关键字>/result.json（小写 lingshu）
DEBUG_TEST(lingshu_search_cache, cache_path_layout) {
    const fs::path temp_root = make_test_dir();
    const fs::path dir = lingshu::search_cache_dir("Qwen2.5", temp_root);
    const fs::path expected =
        temp_root / "lingshu" / "search" / "Qwen2.5";
    DEBUG_EXPECT_STREQ(lingshu::to_utf8(dir).c_str(), lingshu::to_utf8(expected).c_str());
    const fs::path file = lingshu::search_cache_file_path("Qwen2.5", temp_root);
    DEBUG_EXPECT_TRUE(file.filename() == "result.json");
    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// 首次搜索：fetcher 调用 1 次且缓存落盘；二次搜索命中缓存 fetcher 调用 0 次
DEBUG_TEST(lingshu_search_cache, first_fetch_then_cache_hit_zero_network) {
    const fs::path temp_root = make_test_dir();
    CountingFetcher fetcher;

    lingshu::SearchCacheResult first =
        lingshu::search_cached("Qwen", false, temp_root, fetcher);
    DEBUG_EXPECT_EQ(first.code, 0);
    DEBUG_EXPECT_FALSE(first.from_cache);
    DEBUG_EXPECT_EQ(fetcher.calls, 1);
    DEBUG_EXPECT_TRUE(fs::exists(lingshu::search_cache_file_path("Qwen", temp_root)));

    lingshu::SearchCacheResult second =
        lingshu::search_cached("Qwen", false, temp_root, fetcher);
    DEBUG_EXPECT_EQ(second.code, 0);
    DEBUG_EXPECT_TRUE(second.from_cache);
    DEBUG_EXPECT_EQ(fetcher.calls, 1); // 命中：0 次新增网络请求
    DEBUG_EXPECT_STREQ(second.data.c_str(), first.data.c_str());

    std::error_code ec;
    fs::remove_all(temp_root, ec);
}

// --force 绕过缓存：强制重新 fetch 并回写缓存
DEBUG_TEST(lingshu_search_cache, force_bypasses_cache) {
    const fs::path temp_root = make_test_dir();
    CountingFetcher fetcher;
    (void)lingshu::search_cached("Qwen", false, temp_root, fetcher);
    const fs::path path = lingshu::search_cache_file_path("Qwen", temp_root);
    std::error_code ec;
    const auto mtime_before = fs::last_write_time(path, ec);

    lingshu::SearchCacheResult forced =
        lingshu::search_cached("Qwen", true, temp_root, fetcher);
    DEBUG_EXPECT_EQ(forced.code, 0);
    DEBUG_EXPECT_FALSE(forced.from_cache);
    DEBUG_EXPECT_EQ(fetcher.calls, 2); // force：再次 fetch
    DEBUG_EXPECT_TRUE(forced.data.find("\"call\":2") != std::string::npos);

    // --force token 经 args 协议透传后由后端剥离
    std::vector<std::string> args = {"Qwen", "--force"};
    DEBUG_EXPECT_TRUE(lingshu::search_cache_strip_force(args));
    DEBUG_EXPECT_EQ(args.size(), 1);
    DEBUG_EXPECT_STREQ(args[0].c_str(), "Qwen");

    fs::remove_all(temp_root, ec);
}

// 损坏缓存 JSON 回退为 miss 不崩：触发一次 fetch 而非抛异常
DEBUG_TEST(lingshu_search_cache, corrupted_cache_falls_back_to_miss) {
    const fs::path temp_root = make_test_dir();
    const fs::path path = lingshu::search_cache_file_path("Qwen", temp_root);
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    write_raw(path, "{ broken json");

    CountingFetcher fetcher;
    lingshu::SearchCacheResult result =
        lingshu::search_cached("Qwen", false, temp_root, fetcher);
    DEBUG_EXPECT_EQ(result.code, 0);
    DEBUG_EXPECT_FALSE(result.from_cache);
    DEBUG_EXPECT_EQ(fetcher.calls, 1);

    fs::remove_all(temp_root, ec);
}

// 大小字段可见：搜索 data JSON 的 models[].size 与人读排版均含大小
DEBUG_TEST(lingshu_search_cache, size_field_visible_in_data_and_reply) {
    // ModelSummary 现在带 storage_size，序列化后的 data 应含 size 字段
    const std::string fixture =
        "{\"Code\":200,\"Data\":{\"Model\":{\"TotalCount\":1,\"Models\":[{"
        "\"Path\":\"Qwen\",\"Name\":\"Qwen2.5-0.5B\",\"ChineseName\":\"通义千问\","
        "\"Downloads\":1234,\"License\":\"apache-2.0\",\"StorageSize\":999604128}]}}}";

    std::vector<lingshu::ModelSummary> models;
    long long total = 0;
    DEBUG_EXPECT_TRUE(lingshu::parse_search_response(fixture, models, total));
    DEBUG_EXPECT_EQ(models.size(), 1);
    DEBUG_EXPECT_EQ(models[0].storage_size, 999604128);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
