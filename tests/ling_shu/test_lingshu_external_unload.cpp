/// @file test_lingshu_external_unload.cpp
/// @brief T8 外部回调卸载 POST /api/resource/unload 测试（debug::test 框架）
///
/// 钉住方案 :180-184 三条质量门：
/// ① 按任务 token 卸载：进程终止（桩确认身份后调用 terminate 路径）、注册表清理、
///    外部预算撤销（release 钩子收到同一任务 token）；
/// ② 按端口杀进程路径不存在：身份确认桩拒绝时绝不终止，且卸载只走 RunRegistry
///    命中条目的 token/PID，不读端口、不扫进程；
/// ③ token 校验失败退 3 语义不变：Bearer 缺失/错 → 401，任务 token 缺失/非法 → 400，
///    未知 token → 404，方法非 POST → 405，均不触碰后端退 3 路径。
///
/// 修复轮（门1）追加：①b 外部 decision.task_token 走条目 external_task_token 字段
/// 命中注册表并按该键撤销外部预算；①c 外部会话按 run_token 卸载时撤销键仍取该字段。
///
/// 不真杀进程：进程身份判定注入桩，命中条目的 PID 用一个已退出/无效 PID，
/// 桩返回 true 时 terminate_pid 对该 PID 是空操作（OpenProcess 失败即视为无需再杀）。

#include <debug/test.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "network/api/http_client.hpp"
#include "network/api/http_server.hpp"
#include "network/network.hpp"
#include "thread/pool.hpp"

#include "config/path_text.h"
#include "registry/run_registry.h"
#include "resource/resource_api.h"
#include "resource/resource_gate.h"

namespace fs = std::filesystem;

namespace {

using network::http::request;
using network::http::response;

const std::string kCtlToken = "sk-12345678901234567890123456789012";
// 每个用例独立任务 token（避免共享注册表互相干扰）
const std::string kTaskToken = "sk-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
const std::string kTaskTokenReject = "sk-cccccccccccccccccccccccccccccccc";
const std::string kTaskTokenAlias = "sk-dddddddddddddddddddddddddddddddd";
// 门1 修复用例：外部 acquire 场景下 run_token（灵枢生成）与外部回显的
// decision.task_token 是两个不同 token，条目需同时登记两者。
const std::string kRunTokenExternal = "sk-eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
const std::string kExternalTokenExternal = "sk-ffffffffffffffffffffffffffffffff";
const std::string kRunTokenFallback = "sk-11111111111111111111111111111111";
const std::string kExternalTokenFallback = "sk-22222222222222222222222222222222";

// ---- 进程身份确认桩状态（C6 质量门②）----
std::int64_t g_verified_pid = 0;
std::string g_verified_model;
int g_verify_calls = 0;
bool g_verify_result = true;

bool identity_verifier_stub(std::int64_t pid, const std::string& model) {
    ++g_verify_calls;
    g_verified_pid = pid;
    g_verified_model = model;
    return g_verify_result;
}

// ---- 外部预算撤销桩（T3 release 钩子，质量门①）----
std::string g_released_external_token;
int g_release_calls = 0;

void release_hook_stub(const std::string& task_token) {
    ++g_release_calls;
    g_released_external_token = task_token;
}

void reset_stubs() {
    g_verified_pid = 0;
    g_verified_model.clear();
    g_verify_calls = 0;
    g_verify_result = true;
    g_released_external_token.clear();
    g_release_calls = 0;
}

/// 进程级共享 exe_dir（路由只注册一次，handler 以该目录查 run_registry.json）。
/// 用例间用各自独立的任务 token 隔离，不复用 token。
const fs::path& fixture_exe_dir() {
    static const fs::path dir = [] {
        const fs::path p = fs::temp_directory_path() / lingshu::path_from_utf8("lingshu_unload_shared");
        std::error_code ec;
        fs::remove_all(p, ec);
        fs::create_directories(p, ec);
        return p;
    }();
    return dir;
}

/// 进程级共享 fixture：server 长期存活，避免 T6 已记录的 http_server 高频启停
/// use-after-free 窗口（tcp_server accept 捕获裸 this）。只注册一次路由，用例间
/// 用各自独立的临时 exe_dir / 注册表路径隔离。
struct Fixture {
    network::api::http_server server;
    network::api::http_client client;
    std::string base_url;

    Fixture()
        : server([] {
              network::api::http_server_config cfg;
              cfg.host = "127.0.0.1";
              cfg.port = 0;  // 自动分配，规避保护区端口
              return cfg;
          }()),
          client(network::api::http_client_config{}) {
        DEBUG_EXPECT_TRUE(server.start());
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        base_url = "http://127.0.0.1:" + std::to_string(server.config().port);
        network::api::http_client_config cfg;
        cfg.base_url = base_url;
        cfg.keep_alive = false;
        client = network::api::http_client(cfg);
    }

    request make_request(network::http::method m, const std::string& path,
                         const std::string& body = "", bool with_ctl = true) {
        request req;
        req.set_method(m);
        req.set_url(base_url + path);
        if (with_ctl) {
            req.set_header("Authorization", "Bearer " + kCtlToken);
        }
        if (!body.empty()) {
            req.set_body(body, "application/json");
        }
        return req;
    }
};

Fixture& shared_fixture() {
    static Fixture fx;
    static const bool registered = [&] {
        lingshu::register_resource_routes(fx.server, fixture_exe_dir(), kCtlToken);
        lingshu::set_unload_identity_verifier_for_test(&identity_verifier_stub);
        lingshu::set_external_release_hook(&release_hook_stub);
        return true;
    }();
    (void)registered;
    return fx;
}

std::string unload_body(const std::string& token, const std::string& field = "run_token") {
    return "{\"" + field + "\":\"" + token + "\"}";
}

/// 登记一条会话：PID 用一个不可能存在的固定值（C6 桩验证，绝不真杀）。
void register_fake_session(const fs::path& dir, const std::string& token, std::int64_t pid) {
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    lingshu::RunRegistryEntry entry;
    entry.run_token = token;
    entry.model = "test-model";
    entry.pid = pid;
    DEBUG_EXPECT_TRUE(registry.register_entry(entry, error));
}

/// 登记一条外部 acquire 场景的会话：run_token 由灵枢生成，external_task_token
/// 是外部回显的任务 token（v1_runtime 登记时与 LoadedModel.external_task_token 同源）。
void register_fake_session_with_external(const fs::path& dir, const std::string& run_token,
                                         const std::string& external_token, std::int64_t pid) {
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    lingshu::RunRegistryEntry entry;
    entry.run_token = run_token;
    entry.external_task_token = external_token;
    entry.model = "test-model";
    entry.pid = pid;
    DEBUG_EXPECT_TRUE(registry.register_entry(entry, error));
}

} // namespace

// ① 按任务 token 卸载：桩确认身份 → 终止路径触发 → 注册表清理 + 外部预算撤销。
DEBUG_TEST(lingshu_external_unload, unload_by_token_cleans_all) {
    reset_stubs();
    const fs::path dir = fixture_exe_dir();
    const std::int64_t fake_pid = 2147483646;  // 不存在的高 PID，terminate 是空操作
    register_fake_session(dir, kTaskToken, fake_pid);

    Fixture& fx = shared_fixture();
    const response resp = fx.client.send(
        fx.make_request(network::http::method::post, "/api/resource/unload",
                        unload_body(kTaskToken)));

    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.body.find("\"code\":0") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"unloaded\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"identity_confirmed\":true") != std::string::npos);
    // 身份确认桩确实收到注册表条目的 PID/模型（而非端口扫描结果）。
    DEBUG_EXPECT_EQ(g_verify_calls, 1);
    DEBUG_EXPECT_EQ(g_verified_pid, fake_pid);
    DEBUG_EXPECT_STREQ(g_verified_model.c_str(), "test-model");
    // 注册表清理：token 与 pid 两条通道都应查不到。
    lingshu::RunRegistry registry(dir / "run_registry.json");
    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_token(kTaskToken, after));
    DEBUG_EXPECT_TRUE(!registry.query_by_pid(fake_pid, after));
    // 外部预算撤销：T3 release 钩子收到同一任务 token。
    DEBUG_EXPECT_EQ(g_release_calls, 1);
    DEBUG_EXPECT_STREQ(g_released_external_token.c_str(), kTaskToken.c_str());
}

// ①b 门1 修复：外部以 decision.task_token 调卸载 -> 命中注册表条目（其 run_token
// 是另一个 token）-> 卸载链路走通 -> 外部预算按该 token 撤销（不是 run_token）。
DEBUG_TEST(lingshu_external_unload, unload_by_external_decision_token) {
    reset_stubs();
    const fs::path dir = fixture_exe_dir();
    const std::int64_t fake_pid = 2147483643;  // 不存在的高 PID，terminate 是空操作
    register_fake_session_with_external(dir, kRunTokenExternal, kExternalTokenExternal,
                                        fake_pid);

    Fixture& fx = shared_fixture();
    const response resp = fx.client.send(
        fx.make_request(network::http::method::post, "/api/resource/unload",
                        unload_body(kExternalTokenExternal, "external_task_token")));

    // 修复前该路径必然 404：decision.task_token 不在 run_token 字段里。
    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.body.find("\"code\":0") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"unloaded\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"identity_confirmed\":true") != std::string::npos);
    // 身份确认桩收到的是命中条目的 PID/模型（C6：来自注册表，不是端口扫描）。
    DEBUG_EXPECT_EQ(g_verify_calls, 1);
    DEBUG_EXPECT_EQ(g_verified_pid, fake_pid);
    DEBUG_EXPECT_STREQ(g_verified_model.c_str(), "test-model");
    // 注册表清理：run_token 与 external_task_token 两条通道都查不到。
    lingshu::RunRegistry registry(dir / "run_registry.json");
    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_token(kRunTokenExternal, after));
    DEBUG_EXPECT_TRUE(!registry.query_by_external_task_token(kExternalTokenExternal, after));
    // 外部预算撤销键与 T3 记账键一致：release 钩子收到 external_task_token。
    DEBUG_EXPECT_EQ(g_release_calls, 1);
    DEBUG_EXPECT_STREQ(g_released_external_token.c_str(), kExternalTokenExternal.c_str());
}

// ①c 撤销键一致性：外部会话即使按 run_token 卸载（管理通道回退），外部预算
// 仍按条目登记的 external_task_token 撤销，不拿 run_token 当撤销键。
DEBUG_TEST(lingshu_external_unload, unload_by_run_token_revokes_external_key) {
    reset_stubs();
    const fs::path dir = fixture_exe_dir();
    const std::int64_t fake_pid = 2147483642;  // 不存在的高 PID，terminate 是空操作
    register_fake_session_with_external(dir, kRunTokenFallback, kExternalTokenFallback,
                                        fake_pid);

    Fixture& fx = shared_fixture();
    const response resp = fx.client.send(
        fx.make_request(network::http::method::post, "/api/resource/unload",
                        unload_body(kRunTokenFallback)));

    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.body.find("\"unloaded\":true") != std::string::npos);
    lingshu::RunRegistry registry(dir / "run_registry.json");
    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_token(kRunTokenFallback, after));
    DEBUG_EXPECT_EQ(g_release_calls, 1);
    DEBUG_EXPECT_STREQ(g_released_external_token.c_str(), kExternalTokenFallback.c_str());
}

// ② 身份确认失败时绝不终止（C6：无端口扫描、无按端口杀进程路径）。
DEBUG_TEST(lingshu_external_unload, identity_rejection_never_terminates) {
    reset_stubs();
    g_verify_result = false;  // 桩拒绝：PID 身份无法确认
    const fs::path dir = fixture_exe_dir();
    const std::int64_t fake_pid = 2147483645;
    register_fake_session(dir, kTaskTokenReject, fake_pid);

    Fixture& fx = shared_fixture();
    const response resp = fx.client.send(
        fx.make_request(network::http::method::post, "/api/resource/unload",
                        unload_body(kTaskTokenReject)));

    DEBUG_EXPECT_EQ(g_verify_calls, 1);
    DEBUG_EXPECT_TRUE(resp.body.find("\"identity_confirmed\":false") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"process_terminated\":false") != std::string::npos);
    // 身份未确认仍清条目与撤销预算（避免残留死 PID 脏条目），但绝不终止进程。
    lingshu::RunRegistry registry(dir / "run_registry.json");
    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_token(kTaskTokenReject, after));
    DEBUG_EXPECT_EQ(g_release_calls, 1);
    g_verify_result = true;
}

// ②b 代码级证据：外部协调器字段别名 external_task_token 走同一 token 通道。
DEBUG_TEST(lingshu_external_unload, external_task_token_alias) {
    reset_stubs();
    const fs::path dir = fixture_exe_dir();
    register_fake_session(dir, kTaskTokenAlias, 2147483644);

    Fixture& fx = shared_fixture();
    const response resp = fx.client.send(
        fx.make_request(network::http::method::post, "/api/resource/unload",
                        unload_body(kTaskTokenAlias, "external_task_token")));

    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.body.find("\"unloaded\":true") != std::string::npos);
    DEBUG_EXPECT_EQ(g_release_calls, 1);
    DEBUG_EXPECT_STREQ(g_released_external_token.c_str(), kTaskTokenAlias.c_str());
}

// ③ token 校验失败退 3 语义不变：Bearer 鉴权 401 / 任务 token 非法 400 / 未知 404 / 方法 405。
DEBUG_TEST(lingshu_external_unload, token_failures_preserve_semantics) {
    reset_stubs();
    Fixture& fx = shared_fixture();

    // Bearer 缺失 → 401，体 code:401，且身份桩与 release 钩子均未被调用。
    request no_auth = fx.make_request(network::http::method::post, "/api/resource/unload",
                                      unload_body(kTaskToken), /*with_ctl=*/false);
    response unauth = fx.client.send(no_auth);
    DEBUG_EXPECT_EQ(unauth.status_code, 401);
    DEBUG_EXPECT_TRUE(unauth.body.find("\"code\":401") != std::string::npos);
    DEBUG_EXPECT_EQ(g_verify_calls, 0);
    DEBUG_EXPECT_EQ(g_release_calls, 0);

    // Bearer 错 → 401。
    request bad_auth = fx.make_request(network::http::method::post, "/api/resource/unload",
                                       unload_body(kTaskToken), /*with_ctl=*/false);
    bad_auth.set_header("Authorization", "Bearer sk-00000000000000000000000000000000");
    DEBUG_EXPECT_EQ(fx.client.send(bad_auth).status_code, 401);

    // 缺任务 token → 400。
    response missing = fx.client.send(fx.make_request(
        network::http::method::post, "/api/resource/unload", "{}"));
    DEBUG_EXPECT_EQ(missing.status_code, 400);
    DEBUG_EXPECT_TRUE(missing.body.find("\"code\":400") != std::string::npos);

    // 任务 token 格式非法 → 400。
    response bad_token = fx.client.send(fx.make_request(
        network::http::method::post, "/api/resource/unload", unload_body("not-a-valid-token")));
    DEBUG_EXPECT_EQ(bad_token.status_code, 400);

    // 合法但未登记的任务 token → 404。
    response unknown = fx.client.send(fx.make_request(
        network::http::method::post, "/api/resource/unload",
        unload_body("sk-bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb")));
    DEBUG_EXPECT_EQ(unknown.status_code, 404);
    DEBUG_EXPECT_TRUE(unknown.body.find("\"code\":404") != std::string::npos);

    // 非 POST 方法 → 405（Allow: POST）。
    response get = fx.client.send(fx.make_request(network::http::method::get,
                                                  "/api/resource/unload"));
    DEBUG_EXPECT_EQ(get.status_code, 405);
    DEBUG_EXPECT_STREQ(get.headers.at("Allow").c_str(), "POST");

    DEBUG_EXPECT_EQ(g_verify_calls, 0);
    DEBUG_EXPECT_EQ(g_release_calls, 0);
}

int main(int argc, char** argv) {
    network::network_init net_init;
    thread::get_pool().init();
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
