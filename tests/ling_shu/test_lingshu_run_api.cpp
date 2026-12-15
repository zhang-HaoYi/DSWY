/// @file test_lingshu_run_api.cpp
/// @brief T6 --run 客户端经后端 /lingshu/v1/chat/completions 真流式集成测试
///
/// 覆盖 T6 质量门里可自动化的部分（本机 llama-server 缺 DLL，llama 用进程内桩）：
/// 1. run_chat_loop（生产代码，与 role_run 运行时同一函数）直连真实后端 v1 路由
///    （stream_route + relay_stream + StreamTransport 中继）到 llama 桩：逐 token
///    输出、多轮、model 名来自调用方；
/// 2. C12：第二轮请求体带第一轮 history（后端无状态，前端滑窗逐轮携带），
///    且桩收到的请求路径是 llama 端点 /v1/chat/completions（证明经后端中继）；
/// 3. C11：v1_auth=false 匿名可访；v1_auth=true 未带令牌被拒（错误经 SSE 到
///    客户端且不打到 llama）、带 Bearer ctl 令牌通过；
/// 4. 后端拒绝（jit=0 且模型未加载）经 SSE 错误载荷透出到客户端 err 通道。
///
/// 夹具口径：进程级共享（三个 http_server 各注册一次、不反复启停），规避
/// tcp_server accept 循环捕获裸 this 的悬空窗口（先例 test_lingshu_resource_api）。
/// C10：本 TU 不直接 include JSON 头。

#include <debug/test.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "network/api/http_server.hpp"
#include "network/network.hpp"
#include "thread/pool.hpp"

#include "config/lingshu_config.h"
#include "roles/run_chat.h"
#include "v1/v1_api.h"
#include "v1/v1_runtime.h"

#include "fake_llama_server.h"

namespace fs = std::filesystem;

namespace {

const std::string kCtlToken = "sk-12345678901234567890123456789012";
const char* kModel = "demo-model";

network::api::http_server_config make_server_config() {
    network::api::http_server_config cfg;
    cfg.host = "127.0.0.1";
    cfg.port = 0;  // 自动分配，规避 C6 端口保护区（绝不碰 8765）
    return cfg;
}

lingshu::test::FakeReply MakeReply(std::vector<std::string> contents) {
    lingshu::test::FakeReply reply;
    reply.contents = std::move(contents);
    return reply;
}

/// 脚本化 ChatIo（与 test_lingshu_run_e2e 同构的最小副本：内存 IO + 脚本行）
struct ScriptedChat {
    std::vector<std::string> lines;
    std::size_t next_line = 0;
    std::string out;
    std::string err;
    lingshu::ChatIo io;

    void arm() {
        io.read_line = [this](std::string& line) {
            if (next_line >= lines.size()) return false;  // 脚本读完即 EOF
            line = lines[next_line++];
            return true;
        };
        io.out = [this](const std::string& text) { out += text; };
        io.err = [this](const std::string& text) { err += text + "\n"; };
        io.interrupted = nullptr;
        io.process_alive = []() { return true; };
        io.process_exit_code = []() { return 0UL; };
    }
};

/// 进程级共享夹具：一个 llama 桩 + 三个后端 v1 路由面（匿名 / 鉴权 / jit=0）
struct Fixture {
    lingshu::test::FakeLlamaServer fake;
    network::api::http_server open_server;   // v1_auth=false
    network::api::http_server auth_server;   // v1_auth=true
    network::api::http_server jit0_server;   // v1_auth=false 且 jit=0
    std::unique_ptr<lingshu::v1::V1Runtime> open_runtime;
    std::unique_ptr<lingshu::v1::V1Runtime> auth_runtime;
    std::unique_ptr<lingshu::v1::V1Runtime> jit0_runtime;

    Fixture()
        : open_server(make_server_config()),
          auth_server(make_server_config()),
          jit0_server(make_server_config()) {
        DEBUG_EXPECT_TRUE(fake.Start());

        lingshu::v1::V1Config loaded_cfg;  // jit 默认开、ttl 关：只用注入模型
        open_runtime =
            std::make_unique<lingshu::v1::V1Runtime>(fs::path(), nullptr, loaded_cfg);
        open_runtime->inject_loaded_for_test(kModel, fake.port());
        auth_runtime =
            std::make_unique<lingshu::v1::V1Runtime>(fs::path(), nullptr, loaded_cfg);
        auth_runtime->inject_loaded_for_test(kModel, fake.port());

        lingshu::v1::V1Config jit0_cfg;
        jit0_cfg.jit = false;
        jit0_runtime =
            std::make_unique<lingshu::v1::V1Runtime>(fs::path(), nullptr, jit0_cfg);

        lingshu::LingshuConfig open_cfg;  // v1_auth=false（默认）
        lingshu::LingshuConfig auth_cfg;
        auth_cfg.v1_auth = true;
        lingshu::LingshuConfig jit0_config;  // v1_auth=false（默认）

        lingshu::v1::register_v1_routes(open_server, fs::path(), open_runtime.get(),
                                        open_cfg, kCtlToken);
        lingshu::v1::register_v1_routes(auth_server, fs::path(), auth_runtime.get(),
                                        auth_cfg, kCtlToken);
        lingshu::v1::register_v1_routes(jit0_server, fs::path(), jit0_runtime.get(),
                                        jit0_config, kCtlToken);

        DEBUG_EXPECT_TRUE(open_server.start());
        DEBUG_EXPECT_TRUE(auth_server.start());
        DEBUG_EXPECT_TRUE(jit0_server.start());
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }

    // 不显式 stop：server 进程级存活，由进程退出统一回收（在途 handle_client
    // 捕获裸 this，先例 test_lingshu_resource_api 的悬空窗口说明）
};

Fixture& fixture() {
    static Fixture instance;
    return instance;
}

}  // namespace

// ── 1) 多轮流式经后端路由：逐 token 输出 + 前端 history 逐轮携带（C12）──
DEBUG_TEST(lingshu_run_api, stream_multi_turn_through_backend) {
    Fixture& fx = fixture();
    const int before = fx.fake.chat_requests();
    fx.fake.SetReplies({MakeReply({"你", "好"}), MakeReply({"第", "二轮"})});

    ScriptedChat chat;
    chat.lines = {"第一轮", "第二轮", "exit"};
    chat.arm();

    const int rc = lingshu::run_chat_loop(kModel, fx.open_server.config().port,
                                          std::map<std::string, std::string>{}, chat.io);
    DEBUG_EXPECT_EQ(rc, 0);
    DEBUG_EXPECT_EQ(fx.fake.chat_requests(), before + 2);
    // 逐 token 拼接 + 提示符位置与 run_e2e 同一断言口径
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> 你好\n>>> 第二轮\n>>> ");
    DEBUG_EXPECT_TRUE(chat.err.empty());

    const std::vector<std::string> bodies = fx.fake.request_bodies();
    DEBUG_EXPECT_EQ(bodies.size(), static_cast<std::size_t>(before) + 2);
    if (bodies.size() == static_cast<std::size_t>(before) + 2) {
        // model 来自调用方（--run 模型名操作数）
        DEBUG_EXPECT_TRUE(bodies[before].find("\"model\":\"demo-model\"") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[before].find("第一轮") != std::string::npos);
        // 第二轮请求带第一轮 history：前端滑窗逐轮携带，后端不保存对话
        DEBUG_EXPECT_TRUE(bodies[before + 1].find("第一轮") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[before + 1].find("你好") != std::string::npos);
        DEBUG_EXPECT_TRUE(bodies[before + 1].find("第二轮") != std::string::npos);
        DEBUG_EXPECT_TRUE(
            bodies[before + 1].find("\"role\":\"assistant\"") != std::string::npos);
    }
    // 桩收到的路径是 llama 端点：证明请求经后端 relay_stream 中继（不是直连）
    const std::vector<std::string> paths = fx.fake.chat_paths();
    DEBUG_EXPECT_EQ(paths.size(), static_cast<std::size_t>(before) + 2);
    if (paths.size() == static_cast<std::size_t>(before) + 2) {
        DEBUG_EXPECT_STREQ(paths[before].c_str(), "/v1/chat/completions");
    }
    // v1_auth=false：匿名请求不带 Authorization 头
    const std::vector<std::string> headers = fx.fake.auth_headers();
    if (headers.size() == static_cast<std::size_t>(before) + 2) {
        DEBUG_EXPECT_TRUE(headers[before].empty());
    }
}

// ── 2) v1_auth=true：无令牌被拒（C11），带 ctl 令牌通过 ──
DEBUG_TEST(lingshu_run_api, v1_auth_true_requires_bearer) {
    Fixture& fx = fixture();
    const int before = fx.fake.chat_requests();
    fx.fake.SetReplies({MakeReply({"带令牌的回复"})});

    // 未带令牌：后端在转发前拒绝，llama 桩计数不增，错误经 SSE 到客户端
    ScriptedChat anon;
    anon.lines = {"问题", "exit"};
    anon.arm();
    (void)lingshu::run_chat_loop(kModel, fx.auth_server.config().port,
                                 std::map<std::string, std::string>{}, anon.io, 0, "");
    DEBUG_EXPECT_EQ(fx.fake.chat_requests(), before);
    DEBUG_EXPECT_TRUE(anon.err.find("[本轮失败] 未授权") != std::string::npos);
    DEBUG_EXPECT_STREQ(anon.out.c_str(), ">>> \n>>> ");

    // 带 ctl 令牌：通过并流式回包，桩侧看到 Bearer 头
    ScriptedChat authed;
    authed.lines = {"问题", "exit"};
    authed.arm();
    (void)lingshu::run_chat_loop(kModel, fx.auth_server.config().port,
                                 std::map<std::string, std::string>{}, authed.io, 0,
                                 kCtlToken);
    DEBUG_EXPECT_EQ(fx.fake.chat_requests(), before + 1);
    DEBUG_EXPECT_TRUE(authed.err.empty());
    DEBUG_EXPECT_STREQ(authed.out.c_str(), ">>> 带令牌的回复\n>>> ");
    // ctl 会话令牌只用于后端鉴权，后端中继时不转发给 llama（客户端是否真的附了
    // Bearer 头由 run_e2e 的 bearer_token_sent_as_authorization_header 在
    // 客户端→后端这一跳断言；本跳断言的是上面的成功/拒绝两态与不外泄下游）
    const std::vector<std::string> headers = fx.fake.auth_headers();
    DEBUG_EXPECT_EQ(headers.size(), static_cast<std::size_t>(before) + 1);
    if (headers.size() == static_cast<std::size_t>(before) + 1) {
        DEBUG_EXPECT_TRUE(headers[before].empty());
    }
}

// ── 3) 后端拒绝（jit=0 且模型未加载）经 SSE 错误载荷透出到客户端 ──
DEBUG_TEST(lingshu_run_api, backend_reject_surfaces_to_client) {
    Fixture& fx = fixture();
    const int before = fx.fake.chat_requests();

    ScriptedChat chat;
    chat.lines = {"问题", "exit"};
    chat.arm();
    (void)lingshu::run_chat_loop(kModel, fx.jit0_server.config().port,
                                 std::map<std::string, std::string>{}, chat.io);
    // 后端在转发前拒绝：llama 桩收不到任何请求
    DEBUG_EXPECT_EQ(fx.fake.chat_requests(), before);
    DEBUG_EXPECT_TRUE(chat.err.find("[本轮失败] 模型未加载且 jit=0") != std::string::npos);
    DEBUG_EXPECT_STREQ(chat.out.c_str(), ">>> \n>>> ");
}

int main(int argc, char** argv) {
    // 真实 http_server 桩依赖 Winsock 初始化与 tcp_server 的 accept 线程池
    // （先例 tests/ling_shu/test_lingshu_resource_api.cpp 的 main）。
    network::network_init net_init;
    thread::get_pool().init();
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
