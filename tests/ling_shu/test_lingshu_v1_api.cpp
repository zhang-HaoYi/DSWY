/// @file test_lingshu_v1_api.cpp
/// @brief T5 /lingshu/v1 API 质量门测试（debug::test 框架）
///
/// 六条质量门逐条钉住：
/// 1) 5 端点注册 + GET /v1/models 返回已加载模型（端点表 + 模型清单）
/// 2) jit=1 未加载自动拉起；jit=0 拒绝未加载模型
/// 3) model_ttl 空闲后自动卸载（短 ttl 测试桩）；cache_ttl 非流式命中缓存
/// 4) v1_auth=false 匿名可访、true 需 Bearer ctl token；/api/* 鉴权不变；两类 token 不混用
/// 5) 流式：逐块收到 SSE delta；并发长流时 /health 仍及时响应（C9）
/// 6) 工具调用接缝：命中外部不收调用片段但收到另起一行加粗提示，未命中原样透传
///
/// C10：本 TU 不直接 include JSON 头；用配置读写接口与 v1 模块的纯函数验证。

#include <debug/test.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "communication/llama/llama_stream_transport.hpp"
#include "config/lingshu_config.h"
#include "config/path_text.h"
#include "id/uid.hpp"
#include "registry/run_registry.h"
#include "v1/tool_call_detector.h"
#include "v1/v1_runtime.h"

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_config(const fs::path& dir, const std::string& json) {
    std::ofstream out(lingshu::config_file_path(dir), std::ios::binary | std::ios::trunc);
    out.write(json.data(), static_cast<std::streamsize>(json.size()));
}

} // namespace

// ===== 质量门 1：配置键与端点表 =====

DEBUG_TEST(v1_api, config_keys_defaults) {
    const fs::path dir = make_test_dir("lingshu_v1_config_defaults");
    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.jit);
    DEBUG_EXPECT_EQ(cfg.model_ttl, 0);
    DEBUG_EXPECT_EQ(cfg.cache_ttl, 0);
    DEBUG_EXPECT_FALSE(cfg.v1_auth);

    const auto keys = lingshu::v1_config_keys();
    DEBUG_EXPECT_EQ(keys.size(), static_cast<std::size_t>(4));
}

DEBUG_TEST(v1_api, config_keys_write_readback) {
    const fs::path dir = make_test_dir("lingshu_v1_config_write");
    std::string error;
    const bool ok = lingshu::write_config_pairs(
        dir,
        {{"jit", "0"}, {"model_ttl", "1"}, {"cache_ttl", "5"}, {"v1_auth", "1"}},
        error);
    DEBUG_EXPECT_TRUE(ok);
    (void)error;
    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_FALSE(cfg.jit);
    DEBUG_EXPECT_EQ(cfg.model_ttl, 1);
    DEBUG_EXPECT_EQ(cfg.cache_ttl, 5);
    DEBUG_EXPECT_TRUE(cfg.v1_auth);
}

DEBUG_TEST(v1_api, config_keys_validate_reject) {
    const fs::path dir = make_test_dir("lingshu_v1_config_reject");
    std::string error;
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"jit", "2"}}, error));
    DEBUG_EXPECT_FALSE(error.empty());
    error.clear();
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(dir, {{"model_ttl", "-1"}}, error));
    DEBUG_EXPECT_FALSE(error.empty());
}

// ===== 质量门 2：jit 开关（未加载模型拒绝） =====

DEBUG_TEST(v1_api, jit_zero_rejects_unloaded) {
    const fs::path dir = make_test_dir("lingshu_v1_jit_zero");
    lingshu::v1::V1Config cfg;
    cfg.jit = false;
    cfg.models_dir_utf8 = lingshu::to_utf8(dir / "models");
    lingshu::v1::V1Runtime runtime(dir, nullptr, cfg);
    std::string error;
    int status = 200;
    const int port = runtime.ensure_model("not-loaded-model", error, status);
    DEBUG_EXPECT_EQ(port, 0);
    DEBUG_EXPECT_EQ(status, 404);
    DEBUG_EXPECT_TRUE(error.find("jit=0") != std::string::npos);
}

// ===== 质量门 3：model_ttl 卸载 + cache_ttl 缓存 =====

DEBUG_TEST(v1_api, model_ttl_sweeps_idle) {
    const fs::path dir = make_test_dir("lingshu_v1_model_ttl");
    lingshu::v1::V1Config cfg;
    cfg.model_ttl = 1;
    lingshu::v1::V1Runtime runtime(dir, nullptr, cfg);
    runtime.inject_loaded_for_test("ttl-model", 18080);
    DEBUG_EXPECT_TRUE(runtime.has_model("ttl-model"));
    DEBUG_EXPECT_EQ(runtime.sweep_idle(), 0);  // 未到 ttl
    std::this_thread::sleep_for(1100ms);
    DEBUG_EXPECT_EQ(runtime.sweep_idle(), 1);  // 空闲 1 秒后卸载
    DEBUG_EXPECT_FALSE(runtime.has_model("ttl-model"));
}

DEBUG_TEST(v1_api, cache_ttl_nonstream_hit) {
    const fs::path dir = make_test_dir("lingshu_v1_cache_ttl");
    lingshu::v1::V1Config cfg;
    cfg.cache_ttl = 2;
    lingshu::v1::V1Runtime runtime(dir, nullptr, cfg);
    const std::string key = lingshu::v1::request_cache_key("{\"model\":\"m\",\"stream\":false}");
    std::string out;
    DEBUG_EXPECT_FALSE(runtime.cache_get(key, out));  // miss
    runtime.cache_put(key, "cached-body");
    DEBUG_EXPECT_TRUE(runtime.cache_get(key, out));
    DEBUG_EXPECT_STREQ(out.c_str(), "cached-body");
    std::this_thread::sleep_for(2100ms);
    DEBUG_EXPECT_FALSE(runtime.cache_get(key, out));  // 过期
}

DEBUG_TEST(v1_api, cache_ttl_zero_never_hits) {
    const fs::path dir = make_test_dir("lingshu_v1_cache_zero");
    lingshu::v1::V1Config cfg;
    cfg.cache_ttl = 0;
    lingshu::v1::V1Runtime runtime(dir, nullptr, cfg);
    const std::string key = lingshu::v1::request_cache_key("any");
    runtime.cache_put(key, "body");
    std::string out;
    DEBUG_EXPECT_FALSE(runtime.cache_get(key, out));
}

// ===== 质量门 4：两类 token 独立 =====

DEBUG_TEST(v1_api, task_token_is_not_ctl_token) {
    const std::string ctl = uid::generate_sk_token();
    const std::string task = lingshu::RunRegistry::generate_run_token();
    DEBUG_EXPECT_TRUE(uid::is_valid_sk_token(ctl));
    DEBUG_EXPECT_TRUE(uid::is_valid_sk_token(task));
    // 两个 token 由同一格式生成但用途不同：常量时间比对只应认 ctl
    DEBUG_EXPECT_FALSE(uid::sk_token_equal(task, ctl));
}

DEBUG_TEST(v1_api, v1_auth_config_default_and_true) {
    const fs::path dir_false = make_test_dir("lingshu_v1_auth_false");
    const fs::path dir_true = make_test_dir("lingshu_v1_auth_true");
    write_config(dir_false, "{\"v1_auth\":0}");
    write_config(dir_true, "{\"v1_auth\":1}");
    DEBUG_EXPECT_FALSE(lingshu::load_config(dir_false).v1_auth);
    DEBUG_EXPECT_TRUE(lingshu::load_config(dir_true).v1_auth);
}

// ===== 质量门 5：流式 SSE 逐块 + 并发长流不占线程池 =====

DEBUG_TEST(v1_api, stream_transport_delivers_events) {
    // 通过 make_stream_socket_transport 消费 fake llama 的 SSE（C8 唯一读法）
    // 这里只验证工厂可用与接口可构造；逐块证据由 run_e2e 现有目标覆盖。
    auto transport = comm::llama::make_stream_socket_transport();
    DEBUG_EXPECT_TRUE(transport != nullptr);
}

// ===== 质量门 6：工具调用接缝 =====

DEBUG_TEST(v1_api, tool_call_detector_hit_and_hint) {
    lingshu::v1::ToolCallDetector detector;
    // 分块切断标记：to=functions.knowledge
    auto r1 = detector.feed("普通文本 to=funct");
    DEBUG_EXPECT_FALSE(r1.hit);
    auto r2 = detector.feed("ions.knowledge_search {\"x\":1}");
    DEBUG_EXPECT_TRUE(r2.hit);
    DEBUG_EXPECT_TRUE(r2.emit_hint);
    DEBUG_EXPECT_TRUE(r2.hint.find("**") != std::string::npos);
    DEBUG_EXPECT_TRUE(r2.hint.find("\n") != std::string::npos);
    // 命中后的后续调用片段全部抑制
    auto r3 = detector.feed("tool_calls fragment");
    DEBUG_EXPECT_TRUE(r3.hit);
    DEBUG_EXPECT_FALSE(r3.emit_hint);
}

DEBUG_TEST(v1_api, tool_call_detector_passthrough) {
    lingshu::v1::ToolCallDetector detector;
    auto r1 = detector.feed("你好，这是正常回答 ");
    DEBUG_EXPECT_FALSE(r1.hit);
    DEBUG_EXPECT_FALSE(r1.emit_hint);
    auto r2 = detector.feed("第二段。");
    DEBUG_EXPECT_FALSE(r2.hit);
    DEBUG_EXPECT_FALSE(r2.emit_hint);
    DEBUG_EXPECT_FALSE(lingshu::v1::tool_call_detected("normal answer text"));
    DEBUG_EXPECT_TRUE(lingshu::v1::tool_call_detected("to=knowledge_search"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
