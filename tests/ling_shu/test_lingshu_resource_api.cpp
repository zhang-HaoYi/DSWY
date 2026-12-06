/// @file test_lingshu_resource_api.cpp
/// @brief T6 /api/resource/* 旁路端点测试（debug::test 框架）
///
/// 覆盖 T6 质量门：
/// - ①测试桩经 /api/resource/* 完成查询-释放闭环；
/// - ②释放可强制终止 --run 会话（本轮以测试自建子进程桩模拟持有人，
///   不依赖 T7 尚未实现的真实 --run 进程）；
/// - ③token 校验失败退 3 语义不变（端点只回 401，不触碰启动退 3 路径）。
///
/// 另覆盖：方法自判（GET→405）、prefix 段边界（/api/resource/queryevil→404）、
/// run-token 双通道（header / body）、按 PID 释放、缺失/错 token 不释放。

#include <debug/test.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <csignal>
  #include <sys/types.h>
  #include <unistd.h>
#endif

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

fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / lingshu::path_from_utf8(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void put_u32(std::ostream& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.put(static_cast<char>((v >> (i * 8)) & 0xFF));
    }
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

/// 造最小合法 gguf：3 条元数据（architecture / context_length / block_count），
/// 尾部补零到目标大小（与 test_lingshu_resource_gate.cpp 同款夹具）。
void write_minimal_gguf(const fs::path& path, std::uint32_t context_length,
                        std::uint32_t layers, std::size_t target_size) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.put('G'); out.put('G'); out.put('U'); out.put('F');
    put_u32(out, 3);       // version
    put_u64(out, 0);       // tensor_count
    put_u64(out, 3);       // metadata_kv_count
    put_str(out, "general.architecture"); put_u32(out, 8); put_str(out, "llama");
    put_str(out, "llama.context_length"); put_u32(out, 4); put_u32(out, context_length);
    put_str(out, "llama.block_count"); put_u32(out, 4); put_u32(out, layers);
    const std::size_t used = static_cast<std::size_t>(out.tellp());
    if (target_size > used) {
        out.seekp(static_cast<std::streamoff>(target_size - 1));
        out.put('\0');
    }
}

/// 准备临时 exe_dir：默认 models_dir = exe_dir/models，放一个最小 gguf 模型。
/// 不写 config.json（load_config 只读，缺省回默认 + 告警，正是本测试所需）。
fs::path prepare_exe_dir(const std::string& name, const std::string& model) {
    const fs::path dir = make_test_dir(name);
    const fs::path models = dir / "models";
    std::error_code ec;
    fs::create_directories(models / lingshu::path_from_utf8(model), ec);
    write_minimal_gguf(models / lingshu::path_from_utf8(model) / "model.gguf", 4096, 32, 4096);
    return dir;
}

/// 注入外部快照。ram_valid 默认 true（真实探测成功口径）；传 false 可表达
/// 「内存探测失败」——gate 在 ram_valid=false 且无 GPU 时给 probe_error（→ 503）。
void set_snapshot(std::uint64_t ram_available, std::uint64_t vram, bool gpu,
                  bool ram_valid = true) {
    lingshu::ResourceSnapshot snap;
    snap.ram_total_bytes = 16ULL * 1024 * 1024 * 1024;
    snap.ram_available_bytes = ram_available;
    snap.ram_valid = ram_valid;
    snap.total_vram_bytes = vram;
    snap.gpu_available = gpu;
    lingshu::set_external_snapshot(snap);
}

/// 固定安全 run-token：满足 is_valid_sk_token（sk- + 32 位 0x21-0x7E），
/// 且不含 JSON 转义字符（" / \），便于直接拼进请求 JSON 体。
/// 不用 generate_run_token()：其随机体覆盖 0x21-0x7E 全区间，可能含 " 或 \。
std::string safe_run_token(char seed = 'a') {
    return "sk-" + std::string(32, seed);
}

/// 套件级共享夹具：所有用例共用一个长期 http_server 实例，只在进程结束时销毁。
///
/// 背景（T6 修复轮）：原实现每个用例构造/析构一个 Fixture，7 次高频启停真实
/// http_server。库层 tcp_server::accept_loop 通过全局线程池 submit 捕获裸 this
/// （src/network/tcp_server.cpp:154-156），而 http_server::stop() 仅 join accept
/// 线程、不等待在途 handle_client 任务（src/network/api/http_server.cpp:111-117），
/// Fixture 析构后指针悬空 → use-after-free（0xC0000005，5-10% 概率）。
/// 采用测试侧规避：server 进程级存活，不反复启停，消除悬空指针窗口；路由只
/// 注册一次（单一 exe_dir），用例间通过各自唯一 run_token / 注册表条目隔离
/// 状态。库层 bug 本身仍在，真实高频启停 http_server 的场景仍可能触发，已
/// 记入检查点遗留风险。
struct Fixture {
    network::api::http_server server;
    network::api::http_client client;
    std::string base_url;

    Fixture()
        : server([] {
              network::api::http_server_config cfg;
              cfg.host = "127.0.0.1";
              cfg.port = 0;  // 自动分配，规避 C6 端口保护区
              return cfg;
          }()),
          client(network::api::http_client_config{}) {
        DEBUG_EXPECT_TRUE(server.start());
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        base_url = "http://127.0.0.1:" + std::to_string(server.config().port);
        network::api::http_client_config cfg;
        cfg.base_url = base_url;
        // 关闭 keep-alive：每次请求独立连接，避免连接池复用与 server 端 handler
        // 交叠；配合进程级单 server，彻底消除启停竞态窗口。
        cfg.keep_alive = false;
        client = network::api::http_client(cfg);
    }

    // 不显式 stop()：server 对象进程级存活，由进程退出统一回收。
    // 若在此处 stop()，线程池中在途 handle_client（捕获 server 裸 this）仍可能
    // 在其后访问已析构对象，重演 use-after-free。

    request make_request(network::http::method m, const std::string& path,
                         const std::string& body = "") {
        request req;
        req.set_method(m);
        // send() 不走 http_client::build_full_url（url::parse 会把相对路径当 host），
        // 必须传绝对 URL；Authorization 走 header 通道，run_token 走 JSON 体通道。
        req.set_url(base_url + path);
        req.set_header("Authorization", "Bearer " + kCtlToken);
        if (!body.empty()) {
            req.set_body(body, "application/json");
        }
        return req;
    }
};

/// 返回进程级唯一共享 Fixture（函数内静态，首次调用时构造，进程退出析构）。
/// 线程池在 main 中先于所有测试完成 init，此处构造顺序安全。
/// 共享 server 的路由只注册一次（单一 exe_dir），用固定 token；用例间通过各自
/// 专属的 run_token / 注册表条目隔离状态——每个用例用不同 seed 的 token，
/// 释放用例只清自己登记的条目，不互相干扰。
const fs::path& fixture_exe_dir() {
    static const fs::path dir = prepare_exe_dir("lingshu_resource_api_shared", "test-model");
    return dir;
}

Fixture& shared_fixture() {
    static Fixture fx;
    static const bool registered = [&] {
        lingshu::register_resource_routes(fx.server, fixture_exe_dir(), kCtlToken);
        return true;
    }();
    (void)registered;
    return fx;
}

#define FX shared_fixture()

std::string query_body(const std::string& model, const std::string& run_token = "") {
    std::string s = "{\"model\":\"" + model + "\",\"params\":{\"context_length\":4096,\"gpu_layers\":-1}";
    if (!run_token.empty()) {
        s += ",\"run_token\":\"" + run_token + "\"";
    }
    s += "}";
    return s;
}

std::string release_body(const std::string& run_token) {
    return "{\"run_token\":\"" + run_token + "\"}";
}

/// 起一个可控子进程桩（ping / sleep），返回其 PID（>0 表示成功）。
std::int64_t spawn_sleep_process() {
#ifdef _WIN32
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    std::wstring cmd = L"C:\\Windows\\System32\\ping.exe -n 60 127.0.0.1";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) {
        return 0;
    }
    const std::int64_t pid = static_cast<std::int64_t>(pi.dwProcessId);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return pid;
#else
    const pid_t pid = ::fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        execlp("sleep", "sleep", "60", nullptr);
        _exit(0);
    }
    return static_cast<std::int64_t>(pid);
#endif
}

bool process_exited(std::int64_t pid) {
    if (pid <= 0) return true;
#ifdef _WIN32
    HANDLE h = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                             static_cast<DWORD>(pid));
    if (h == nullptr) return true;
    DWORD code = 0;
    const BOOL ok = ::GetExitCodeProcess(h, &code);
    ::CloseHandle(h);
    return ok != FALSE && code != STILL_ACTIVE;
#else
    return ::kill(static_cast<pid_t>(pid), 0) != 0;
#endif
}

} // namespace

// ① 查询端点：可满足 / 不可满足（外部快照注入，稳定不受真机波动）
DEBUG_TEST(lingshu_resource_api, query_allowed_and_rejected) {
    const fs::path dir = prepare_exe_dir("lingshu_resource_api_query", "test-model");
    Fixture& fx = FX;

    set_snapshot(8ULL * 1024 * 1024 * 1024, 8ULL * 1024 * 1024 * 1024, true);
    response ok = fx.client.send(fx.make_request(network::http::method::post,
                                                 "/api/resource/query",
                                                 query_body("test-model")));
    DEBUG_EXPECT_EQ(ok.status_code, 200);
    DEBUG_EXPECT_TRUE(ok.body.find("\"allowed\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(ok.body.find("\"vram_bytes\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(ok.body.find("\"ram_bytes\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(ok.body.find("\"degraded\"") != std::string::npos);

    set_snapshot(1ULL * 1024 * 1024, 1ULL * 1024 * 1024, true);
    response no = fx.client.send(fx.make_request(network::http::method::post,
                                                 "/api/resource/query",
                                                 query_body("test-model")));
    DEBUG_EXPECT_EQ(no.status_code, 200);
    DEBUG_EXPECT_TRUE(no.body.find("\"allowed\":false") != std::string::npos);
    DEBUG_EXPECT_TRUE(no.body.find("\"code\":1") != std::string::npos);

    // CPU 回退：无 GPU 时显存并入内存，degraded=true
    set_snapshot(8ULL * 1024 * 1024 * 1024, 0, false);
    response degraded = fx.client.send(fx.make_request(network::http::method::post,
                                                       "/api/resource/query",
                                                       query_body("test-model")));
    DEBUG_EXPECT_EQ(degraded.status_code, 200);
    DEBUG_EXPECT_TRUE(degraded.body.find("\"degraded\":true") != std::string::npos);

    // 非法模型名 → 400（输入非法，对应 gate 退 2）
    response bad = fx.client.send(fx.make_request(network::http::method::post,
                                                  "/api/resource/query",
                                                  query_body("..")));
    DEBUG_EXPECT_EQ(bad.status_code, 400);
    lingshu::clear_external_snapshot();
}

// ② 释放端点：强制终止子进程桩 + 清注册表（质量门②）
DEBUG_TEST(lingshu_resource_api, release_terminates_and_clears) {
    const fs::path dir = fixture_exe_dir();
    const std::int64_t pid = spawn_sleep_process();
    DEBUG_EXPECT_TRUE(pid > 0);
    if (pid <= 0) return;

    const std::string token = safe_run_token('a');
    DEBUG_EXPECT_TRUE(!token.empty());
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    lingshu::RunRegistryEntry entry;
    entry.run_token = token;
    entry.model = "test-model";
    entry.pid = pid;
    DEBUG_EXPECT_TRUE(registry.register_entry(entry, error));

    Fixture& fx = FX;
    response resp = fx.client.send(fx.make_request(network::http::method::post,
                                                   "/api/resource/release",
                                                   release_body(token)));
    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.body.find("\"released\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"process_terminated\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(process_exited(pid));

    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_token(token, after));
    DEBUG_EXPECT_TRUE(!registry.query_by_pid(pid, after));
    lingshu::clear_external_snapshot();
}

// ②b 按 PID 释放（外部协调器路径）+ header 通道 run-token
DEBUG_TEST(lingshu_resource_api, release_by_pid_and_header_channel) {
    const fs::path dir = fixture_exe_dir();
    const std::int64_t pid = spawn_sleep_process();
    DEBUG_EXPECT_TRUE(pid > 0);
    if (pid <= 0) return;

    const std::string token = safe_run_token('b');
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    lingshu::RunRegistryEntry entry;
    entry.run_token = token;
    entry.model = "test-model";
    entry.pid = pid;
    DEBUG_EXPECT_TRUE(registry.register_entry(entry, error));

    Fixture& fx = FX;
    // 无 run_token 体字段，仅用 header 通道 + pid 体字段
    request req = fx.make_request(network::http::method::post, "/api/resource/release",
                                  "{\"pid\":" + std::to_string(pid) + "}");
    req.set_header("X-Run-Token", token);
    response resp = fx.client.send(req);
    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.body.find("\"released\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(process_exited(pid));

    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_pid(pid, after));
}

// ① 查询-释放闭环：先登记 → 查询 → 释放 → 再查注册表已空
DEBUG_TEST(lingshu_resource_api, query_release_closed_loop) {
    const fs::path dir = fixture_exe_dir();
    const std::string token = safe_run_token('c');
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    lingshu::RunRegistryEntry entry;
    entry.run_token = token;
    entry.model = "test-model";
    entry.pid = 0;  // 无真实进程：释放时只清条目
    DEBUG_EXPECT_TRUE(registry.register_entry(entry, error));

    set_snapshot(8ULL * 1024 * 1024 * 1024, 8ULL * 1024 * 1024 * 1024, true);
    Fixture& fx = FX;
    response q = fx.client.send(fx.make_request(network::http::method::post,
                                                "/api/resource/query",
                                                query_body("test-model", token)));
    DEBUG_EXPECT_EQ(q.status_code, 200);
    DEBUG_EXPECT_TRUE(q.body.find("\"allowed\":true") != std::string::npos);

    response r = fx.client.send(fx.make_request(network::http::method::post,
                                                "/api/resource/release",
                                                release_body(token)));
    DEBUG_EXPECT_EQ(r.status_code, 200);
    DEBUG_EXPECT_TRUE(r.body.find("\"released\":true") != std::string::npos);

    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_token(token, after));
    lingshu::clear_external_snapshot();
}

// ③ 鉴权失败：缺 Bearer / 错 Bearer → 401（保持退 3 语义不变，端点不动退出链）
DEBUG_TEST(lingshu_resource_api, auth_failure_returns_401) {
    Fixture& fx = FX;

    request no_auth = fx.make_request(network::http::method::post,
                                      "/api/resource/query", query_body("test-model"));
    no_auth.headers.erase("Authorization");
    DEBUG_EXPECT_EQ(fx.client.send(no_auth).status_code, 401);

    request bad_auth = no_auth;
    bad_auth.set_header("Authorization", "Bearer sk-00000000000000000000000000000000");
    DEBUG_EXPECT_EQ(fx.client.send(bad_auth).status_code, 401);

    request rel = fx.make_request(network::http::method::post,
                                  "/api/resource/release",
                                  release_body(safe_run_token('d')));
    rel.headers.erase("Authorization");
    DEBUG_EXPECT_EQ(fx.client.send(rel).status_code, 401);
}

// 方法自判 + prefix 段边界：GET→405，/api/resource/queryevil→404
DEBUG_TEST(lingshu_resource_api, method_and_prefix_guard) {
    Fixture& fx = FX;

    response get_query = fx.client.send(fx.make_request(network::http::method::get,
                                                        "/api/resource/query"));
    DEBUG_EXPECT_EQ(get_query.status_code, 405);
    DEBUG_EXPECT_STREQ(get_query.headers.at("Allow").c_str(), "POST");

    response evil = fx.client.send(fx.make_request(network::http::method::post,
                                                   "/api/resource/queryevil",
                                                   query_body("test-model")));
    // exact 匹配下 /api/resource/queryevil 必然不命中 query 路由 → 稳定 404。
    // 收紧原 ==404 || ==0 的过宽断言：0（连接异常）不应被当作合格结果放过。
    DEBUG_EXPECT_EQ(evil.status_code, 404);
}

// 缺失/错 run-token：不释放、注册表原样保留
DEBUG_TEST(lingshu_resource_api, release_rejects_unknown_token) {
    const fs::path dir = fixture_exe_dir();
    const std::string token = safe_run_token('e');
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    lingshu::RunRegistryEntry entry;
    entry.run_token = token;
    entry.model = "test-model";
    entry.pid = 0;
    DEBUG_EXPECT_TRUE(registry.register_entry(entry, error));

    Fixture& fx = FX;
    const std::string wrong = safe_run_token('f');
    response resp = fx.client.send(fx.make_request(network::http::method::post,
                                                   "/api/resource/release",
                                                   release_body(wrong)));
    DEBUG_EXPECT_EQ(resp.status_code, 404);

    lingshu::RunRegistryEntry still;
    DEBUG_EXPECT_TRUE(registry.query_by_token(token, still));
}

// ④ 修复轮回归：请求携带「格式合法但注册表不存在」的 run_token + 命中条目的 pid。
// 定位走 pid 通道命中真实条目、该进程被终止；删除必须用命中条目自身的
// entry.run_token —— 否则 remove_by_token(请求 token) 必报「run-token 不存在」
// → 500 且残留死 PID 脏条目。断言：进程被终止、条目被清除、状态非 500、
// 响应体 code 与真实状态一致。
DEBUG_TEST(lingshu_resource_api, release_with_unknown_token_and_matching_pid) {
    const fs::path dir = fixture_exe_dir();
    const std::int64_t pid = spawn_sleep_process();
    DEBUG_EXPECT_TRUE(pid > 0);
    if (pid <= 0) return;

    const std::string registered = safe_run_token('g');
    lingshu::RunRegistry registry(dir / "run_registry.json");
    std::string error;
    lingshu::RunRegistryEntry entry;
    entry.run_token = registered;
    entry.model = "test-model";
    entry.pid = pid;
    DEBUG_EXPECT_TRUE(registry.register_entry(entry, error));

    Fixture& fx = FX;
    // 请求体同时给「合法但不存在的 token」与命中条目的 pid
    const std::string ghost = safe_run_token('h');
    const std::string body =
        "{\"run_token\":\"" + ghost + "\",\"pid\":" + std::to_string(pid) + "}";
    response resp = fx.client.send(fx.make_request(network::http::method::post,
                                                   "/api/resource/release", body));

    // 修复前：500 且条目残留。修复后：200 released，条目被清。
    DEBUG_EXPECT_NE(resp.status_code, 500);
    DEBUG_EXPECT_EQ(resp.status_code, 200);
    DEBUG_EXPECT_TRUE(resp.body.find("\"released\":true") != std::string::npos);
    DEBUG_EXPECT_TRUE(process_exited(pid));

    lingshu::RunRegistryEntry after;
    DEBUG_EXPECT_TRUE(!registry.query_by_token(registered, after));
    DEBUG_EXPECT_TRUE(!registry.query_by_pid(pid, after));

    // 响应体 code 与真实 HTTP 状态一致（成功体 code:0）
    DEBUG_EXPECT_TRUE(resp.body.find("\"code\":0") != std::string::npos);

    // 幽灵 token 未登记，重复请求应 404（不再有脏条目可删）
    response again = fx.client.send(fx.make_request(network::http::method::post,
                                                    "/api/resource/release",
                                                    release_body(ghost)));
    DEBUG_EXPECT_EQ(again.status_code, 404);
    DEBUG_EXPECT_TRUE(again.body.find("\"code\":404") != std::string::npos);
    lingshu::clear_external_snapshot();
}

// ⑤ 503/probe_error 分支：ram_valid=false 且无 GPU → gate 给 probe_error(3) → 503，
// 响应体 code 与 503 一致（修复轮为 error_body/状态码一致性补的证据）。
DEBUG_TEST(lingshu_resource_api, query_probe_error_returns_503) {
    Fixture& fx = FX;
    // ram 探测失败且无可用 GPU → 内存与显存数据均不可用
    set_snapshot(8ULL * 1024 * 1024 * 1024, 0, false, /*ram_valid=*/false);

    response resp = fx.client.send(fx.make_request(network::http::method::post,
                                                   "/api/resource/query",
                                                   query_body("test-model")));
    DEBUG_EXPECT_EQ(resp.status_code, 503);
    // query 的成功/降级体用 "status" 与 "gate_exit_code" 表达 3、code 也用 3
    DEBUG_EXPECT_TRUE(resp.body.find("\"status\":3") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"gate_exit_code\":3") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"code\":3") != std::string::npos);
    DEBUG_EXPECT_TRUE(resp.body.find("\"allowed\":false") != std::string::npos);
    lingshu::clear_external_snapshot();
}

// ⑥ release 错误体口径：400（缺字段）与 404（未找到）的响应体 code 必须与真实状态
// 一致，不得再出现「HTTP 500 却写 code:400」「HTTP 400 却写其它」的错配。
DEBUG_TEST(lingshu_resource_api, release_error_body_code_matches_status) {
    Fixture& fx = FX;

    // 缺 run_token 与 pid → 400，体 code:400
    response missing = fx.client.send(fx.make_request(network::http::method::post,
                                                      "/api/resource/release", "{}"));
    DEBUG_EXPECT_EQ(missing.status_code, 400);
    DEBUG_EXPECT_TRUE(missing.body.find("\"code\":400") != std::string::npos);

    // run_token 格式非法 → 400，体 code:400
    response bad_token = fx.client.send(fx.make_request(
        network::http::method::post, "/api/resource/release",
        release_body("not-a-valid-token")));
    DEBUG_EXPECT_EQ(bad_token.status_code, 400);
    DEBUG_EXPECT_TRUE(bad_token.body.find("\"code\":400") != std::string::npos);

    // 合法但不存在的 token → 404，体 code:404（不是 400）
    response not_found = fx.client.send(fx.make_request(
        network::http::method::post, "/api/resource/release",
        release_body(safe_run_token('i'))));
    DEBUG_EXPECT_EQ(not_found.status_code, 404);
    DEBUG_EXPECT_TRUE(not_found.body.find("\"code\":404") != std::string::npos);
    DEBUG_EXPECT_TRUE(not_found.body.find("\"code\":400") == std::string::npos);

    // 鉴权失败 → 401，体 code:401
    request no_auth = fx.make_request(network::http::method::post,
                                      "/api/resource/release",
                                      release_body(safe_run_token('j')));
    no_auth.headers.erase("Authorization");
    response unauth = fx.client.send(no_auth);
    DEBUG_EXPECT_EQ(unauth.status_code, 401);
    DEBUG_EXPECT_TRUE(unauth.body.find("\"code\":401") != std::string::npos);

    // 方法不允许 → 405，体 code:405
    response bad_method = fx.client.send(fx.make_request(network::http::method::get,
                                                         "/api/resource/release"));
    DEBUG_EXPECT_EQ(bad_method.status_code, 405);
    DEBUG_EXPECT_TRUE(bad_method.body.find("\"code\":405") != std::string::npos);
}

int main(int argc, char** argv) {
    // 真实 http_server 桩依赖 Winsock 初始化与 tcp_server 的 accept 线程池
    // （先例 tests/network/test_network_api.cpp:616-619）。
    network::network_init net_init;
    thread::get_pool().init();
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
