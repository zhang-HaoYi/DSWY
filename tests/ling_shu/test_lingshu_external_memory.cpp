/// @file test_lingshu_external_memory.cpp
/// @brief T3 外部内存调控接口与任务 token 协议测试（debug::test 框架）
///
/// 覆盖质量门：
/// - 注册信息进程内存态：注册 / 读取 / 清空（重启失效口径）
/// - 注册→acquire→release 闭环（假外部服务桩）：仅 allowed + 回显一致 task_token 才放行
/// - fail-closed：不可达 / 拒绝 / 非法响应 / token 不一致一律 rejected
/// - 任务 token 与 ctl token 独立：灵枢生成权威、外部只回显、两次不同
/// - config 四键：白名单可写可读回 / 非法值拒绝 / 键表可见
/// - 闸门钩子：外部放行旁路内部预算、不拉起 llama（此处只验证闸门决策）

#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// 网络头先行：保证 winsock2 -> windows.h 包含顺序
#include "network/api/http_client.hpp"
#include "network/api/http_server.hpp"
#include "network/network.hpp"

#include "config/lingshu_config.h"
#include "parser/json/json_value.h"
#include "resource/external_memory_client.h"
#include "resource/resource_gate.h"

namespace fs = std::filesystem;

namespace {

// ---- 挂起外部桩：accept 后永不回包，用于钉住 external_memory_timeout_ms 的硬截止 ----
// 直接用平台 socket：http_server 只能在 handler 里回包，无法表达「接受连接但不回应」。
#ifdef _WIN32
using stub_socket_t = SOCKET;
constexpr stub_socket_t kStubInvalid = INVALID_SOCKET;
#else
using stub_socket_t = int;
constexpr stub_socket_t kStubInvalid = -1;
#endif

void stub_close(stub_socket_t socket) {
    if (socket == kStubInvalid) {
        return;
    }
#ifdef _WIN32
    ::closesocket(socket);
#else
    ::close(socket);
#endif
}

class HangingStub {
public:
    /// 一条被接受但永不应答的连接：hold_ms 到点（或 stop() 通知）才关闭，
    /// 从而让客户端在整个等待窗口内都收不到任何字节（真实外部挂起形态）。
    struct Connection {
        stub_socket_t socket = kStubInvalid;
        std::mutex mutex;
        std::condition_variable cv;
        bool stopping = false;
        bool closed = false;
        std::thread holder;
    };

    ~HangingStub() { stop(); }

    /// hold_ms = 0 表示一直挂着直到 stop()；大于 0 表示挂起该时长后关闭连接
    bool start(int hold_ms = 0) {
        hold_ms_ = hold_ms;
        stub_socket_t listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == kStubInvalid) {
            return false;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            stub_close(listener);
            return false;
        }
        if (::listen(listener, 4) != 0) {
            stub_close(listener);
            return false;
        }
        sockaddr_in bound{};
#ifdef _WIN32
        int bound_len = sizeof(bound);
#else
        socklen_t bound_len = sizeof(bound);
#endif
        if (::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &bound_len) != 0) {
            stub_close(listener);
            return false;
        }
        port_ = ntohs(bound.sin_port);
        listener_ = listener;
        thread_ = std::thread([this]() { accept_loop(); });
        return true;
    }

    /// 停止：先唤醒 accept、join accept 线程，再通知各挂起连接关闭并等守候线程退出
    /// （关闭后客户端里阻塞的 recv 立刻返回，不会留下悬挂线程）。
    void stop() {
        if (listener_ == kStubInvalid) {
            return;
        }
        stopping_ = true;
        stub_socket_t wake = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (wake != kStubInvalid) {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(port_);
            ::connect(wake, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
            stub_close(wake);
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        stub_close(listener_);
        listener_ = kStubInvalid;

        std::vector<std::shared_ptr<Connection>> conns;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            conns = connections_;
        }
        for (const auto& conn : conns) {
            {
                std::lock_guard<std::mutex> lock(conn->mutex);
                conn->stopping = true;
            }
            conn->cv.notify_all();
            if (conn->holder.joinable()) {
                conn->holder.join();
            }
            close_socket(conn);
        }
    }

    std::uint16_t port() const { return port_; }
    int accepted() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return static_cast<int>(connections_.size());
    }

private:
    /// 只关闭一次：守候线程与 stop() 可能竞争同一句柄，
    /// 重复 closesocket 会误关被系统回收复用的句柄
    static void close_socket(const std::shared_ptr<Connection>& conn) {
        if (!conn->closed) {
            conn->closed = true;
            stub_close(conn->socket);
        }
    }

    void accept_loop() {
        while (!stopping_) {
            stub_socket_t client = ::accept(listener_, nullptr, nullptr);
            if (client == kStubInvalid) {
                return;
            }
            if (stopping_) {
                stub_close(client);
                return;
            }
            auto conn = std::make_shared<Connection>();
            conn->socket = client;
            const int hold = hold_ms_;
            // 守候线程：挂起到点则关闭（hold>0），否则等 stop() 通知
            conn->holder = std::thread([conn, hold]() {
                std::unique_lock<std::mutex> lock(conn->mutex);
                if (hold > 0) {
                    conn->cv.wait_for(lock, std::chrono::milliseconds(hold),
                                      [&conn]() { return conn->stopping; });
                } else {
                    conn->cv.wait(lock, [&conn]() { return conn->stopping; });
                }
                lock.unlock();
                close_socket(conn);
            });
            std::lock_guard<std::mutex> lock(mutex_);
            connections_.push_back(conn);
        }
    }

    stub_socket_t listener_ = kStubInvalid;
    std::uint16_t port_ = 0;
    int hold_ms_ = 0;
    std::thread thread_;
    std::atomic<bool> stopping_{false};
    mutable std::mutex mutex_;
    std::vector<std::shared_ptr<Connection>> connections_;
};

// ---- 假外部服务桩：进程内模拟 {base_url}/acquire 与 {base_url}/release ----
struct FakeExternal {
    enum class Mode { kAllow, kReject, kUnreachable, kBadJson, kTokenMismatch };
    Mode mode = Mode::kAllow;
    std::string last_acquire_token;
    std::string last_release_token;
    int acquire_calls = 0;
    int release_calls = 0;
    std::string last_acquire_body;
    std::string last_acquire_auth;
    std::string last_release_auth;
};

FakeExternal g_fake;

bool fake_post(const std::string& url, const std::string& body,
               const std::string& auth_token, int /*timeout_ms*/,
               lingshu::ExternalHttpResponse& response, std::string& error) {
    const bool is_acquire = url.size() >= 7 &&
                            url.compare(url.size() - 7, 7, "acquire") == 0;
    if (is_acquire) {
        ++g_fake.acquire_calls;
        g_fake.last_acquire_body = body;
        g_fake.last_acquire_auth = auth_token;
        if (g_fake.mode == FakeExternal::Mode::kUnreachable) {
            error = "connection refused";
            return false;
        }
        if (g_fake.mode == FakeExternal::Mode::kBadJson) {
            response.status_code = 200;
            response.body = "not-json";
            return true;
        }
        // 从请求体取回灵枢生成的 task_token（外部只回显，不生成）
        // 用真 JSON 解析，因为 generate_sk_token 可能含引号/反斜杠等需转义字符
        std::string token;
        try {
            const auto parsed = parser::json::json_value::parse(body);
            if (parsed.is_object() && parsed["task_token"].is_string()) {
                token = parsed["task_token"].as_string();
            }
        } catch (...) {
            error = "fake acquire body not json";
            return false;
        }
        g_fake.last_acquire_token = token;
        const bool allowed = g_fake.mode == FakeExternal::Mode::kAllow;
        const std::string echo = g_fake.mode == FakeExternal::Mode::kTokenMismatch
                                     ? std::string("sk-forged-token")
                                     : token;
        response.status_code = 200;
        parser::json::json_value::object_type out;
        out["allowed"] = parser::json::json_value(allowed);
        out["task_token"] = parser::json::json_value(echo);
        response.body = parser::json::json_value(std::move(out)).serialize();
        return true;
    }
    ++g_fake.release_calls;
    g_fake.last_release_auth = auth_token;
    try {
        const auto parsed = parser::json::json_value::parse(body);
        if (parsed.is_object() && parsed["task_token"].is_string()) {
            g_fake.last_release_token = parsed["task_token"].as_string();
        }
    } catch (...) {
        error = "fake release body not json";
        return false;
    }
    response.status_code = 200;
    parser::json::json_value::object_type out;
    out["released"] = parser::json::json_value(true);
    response.body = parser::json::json_value(std::move(out)).serialize();
    return true;
}

void reset_fake(FakeExternal::Mode mode = FakeExternal::Mode::kAllow) {
    g_fake = FakeExternal{};
    g_fake.mode = mode;
}

lingshu::ResourceRequirement make_requirement() {
    lingshu::ResourceRequirement req;
    req.input_valid = true;
    req.vram_bytes = 256ULL * 1024ULL * 1024ULL;
    req.ram_bytes = 512ULL * 1024ULL * 1024ULL;
    req.kv_cache_bytes = 64ULL * 1024ULL * 1024ULL;
    req.weights_bytes = 512ULL * 1024ULL * 1024ULL;
    req.hidden_estimate = 4096;
    return req;
}

fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / fs::path(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

} // namespace

// 注册信息进程内存态：注册 / 读取 / 清空
DEBUG_TEST(lingshu_external_memory, registration_process_memory) {
    lingshu::external_clear_registration();
    lingshu::ExternalRegistration out;
    DEBUG_EXPECT_FALSE(lingshu::external_registered(out));

    std::string error;
    DEBUG_EXPECT_FALSE(lingshu::external_register("", "cb", error));
    DEBUG_EXPECT_FALSE(error.empty());

    DEBUG_EXPECT_TRUE(lingshu::external_register("http://127.0.0.1:9999", "cb-token", error));
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(lingshu::external_registered(out));
    DEBUG_EXPECT_EQ(out.base_url, std::string("http://127.0.0.1:9999"));
    DEBUG_EXPECT_EQ(out.callback_token, std::string("cb-token"));

    // 幂等覆盖
    DEBUG_EXPECT_TRUE(lingshu::external_register("http://127.0.0.1:10000", "", error));
    DEBUG_EXPECT_TRUE(lingshu::external_registered(out));
    DEBUG_EXPECT_EQ(out.base_url, std::string("http://127.0.0.1:10000"));

    lingshu::external_clear_registration();
    DEBUG_EXPECT_FALSE(lingshu::external_registered(out));
}

// 任务 token：灵枢生成权威、格式合法、两次不同（与 ctl token 独立）
DEBUG_TEST(lingshu_external_memory, task_token_independent) {
    const std::string t1 = lingshu::external_make_task_token();
    const std::string t2 = lingshu::external_make_task_token();
    DEBUG_EXPECT_FALSE(t1.empty());
    DEBUG_EXPECT_FALSE(t2.empty());
    DEBUG_EXPECT_TRUE(t1 != t2);
    // ctl token 是 role_server 独立全局，任务 token 从不写入它：这里断言任务 token
    // 是独立 sk token 且不等于一个模拟 ctl token
    const std::string simulate_ctl_token = lingshu::external_make_task_token();
    DEBUG_EXPECT_TRUE(t1 != simulate_ctl_token);
}

// 注册→acquire→release 闭环：仅 allowed + 回显一致才放行
DEBUG_TEST(lingshu_external_memory, closed_loop_allow_and_release) {
    reset_fake();
    lingshu::set_external_http_post_for_test(fake_post);
    lingshu::install_external_gate_hooks();
    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::external_register("http://fake-external", "cb", error));

    DEBUG_EXPECT_TRUE(g_fake.acquire_calls == 0);
    const lingshu::GateDecision decision = lingshu::try_acquire(make_requirement());
    DEBUG_EXPECT_TRUE(decision.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                    static_cast<int>(lingshu::GateStatus::ok));
    DEBUG_EXPECT_TRUE(decision.task_token == g_fake.last_acquire_token);
    DEBUG_EXPECT_TRUE(!decision.task_token.empty());
    DEBUG_EXPECT_TRUE(g_fake.acquire_calls == 1);
    // P4：acquire 必须携带 callback_token（与 release 鉴权口径对称）
    DEBUG_EXPECT_EQ(g_fake.last_acquire_auth, std::string("cb"));

    // 外部放行旁路内部预算：内部记账不增加
    const auto committed = lingshu::current_committed_bytes();
    DEBUG_EXPECT_TRUE(committed.first == 0 && committed.second == 0);

    // release 上传撤销 token
    lingshu::release_external_token(decision.task_token);
    DEBUG_EXPECT_TRUE(g_fake.release_calls == 1);
    DEBUG_EXPECT_EQ(g_fake.last_release_token, decision.task_token);
    DEBUG_EXPECT_EQ(g_fake.last_release_auth, std::string("cb"));

    lingshu::external_clear_registration();
    lingshu::uninstall_external_gate_hooks();
    lingshu::set_external_http_post_for_test(nullptr);
}

// fail-closed：外部不可达/拒绝/非法响应/token 不一致一律 rejected
DEBUG_TEST(lingshu_external_memory, fail_closed_modes) {
    const FakeExternal::Mode modes[] = {
        FakeExternal::Mode::kUnreachable,
        FakeExternal::Mode::kReject,
        FakeExternal::Mode::kBadJson,
        FakeExternal::Mode::kTokenMismatch,
    };
    lingshu::set_external_http_post_for_test(fake_post);
    lingshu::install_external_gate_hooks();
    for (FakeExternal::Mode mode : modes) {
        reset_fake(mode);
        std::string error;
        DEBUG_EXPECT_TRUE(lingshu::external_register("http://fake-external", "", error));
        const lingshu::GateDecision decision = lingshu::try_acquire(make_requirement());
        DEBUG_EXPECT_FALSE(decision.allowed);
        DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                        static_cast<int>(lingshu::GateStatus::rejected));
        DEBUG_EXPECT_TRUE(decision.task_token.empty());
        DEBUG_EXPECT_FALSE(decision.reason.empty());
        lingshu::external_clear_registration();
    }
    lingshu::uninstall_external_gate_hooks();
    lingshu::set_external_http_post_for_test(nullptr);
}

// 未注册时回退内部预算（钩子返回 false → try_acquire 走内部）
DEBUG_TEST(lingshu_external_memory, unregistered_falls_back_internal) {
    lingshu::external_clear_registration();
    lingshu::install_external_gate_hooks();
    lingshu::set_external_snapshot(([] {
        lingshu::ResourceSnapshot s;
        s.ram_valid = true;
        s.ram_total_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
        s.ram_available_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
        s.gpu_available = true;
        s.total_vram_bytes = 8ULL * 1024ULL * 1024ULL * 1024ULL;
        return s;
    })());
    const lingshu::GateDecision decision = lingshu::try_acquire(make_requirement());
    DEBUG_EXPECT_TRUE(decision.allowed);
    DEBUG_EXPECT_TRUE(decision.task_token.empty());
    DEBUG_EXPECT_TRUE(lingshu::current_committed_bytes().first > 0);
    lingshu::release(make_requirement());
    lingshu::clear_external_snapshot();
    lingshu::uninstall_external_gate_hooks();
}

// config 四键：白名单可写可读回 / 非法值拒绝 / 键表可见
DEBUG_TEST(lingshu_external_memory, config_keys_roundtrip) {
    const fs::path dir = make_test_dir("lingshu_external_config");
    std::string error;

    const std::vector<std::pair<std::string, std::string>> valid = {
        {"external_memory_control", "1"},
        {"external_memory_base_url", "http://127.0.0.1:9000"},
        {"external_memory_timeout_ms", "3500"},
        {"external_callback_token", "cb"},
    };
    DEBUG_EXPECT_TRUE(lingshu::write_config_pairs(dir, valid, error));
    DEBUG_EXPECT_TRUE(error.empty());
    const lingshu::LingshuConfig cfg = lingshu::load_config(dir);
    DEBUG_EXPECT_TRUE(cfg.external_memory_control);
    DEBUG_EXPECT_EQ(cfg.external_memory_base_url, std::string("http://127.0.0.1:9000"));
    DEBUG_EXPECT_EQ(cfg.external_memory_timeout_ms, 3500);
    DEBUG_EXPECT_EQ(cfg.external_callback_token, std::string("cb"));

    // 非法值拒绝
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(
        dir, {{"external_memory_control", "2"}}, error));
    DEBUG_EXPECT_FALSE(error.empty());
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(
        dir, {{"external_memory_timeout_ms", "0"}}, error));
    DEBUG_EXPECT_FALSE(lingshu::write_config_pairs(
        dir, {{"external_memory_base_url", ""}}, error));

    // 键表可见
    const auto keys = lingshu::external_config_keys();
    DEBUG_EXPECT_EQ(keys.size(), std::size_t(4));
    bool has_control = false;
    for (const auto& key : keys) {
        if (key == "external_memory_control") has_control = true;
    }
    DEBUG_EXPECT_TRUE(has_control);
}

// 真 socket 集成：本地 http_server 桩捕获 /acquire、/release 路径与鉴权头。
// 不再替换整个 ExternalHttpPost 层，走 default_http_post 真实网络回环
// （覆盖 P1：base_url 必须填对，否则会发往 :80 而无命中）。
DEBUG_TEST(lingshu_external_memory, real_socket_acquire_release) {
    lingshu::external_clear_registration();
    lingshu::set_external_http_post_for_test(nullptr);
    lingshu::install_external_gate_hooks();

    network::api::http_server server([] {
        network::api::http_server_config cfg;
        cfg.host = "127.0.0.1";
        cfg.port = 0;
        return cfg;
    }());
    DEBUG_EXPECT_TRUE(server.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(120));

    struct Observed {
        std::string acquire_path;
        std::string acquire_auth;
        std::string acquire_token;
        std::string release_path;
        std::string release_auth;
        std::string release_token;
        int acquire_hits = 0;
        int release_hits = 0;
    } observed;

    server.get("/acquire", [&observed](const network::http::request& req) {
        ++observed.acquire_hits;
        observed.acquire_path = req.url_;
        auto it = req.headers.find("Authorization");
        if (it != req.headers.end()) {
            observed.acquire_auth = it->second;
        }
        try {
            const auto parsed = parser::json::json_value::parse(req.body);
            if (parsed.is_object() && parsed["task_token"].is_string()) {
                observed.acquire_token = parsed["task_token"].as_string();
            }
        } catch (...) {
        }
        network::http::response resp;
        resp.status_code = 200;
        resp.reason_phrase = network::http::default_reason_phrase(200);
        resp.headers["Content-Type"] = "application/json";
        // 外部只回显灵枢生成的 task_token
        parser::json::json_value::object_type out;
        out["allowed"] = parser::json::json_value(true);
        out["task_token"] = parser::json::json_value(observed.acquire_token);
        resp.body = parser::json::json_value(std::move(out)).serialize();
        return resp;
    });
    server.get("/release", [&observed](const network::http::request& req) {
        ++observed.release_hits;
        observed.release_path = req.url_;
        auto it = req.headers.find("Authorization");
        if (it != req.headers.end()) {
            observed.release_auth = it->second;
        }
        try {
            const auto parsed = parser::json::json_value::parse(req.body);
            if (parsed.is_object() && parsed["task_token"].is_string()) {
                observed.release_token = parsed["task_token"].as_string();
            }
        } catch (...) {
        }
        network::http::response resp;
        resp.status_code = 200;
        resp.reason_phrase = network::http::default_reason_phrase(200);
        resp.body = "{\"released\":true}";
        return resp;
    });

    const std::string base_url = "http://127.0.0.1:" + std::to_string(server.config().port);
    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::external_register(base_url, "cb-token", error));
    const lingshu::GateDecision decision = lingshu::try_acquire(make_requirement());
    DEBUG_EXPECT_TRUE(decision.allowed);
    DEBUG_EXPECT_TRUE(decision.task_token == observed.acquire_token);
    lingshu::release_external_token(decision.task_token);

    DEBUG_EXPECT_EQ(observed.acquire_hits, 1);
    DEBUG_EXPECT_EQ(observed.release_hits, 1);
    DEBUG_EXPECT_TRUE(observed.acquire_path.find("/acquire") != std::string::npos);
    DEBUG_EXPECT_TRUE(observed.release_path.find("/release") != std::string::npos);
    DEBUG_EXPECT_EQ(observed.acquire_auth, std::string("Bearer cb-token"));
    DEBUG_EXPECT_EQ(observed.release_auth, std::string("Bearer cb-token"));
    DEBUG_EXPECT_EQ(observed.release_token, decision.task_token);

    lingshu::external_clear_registration();
    lingshu::uninstall_external_gate_hooks();
    // server 析构会自动调用 http_server::stop()（src/network/api/http_server.cpp:52-64），
    // 不在这里显式 stop 是因为本用例的 handler 都是毫秒级返回。真实风险口径：
    // stop() 在 kStreamStopTimeout=2000ms 后 detach 在途 handler（http_server.cpp:191-213），
    // 而 tcp_server::stop 只 join accept_thread_、不 join 线程池派发的 handle_client
    // （src/network/tcp_server.cpp:68-85 与 :154-156/200-202）。若后续给本用例加慢 handler，
    // 会暴露该既有窗口，需连同 T1 一起处置。
    (void)server;
}

// 注册端点 401/405/400/200 四态：直接调共享 handler，覆盖真实判定逻辑
DEBUG_TEST(lingshu_external_memory, register_endpoint_four_states) {
    const std::string ctl_token = "sk-12345678901234567890123456789012";
    lingshu::external_clear_registration();

    network::http::request req;
    req.set_method(network::http::method::post);
    req.set_url("http://127.0.0.1/api/resource/external/register");
    req.set_header("Authorization", "Bearer " + ctl_token);
    req.set_body("{\"base_url\":\"http://127.0.0.1:9999\",\"callback_token\":\"cb\"}",
                 "application/json");
    network::http::response resp = lingshu::handle_external_register(req, ctl_token);
    DEBUG_EXPECT_EQ(resp.status_code, 200);
    lingshu::ExternalRegistration out;
    DEBUG_EXPECT_TRUE(lingshu::external_registered(out));
    DEBUG_EXPECT_EQ(out.base_url, std::string("http://127.0.0.1:9999"));

    // 401：无 Authorization
    network::http::request no_auth = req;
    no_auth.headers.erase("Authorization");
    resp = lingshu::handle_external_register(no_auth, ctl_token);
    DEBUG_EXPECT_EQ(resp.status_code, 401);

    // 405：GET
    network::http::request get_req = req;
    get_req.set_method(network::http::method::get);
    resp = lingshu::handle_external_register(get_req, ctl_token);
    DEBUG_EXPECT_EQ(resp.status_code, 405);
    DEBUG_EXPECT_EQ(resp.headers["Allow"], std::string("POST"));

    // 400：非法 JSON / 缺 base_url
    network::http::request bad_json = req;
    bad_json.set_body("not-json", "application/json");
    resp = lingshu::handle_external_register(bad_json, ctl_token);
    DEBUG_EXPECT_EQ(resp.status_code, 400);
    network::http::request missing = req;
    missing.set_body("{\"callback_token\":\"cb\"}", "application/json");
    resp = lingshu::handle_external_register(missing, ctl_token);
    DEBUG_EXPECT_EQ(resp.status_code, 400);

    lingshu::external_clear_registration();
}

// 必修 1：external_memory_timeout_ms 必须是硬截止。
// 桩在 accept 之后永不回包（真实外部挂起），断言 acquire 在 deadline 附近返回
// rejected，耗时不得随挂起时长线性增长，且 fail-closed 不降级内部预算。
DEBUG_TEST(lingshu_external_memory, acquire_times_out_on_hanging_stub) {
    constexpr int kTimeoutMs = 1500;
    // 允许的上界：deadline(1500) + 宽限(250) + 线程调度/网络建连余量。
    // 关键判据是「与挂起时长无关」：历史上这里是 12s/30s/无界。
    constexpr long long kElapsedUpperBoundMs = kTimeoutMs + 1500;

    reset_fake();
    lingshu::set_external_http_post_for_test(nullptr);  // 走真实 default 客户端
    lingshu::install_external_gate_hooks();
    lingshu::ExternalMemoryConfig cfg;
    cfg.control = true;
    cfg.timeout_ms = kTimeoutMs;
    lingshu::configure_external_memory(cfg);

    HangingStub stub;
    DEBUG_EXPECT_TRUE(stub.start());

    std::string error;
    const std::string base_url = "http://127.0.0.1:" + std::to_string(stub.port());
    DEBUG_EXPECT_TRUE(lingshu::external_register(base_url, "cb-hang", error));

    const auto started = std::chrono::steady_clock::now();
    const lingshu::GateDecision decision = lingshu::try_acquire(make_requirement());
    const long long elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();

    // 先停桩（join accept 线程后再读计数，避免与 accept 竞争）
    stub.stop();

    // fail-closed：rejected + 无任务 token + 有原因
    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                    static_cast<int>(lingshu::GateStatus::rejected));
    DEBUG_EXPECT_TRUE(decision.task_token.empty());
    DEBUG_EXPECT_FALSE(decision.reason.empty());
    // 硬截止：耗时封顶，不随挂起时长增长
    DEBUG_EXPECT_TRUE(elapsed_ms < kElapsedUpperBoundMs);
    // 不降级旁路内部预算（C10）：外部拒绝时内部记账必须仍为 0
    const auto committed = lingshu::current_committed_bytes();
    DEBUG_EXPECT_TRUE(committed.first == 0 && committed.second == 0);
    // 桩至少被连过一次（证明确实打到了外部而非本地短路）
    DEBUG_EXPECT_TRUE(stub.accepted() >= 1);

    lingshu::external_clear_registration();
    lingshu::uninstall_external_gate_hooks();
}

// 必修 1 补充：同一桩上顺序多次 acquire（每次重新挂起）耗时不得累加/线性增长。
DEBUG_TEST(lingshu_external_memory, acquire_deadline_repeatable) {
    constexpr int kTimeoutMs = 1200;
    // 两次串行合计上界：2 * (timeout + 宽限) + 余量
    constexpr long long kTotalUpperBoundMs = 2 * kTimeoutMs + 250 * 2 + 1500;

    reset_fake();
    lingshu::set_external_http_post_for_test(nullptr);
    lingshu::install_external_gate_hooks();
    lingshu::ExternalMemoryConfig cfg;
    cfg.control = true;
    cfg.timeout_ms = kTimeoutMs;
    lingshu::configure_external_memory(cfg);

    HangingStub stub;
    DEBUG_EXPECT_TRUE(stub.start());
    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::external_register(
        "http://127.0.0.1:" + std::to_string(stub.port()), "cb-hang", error));

    const auto started = std::chrono::steady_clock::now();
    long long each_ms[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        const lingshu::GateDecision decision = lingshu::try_acquire(make_requirement());
        each_ms[i] = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        DEBUG_EXPECT_FALSE(decision.allowed);
        DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                        static_cast<int>(lingshu::GateStatus::rejected));
    }
    const long long total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();

    DEBUG_EXPECT_TRUE(total_ms < kTotalUpperBoundMs);
    // 第二次不得明显慢于第一次（若线性增长，第二次会累积到 2 倍以上）
    DEBUG_EXPECT_TRUE(each_ms[1] < each_ms[0] * 2 + 500);

    stub.stop();
    lingshu::external_clear_registration();
    lingshu::uninstall_external_gate_hooks();
}

// 必修 1 实测：挂起 12s / 30s / 永不回包三种桩，acquire 耗时必须都封顶在同一量级。
// 历史缺陷形态是耗时随挂起时长线性增长（12s→12149ms、30s→32249ms、永不回包→无界）。
DEBUG_TEST(lingshu_external_memory, acquire_hang_sweep_bounded) {
    constexpr int kTimeoutMs = 1500;
    constexpr long long kElapsedUpperBoundMs = kTimeoutMs + 1500;
    const int hold_ms_list[3] = {12000, 30000, 0};
    const char* hold_label[3] = {"hang_12s", "hang_30s", "hang_forever"};

    reset_fake();
    lingshu::set_external_http_post_for_test(nullptr);
    lingshu::install_external_gate_hooks();
    lingshu::ExternalMemoryConfig cfg;
    cfg.control = true;
    cfg.timeout_ms = kTimeoutMs;
    lingshu::configure_external_memory(cfg);

    for (int i = 0; i < 3; ++i) {
        HangingStub stub;
        DEBUG_EXPECT_TRUE(stub.start(hold_ms_list[i]));
        std::string error;
        DEBUG_EXPECT_TRUE(lingshu::external_register(
            "http://127.0.0.1:" + std::to_string(stub.port()), "cb-hang", error));

        const auto t0 = std::chrono::steady_clock::now();
        const lingshu::GateDecision decision = lingshu::try_acquire(make_requirement());
        const long long elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();

        stub.stop();

        print(MES::_inf, std::string("[T3 超时实测] ") + hold_label[i] +
              " elapsed_ms=" + std::to_string(elapsed_ms));

        DEBUG_EXPECT_FALSE(decision.allowed);
        DEBUG_EXPECT_EQ(static_cast<int>(decision.status),
                        static_cast<int>(lingshu::GateStatus::rejected));
        DEBUG_EXPECT_TRUE(decision.task_token.empty());
        DEBUG_EXPECT_TRUE(elapsed_ms < kElapsedUpperBoundMs);
        const auto committed = lingshu::current_committed_bytes();
        DEBUG_EXPECT_TRUE(committed.first == 0 && committed.second == 0);

        lingshu::external_clear_registration();
    }

    lingshu::uninstall_external_gate_hooks();
}

int main(int argc, char** argv) {
    network::network_init net_init;
    thread::get_pool().init();
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
