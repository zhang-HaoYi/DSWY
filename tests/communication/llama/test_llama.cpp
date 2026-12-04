/**
 * @file test_llama.cpp
 * @brief communication/llama 子模块测试（T2：JSON 字段 / HTTP 编解码 / 传输 / 接口 / 生命周期）
 * @details 全部用例自包含、可重复，不依赖真实 llama.cpp：
 *          - JSON 与 HTTP 编解码用合成文本、字节流；
 *          - 传输与接口层用进程内夹具 HTTP 服务（127.0.0.1 回环）与注入 mock；
 *          - 生命周期用本测试程序自身的 --fixture-server 模式充当 llama-server
 *            子进程（延迟就绪 / 拒绝停机 / 快速退出 / 截断响应等剧本），
 *            经 comm::ProcessPipe argv 化拉起，与真实链路同构。
 */

// 平台宏先于一切头文件定义：file/path.hpp 会引入 windows.h，
// 若不先开 WIN32_LEAN_AND_MEAN 会连带引入 winsock.h，与后文 winsock2.h 冲突。
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include <debug/test.hpp>

#include <communication/llama/detail/http_codec.hpp>
#include <communication/llama/detail/json_field.hpp>
#include <communication/llama/detail/server_process.hpp>
#include <communication/llama/llama_api.hpp>
#include <communication/llama/llama_error.hpp>
#include <communication/llama/llama_server.hpp>
#include <communication/llama/llama_transport.hpp>
#include <communication/llama/llama_types.hpp>
#include <file/path.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace {

using namespace comm::llama;
using comm::llama::detail::build_request_bytes;
using comm::llama::detail::build_server_argv;
using comm::llama::detail::dechunk;
using comm::llama::detail::json_quote;
using comm::llama::detail::json_string_array;
using comm::llama::detail::json_string_field;
using comm::llama::detail::json_int_field;
using comm::llama::detail::parse_response;
using comm::llama::detail::response_bytes_complete;

// ============================================================================
// 基础工具
// ============================================================================

namespace fs = std::filesystem;

std::string to_utf8(const fs::path& path) {
#ifdef _WIN32
    const std::u8string u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
#else
    return path.string();
#endif
}

void sleep_ms(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

/// argv 列表拼成可断言的单行文本
std::string join_argv(const std::vector<std::string>& argv) {
    std::string out;
    for (const auto& item : argv) {
        if (!out.empty()) out += "|";
        out += item;
    }
    return out;
}

/// 挑一个空闲回环端口（绑定 0 取系统分配后立即释放）
std::uint16_t pick_free_port() {
#ifdef _WIN32
    const SOCKET probe = ::socket(AF_INET, SOCK_STREAM, 0);
    if (probe == INVALID_SOCKET) return 0;
#else
    const int probe = ::socket(AF_INET, SOCK_STREAM, 0);
    if (probe < 0) return 0;
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    std::uint16_t port = 0;
#ifdef _WIN32
    int len = sizeof(addr);
    const bool bound = bind(probe, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    if (bound && getsockname(probe, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        port = ntohs(addr.sin_port);
    }
    closesocket(probe);
#else
    socklen_t len = sizeof(addr);
    const bool bound = bind(probe, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    if (bound && getsockname(probe, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        port = ntohs(addr.sin_port);
    }
    ::close(probe);
#endif
    return port;
}

/// 进程是否已退出（析构强停用例的外部观测）
bool process_exited(unsigned long pid) {
    if (pid == 0) return true;
#ifdef _WIN32
    HANDLE handle = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION, FALSE,
                                static_cast<DWORD>(pid));
    if (handle == nullptr) return true;  // 打不开视为已退出
    DWORD code = 0;
    const bool got = GetExitCodeProcess(handle, &code) != 0;
    CloseHandle(handle);
    if (!got) return true;
    return code != STILL_ACTIVE;
#else
    return kill(static_cast<pid_t>(pid), 0) != 0;
#endif
}

/// 轮询等待进程退出
bool wait_process_exit(unsigned long pid, int timeout_ms) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (process_exited(pid)) return true;
        sleep_ms(50);
    }
    return process_exited(pid);
}

// ============================================================================
// 注入式 mock 传输（编排若干步响应；步数耗尽后重复最后一步）
// ============================================================================

struct MockStep {
    LlamaError error = LlamaError::success;  // success 表示用 response
    HttpResponse response;
};

MockStep mock_http(int status_code, const std::string& body) {
    MockStep step;
    step.response.status_code = status_code;
    step.response.body = body;
    return step;
}

MockStep mock_error(LlamaError error) {
    MockStep step;
    step.error = error;
    return step;
}

class MockTransport : public HttpTransport {
public:
    std::vector<MockStep> steps;
    std::vector<HttpRequest> requests;
    int calls = 0;

    llama_result<HttpResponse> send(const HttpRequest& request) override {
        requests.push_back(request);
        const int index = calls++;
        if (steps.empty()) {
            return llama_result<HttpResponse>::failure(LlamaError::internal_error,
                                                       "mock 未编排任何步骤");
        }
        const std::size_t slot =
            static_cast<std::size_t>(std::min(index, static_cast<int>(steps.size()) - 1));
        const MockStep& step = steps[slot];
        if (step.error != LlamaError::success) {
            return llama_result<HttpResponse>::failure(step.error, "mock 注入的传输错误");
        }
        return llama_result<HttpResponse>::success(step.response);
    }
};

// ============================================================================
// 夹具 HTTP 服务（进程内线程 / 子进程两种用法，同一实现）
// ============================================================================

struct FixtureOptions {
    int ready_delay_ms = 0;          // 启动后该时间内 /health 返回 503
    bool shutdown_ok = true;         // /admin/shutdown 返回 200 并停机；false 则 501
    bool stall = false;              // 读完请求后永不响应（测传输超时）
    bool truncate = false;           // 响应声明长度大于实际（测 EOF 截断拒绝）
    int exit_after_ms = -1;          // 子进程剧本：不绑定端口，睡醒后退出 7
    std::vector<std::string> argv;   // /props 回显的 argv
};

#ifdef _WIN32
using socket_t = SOCKET;
constexpr socket_t kInvalidSocket = INVALID_SOCKET;
void close_fd(socket_t fd) {
    if (fd != INVALID_SOCKET) closesocket(fd);
}
#else
using socket_t = int;
constexpr socket_t kInvalidSocket = -1;
void close_fd(socket_t fd) {
    if (fd >= 0) ::close(fd);
}
#endif

class FixtureServer {
public:
    FixtureServer() = default;
    ~FixtureServer() { stop(); }

    FixtureServer(const FixtureServer&) = delete;
    FixtureServer& operator=(const FixtureServer&) = delete;

    bool bind_listener(std::uint16_t port, FixtureOptions options) {
        options_ = std::move(options);
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ == kInvalidSocket) return false;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            close_fd(listen_fd_);
            listen_fd_ = kInvalidSocket;
            return false;
        }
        if (listen(listen_fd_, 8) != 0) {
            close_fd(listen_fd_);
            listen_fd_ = kInvalidSocket;
            return false;
        }
        ready_at_ = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(options_.ready_delay_ms);
        return true;
    }

    /// 后台线程服务（进程内用法）
    void serve_thread() {
        running_ = true;
        thread_ = std::thread([this] { serve_loop(); });
    }

    /// 当前线程阻塞服务直到 shutdown 端点触发（子进程用法）
    void serve_blocking() {
        running_ = true;
        serve_loop();
    }

    void stop() {
        running_ = false;
        if (thread_.joinable()) thread_.join();
        if (listen_fd_ != kInvalidSocket) {
            close_fd(listen_fd_);
            listen_fd_ = kInvalidSocket;
        }
    }

private:
    void serve_loop() {
        while (running_) {
            fd_set read_set;
            FD_ZERO(&read_set);
            FD_SET(listen_fd_, &read_set);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 50 * 1000;  // 50ms 粒度响应停止标志
#ifdef _WIN32
            const int nfds = 0;
#else
            const int nfds = static_cast<int>(listen_fd_) + 1;
#endif
            const int rc = select(nfds, &read_set, nullptr, nullptr, &tv);
            if (rc <= 0 || !FD_ISSET(listen_fd_, &read_set)) continue;
            sockaddr_in client_addr{};
#ifdef _WIN32
            int len = sizeof(client_addr);
#else
            socklen_t len = sizeof(client_addr);
#endif
            const socket_t client =
                accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &len);
            if (client == kInvalidSocket) continue;
            handle_client(client);
            close_fd(client);
        }
    }

    /// 读完整请求（请求行 + 头部 + Content-Length 定界的体）
    bool read_request(socket_t client, std::string& method, std::string& path,
                      std::string& body) {
        std::string buffer;
        char chunk[4096];
        std::size_t head_end = std::string::npos;
        for (;;) {
            head_end = buffer.find("\r\n\r\n");
            if (head_end != std::string::npos) break;
            const int rc = ::recv(client, chunk, static_cast<int>(sizeof(chunk)), 0);
            if (rc <= 0) return false;
            buffer.append(chunk, static_cast<std::size_t>(rc));
        }
        const std::string head = buffer.substr(0, head_end);
        std::size_t content_length = 0;
        std::string lower_head;
        lower_head.reserve(head.size());
        for (const char c : head) {
            lower_head += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        const std::size_t cl_pos = lower_head.find("content-length:");
        if (cl_pos != std::string::npos) {
            std::size_t digit_pos = cl_pos + 15;
            while (digit_pos < lower_head.size() && lower_head[digit_pos] == ' ') ++digit_pos;
            while (digit_pos < lower_head.size() && lower_head[digit_pos] >= '0' &&
                   lower_head[digit_pos] <= '9') {
                content_length =
                    content_length * 10 +
                    static_cast<std::size_t>(lower_head[digit_pos] - '0');
                ++digit_pos;
            }
        }
        const std::size_t body_begin = head_end + 4;
        while (buffer.size() - body_begin < content_length) {
            const int rc = ::recv(client, chunk, static_cast<int>(sizeof(chunk)), 0);
            if (rc <= 0) return false;
            buffer.append(chunk, static_cast<std::size_t>(rc));
        }
        body = buffer.substr(body_begin, content_length);

        const std::size_t line_end = head.find("\r\n");
        const std::string request_line = head.substr(0, line_end);
        const std::size_t first_space = request_line.find(' ');
        const std::size_t second_space =
            (first_space == std::string::npos) ? std::string::npos
                                               : request_line.find(' ', first_space + 1);
        if (first_space == std::string::npos) return false;
        method = request_line.substr(0, first_space);
        path = request_line.substr(
            first_space + 1,
            (second_space == std::string::npos ? request_line.size() : second_space) -
                (first_space + 1));
        return true;
    }

    static std::string make_response(int code, const char* reason,
                                     const std::string& body) {
        std::string out = "HTTP/1.1 " + std::to_string(code) + " " + reason + "\r\n";
        out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        out += "Connection: close\r\n\r\n";
        out += body;
        return out;
    }

    std::string route(const std::string& method, const std::string& path,
                      const std::string& body) {
        if (method == "GET" && path == "/health") {
            const bool ready =
                std::chrono::steady_clock::now() >= ready_at_;
            return ready ? make_response(200, "OK", R"({"status":"ok"})")
                         : make_response(503, "Service Unavailable",
                                         R"({"status":"loading"})");
        }
        if (method == "GET" && path == "/props") {
            std::string json = R"({"n_ctx":2048,"model":"fixture","argv":)";
            json += json_string_array(options_.argv);
            json += "}";
            return make_response(200, "OK", json);
        }
        if (method == "POST" && path == "/completion") {
            auto prompt = json_string_field(body, "prompt");
            if (!prompt.ok()) {
                return make_response(400, "Bad Request", R"({"error":"missing prompt"})");
            }
            // 内容值整体只加一次引号：echo: 前缀与 prompt 拼好再统一 json_quote
            std::string json = R"({"content":)";
            json += json_quote("echo:" + prompt.value());
            json += R"(,"stop_reason":"stop","tokens_predicted":3})";
            return make_response(200, "OK", json);
        }
        if (method == "POST" && path == "/admin/shutdown") {
            if (options_.shutdown_ok) {
                return make_response(200, "OK", R"({"status":"shutting down"})");
            }
            return make_response(501, "Not Implemented", R"({"error":"shutdown unsupported"})");
        }
        return make_response(404, "Not Found", R"({"error":"not found"})");
    }

    /// 声明 Content-Length 500 但只发 5 字节后关闭（EOF 截断剧本）
    static std::string truncate_response(const std::string& response) {
        const std::size_t head_end = response.find("\r\n\r\n");
        if (head_end == std::string::npos) return response;
        const std::string head = response.substr(0, head_end);
        const std::string body = response.substr(head_end + 4);
        const std::size_t cl_pos = head.find("Content-Length:");
        std::string new_head = head;
        if (cl_pos != std::string::npos) {
            const std::size_t value_end = head.find("\r\n", cl_pos);
            new_head = head.substr(0, cl_pos) + "Content-Length: 500" +
                       head.substr(value_end);
        }
        const std::size_t keep = std::min<std::size_t>(5, body.size());
        return new_head + "\r\n" + body.substr(0, keep);
    }

    void handle_client(socket_t client) {
#ifdef _WIN32
        DWORD timeout_ms = 3000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
#else
        timeval timeout_tv{};
        timeout_tv.tv_sec = 3;
        timeout_tv.tv_usec = 0;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout_tv, sizeof(timeout_tv));
#endif
        std::string method;
        std::string path;
        std::string body;
        if (!read_request(client, method, path, body)) return;

        if (options_.stall) {
            while (running_) sleep_ms(50);  // 永不响应，等待测试方停止
            return;
        }

        std::string response = route(method, path, body);
        if (options_.truncate) {
            response = truncate_response(response);
        }
        std::size_t sent = 0;
        while (sent < response.size()) {
            const int rc = ::send(client, response.data() + sent,
                                  static_cast<int>(response.size() - sent), 0);
            if (rc <= 0) break;
            sent += static_cast<std::size_t>(rc);
        }

        if (method == "POST" && path == "/admin/shutdown" && options_.shutdown_ok) {
            running_ = false;  // 回包后再退，客户端先收到 200
        }
    }

    FixtureOptions options_;
    socket_t listen_fd_ = kInvalidSocket;
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::chrono::steady_clock::time_point ready_at_{};
};

// ============================================================================
// 子进程剧本解析（--fixture-server 模式）
// ============================================================================

FixtureOptions parse_fixture_args(int argc, char** argv, std::uint16_t& port) {
    FixtureOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        options.argv.push_back(arg);
        if (arg == "--port" && i + 1 < argc) {
            port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
            options.argv.push_back(argv[i]);
        } else if (arg == "--ready-delay-ms" && i + 1 < argc) {
            options.ready_delay_ms = std::atoi(argv[++i]);
            options.argv.push_back(argv[i]);
        } else if (arg == "--exit-after-ms" && i + 1 < argc) {
            options.exit_after_ms = std::atoi(argv[++i]);
            options.argv.push_back(argv[i]);
        } else if (arg == "--shutdown" && i + 1 < argc) {
            options.shutdown_ok = (std::string(argv[++i]) == "ok");
            options.argv.push_back(argv[i]);
        } else if (arg == "--stall") {
            options.stall = true;
        } else if (arg == "--truncate") {
            options.truncate = true;
        }
    }
    return options;
}

/// 测试程序作为 llama-server 夹具子进程的入口
int run_fixture_child(int argc, char** argv) {
    std::uint16_t port = 0;
    FixtureOptions options = parse_fixture_args(argc, argv, port);
    if (options.exit_after_ms >= 0) {
        sleep_ms(options.exit_after_ms);
        return 7;  // 不绑定端口直接退出，供「等待就绪期间进程死亡」用例
    }
    if (port == 0) {
        return 9;  // 未给出端口，视为剧本配置错误
    }
    FixtureServer server;
    if (!server.bind_listener(port, options)) {
        return 9;  // 端口绑定失败
    }
    server.serve_blocking();
    return 0;
}

} // namespace

// 以下用例在全局作用域展开（DEBUG_TEST 宏生成全局类），显式引入模块命名空间
using namespace comm::llama;
using comm::llama::detail::build_request_bytes;
using comm::llama::detail::build_server_argv;
using comm::llama::detail::dechunk;
using comm::llama::detail::json_int_field;
using comm::llama::detail::json_quote;
using comm::llama::detail::json_string_array;
using comm::llama::detail::json_string_field;
using comm::llama::detail::parse_response;
using comm::llama::detail::response_bytes_complete;

// ============================================================================
// 1. JSON 字段工具
// ============================================================================

DEBUG_TEST(llama_json, string_field_depth_one_and_escapes) {
    // 反斜杠与双引号经码点构造（字符 92 / 34），避免源码转义歧义
    const std::string bs(1, static_cast<char>(92));
    const std::string dq(1, '"');
    const std::string json =
        std::string(R"({"outer":"top","nested":{"outer":"inner"},"escaped":"line1)") + bs +
        "nline2" + bs + "t" + bs + dq + "q" + bs + dq + dq + R"(,"unicode":")" + bs +
        "u4e2d" + bs + "u6587" + dq + R"(,"surrogate":")" + bs + "ud83d" + bs + "ude00" +
        dq + R"(,"num":5})";

    // 深度 1 命中：嵌套同名键不覆盖顶层
    auto outer = json_string_field(json, "outer");
    DEBUG_ASSERT_TRUE(outer.ok());
    DEBUG_EXPECT_EQ(outer.value(), std::string("top"));

    // 嵌套对象不是字符串 → parse_error
    auto nested = json_string_field(json, "nested");
    DEBUG_EXPECT_FALSE(nested.ok());
    DEBUG_EXPECT_EQ(nested.error(), LlamaError::parse_error);

    // 键不存在 → not_found
    auto missing = json_string_field(json, "missing");
    DEBUG_EXPECT_FALSE(missing.ok());
    DEBUG_EXPECT_EQ(missing.error(), LlamaError::not_found);

    auto escaped = json_string_field(json, "escaped");
    DEBUG_ASSERT_TRUE(escaped.ok());
    DEBUG_EXPECT_EQ(escaped.value(), std::string("line1\nline2\t\"q\""));

    // \uXXXX 与代理对合并为 UTF-8
    auto unicode = json_string_field(json, "unicode");
    DEBUG_ASSERT_TRUE(unicode.ok());
    DEBUG_EXPECT_EQ(unicode.value(), std::string("\xE4\xB8\xAD\xE6\x96\x87"));
    auto surrogate = json_string_field(json, "surrogate");
    DEBUG_ASSERT_TRUE(surrogate.ok());
    DEBUG_EXPECT_EQ(surrogate.value(), std::string("\xF0\x9F\x98\x80"));

    // 根不是对象 / 语法破损
    DEBUG_EXPECT_EQ(json_string_field("[]", "a").error(), LlamaError::parse_error);
    DEBUG_EXPECT_EQ(json_string_field("{\"a\":}", "a").error(), LlamaError::parse_error);
}

DEBUG_TEST(llama_json, int_field_types_and_bounds) {
    const std::string json =
        R"({"n":42,"neg":-7,"frac":3.5,"str":"8","flag":true,"big":1234567890123})";

    auto n = json_int_field(json, "n");
    DEBUG_ASSERT_TRUE(n.ok());
    DEBUG_EXPECT_EQ(n.value(), 42LL);

    auto neg = json_int_field(json, "neg");
    DEBUG_ASSERT_TRUE(neg.ok());
    DEBUG_EXPECT_EQ(neg.value(), -7LL);

    auto big = json_int_field(json, "big");
    DEBUG_ASSERT_TRUE(big.ok());
    DEBUG_EXPECT_EQ(big.value(), 1234567890123LL);

    DEBUG_EXPECT_EQ(json_int_field(json, "frac").error(), LlamaError::parse_error);
    DEBUG_EXPECT_EQ(json_int_field(json, "str").error(), LlamaError::parse_error);
    DEBUG_EXPECT_EQ(json_int_field(json, "flag").error(), LlamaError::parse_error);
    DEBUG_EXPECT_EQ(json_int_field(json, "missing").error(), LlamaError::not_found);
}

DEBUG_TEST(llama_json, quote_and_array_roundtrip) {
    const std::string text = "he\"llo\\line\n\ttab \x01 ctrl 中文";
    const std::string quoted = json_quote(text);
    DEBUG_EXPECT_EQ(quoted.front(), '"');
    DEBUG_EXPECT_EQ(quoted.back(), '"');

    const std::string wrapper = "{\"k\":" + quoted + "}";
    auto back = json_string_field(wrapper, "k");
    DEBUG_ASSERT_TRUE(back.ok());
    DEBUG_EXPECT_EQ(back.value(), text);

    DEBUG_EXPECT_EQ(json_string_array({"a", "b"}), std::string("[\"a\",\"b\"]"));
    DEBUG_EXPECT_EQ(json_string_array({}), std::string("[]"));
}

// ============================================================================
// 2. HTTP 编解码
// ============================================================================

DEBUG_TEST(llama_http_codec, build_request_layout) {
    HttpRequest request;
    request.host = "127.0.0.1";
    request.port = 8080;
    request.method = "POST";
    request.path = "/completion";
    request.body = "{\"a\":1}";
    request.content_type = "application/json";

    const std::string expected =
        "POST /completion HTTP/1.1\r\n"
        "Host: 127.0.0.1:8080\r\n"
        "Connection: close\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 7\r\n"
        "\r\n"
        "{\"a\":1}";
    DEBUG_EXPECT_EQ(build_request_bytes(request), expected);

    // GET 空体：无 Content-Type，长度为 0
    HttpRequest get_request;
    get_request.host = "127.0.0.1";
    get_request.port = 9;
    const std::string get_bytes = build_request_bytes(get_request);
    DEBUG_EXPECT_TRUE(get_bytes.find("Content-Type:") == std::string::npos);
    DEBUG_EXPECT_TRUE(get_bytes.find("Content-Length: 0\r\n") != std::string::npos);
}

DEBUG_TEST(llama_http_codec, parse_content_length_case_insensitive) {
    const std::string raw =
        "HTTP/1.1 201 Created\r\ncontent-length: 5\r\nConnection: Close\r\n\r\nhello";
    auto parsed = parse_response(raw);
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(parsed.value().status_code, 201);
    DEBUG_EXPECT_EQ(parsed.value().body, std::string("hello"));
    DEBUG_EXPECT_TRUE(parsed.value().ok());

    auto http10 = parse_response("HTTP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n");
    DEBUG_ASSERT_TRUE(http10.ok());
    DEBUG_EXPECT_EQ(http10.value().status_code, 200);
    DEBUG_EXPECT_TRUE(http10.value().ok());
}

DEBUG_TEST(llama_http_codec, parse_chunked_bodies) {
    const std::string raw =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
    auto parsed = parse_response(raw);
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(parsed.value().body, std::string("hello world"));

    // 分块扩展与 trailer
    const std::string with_ext =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5;ext=1\r\nhello\r\n0\r\nX-T: 1\r\n\r\n";
    auto ext_parsed = parse_response(with_ext);
    DEBUG_ASSERT_TRUE(ext_parsed.ok());
    DEBUG_EXPECT_EQ(ext_parsed.value().body, std::string("hello"));

    auto decoded = dechunk("3\r\nabc\r\n0\r\n\r\n");
    DEBUG_ASSERT_TRUE(decoded.ok());
    DEBUG_EXPECT_EQ(decoded.value(), std::string("abc"));
    DEBUG_EXPECT_EQ(dechunk("zz\r\n").error(), LlamaError::parse_error);
    DEBUG_EXPECT_EQ(dechunk("5\r\nab").error(), LlamaError::parse_error);
}

DEBUG_TEST(llama_http_codec, parse_rejects_malformed_streams) {
    // 头部不完整
    DEBUG_EXPECT_EQ(parse_response("HTTP/1.1 200 OK\r\n").error(), LlamaError::parse_error);
    // 状态行非法
    DEBUG_EXPECT_EQ(parse_response("NOTHTTP\r\n\r\nabc").error(), LlamaError::parse_error);
    DEBUG_EXPECT_EQ(parse_response("HTTP/1.1 ABC OK\r\n\r\n").error(),
                    LlamaError::parse_error);
    // 声明长度大于实际
    const std::string truncated =
        "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc";
    DEBUG_EXPECT_EQ(parse_response(truncated).error(), LlamaError::parse_error);
    // 头部行缺冒号
    DEBUG_EXPECT_EQ(parse_response("HTTP/1.1 200 OK\r\nBadHeader\r\n\r\n").error(),
                    LlamaError::parse_error);

    // 收齐判定：头部未齐继续读；长度满足收齐；超大头视为非法
    bool complete = false;
    DEBUG_EXPECT_TRUE(response_bytes_complete("HTTP/1.1 200 OK\r\nCont", complete));
    DEBUG_EXPECT_FALSE(complete);
    DEBUG_EXPECT_TRUE(
        response_bytes_complete("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nab", complete));
    DEBUG_EXPECT_TRUE(complete);
    DEBUG_EXPECT_TRUE(response_bytes_complete(
        "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nab", complete));
    DEBUG_EXPECT_FALSE(complete);
    const std::string oversized(70 * 1024, 'x');
    DEBUG_EXPECT_FALSE(response_bytes_complete(oversized, complete));
}

// ============================================================================
// 3. 传输层（进程内夹具 + 真实套接字）
// ============================================================================

DEBUG_TEST(llama_transport, health_and_post_roundtrip) {
    const std::uint16_t port = pick_free_port();
    DEBUG_ASSERT_NE(port, 0);
    FixtureServer fixture;
    FixtureOptions options;
    options.argv = {"--fixture-server", "--port", std::to_string(port)};
    DEBUG_ASSERT_TRUE(fixture.bind_listener(port, options));
    fixture.serve_thread();

    auto transport = make_socket_transport();
    HttpRequest health;
    health.host = "127.0.0.1";
    health.port = port;
    health.path = "/health";
    auto health_response = transport->send(health);
    DEBUG_ASSERT_TRUE(health_response.ok());
    DEBUG_EXPECT_EQ(health_response.value().status_code, 200);
    DEBUG_EXPECT_TRUE(health_response.value().body.find("\"ok\"") != std::string::npos);

    HttpRequest completion;
    completion.host = "127.0.0.1";
    completion.port = port;
    completion.method = "POST";
    completion.path = "/completion";
    completion.body = "{\"prompt\":\"hi\"}";
    completion.content_type = "application/json";
    auto post_response = transport->send(completion);
    DEBUG_ASSERT_TRUE(post_response.ok());
    DEBUG_EXPECT_EQ(post_response.value().status_code, 200);
    DEBUG_EXPECT_TRUE(post_response.value().body.find("echo:hi") != std::string::npos);

    fixture.stop();
}

DEBUG_TEST(llama_transport, connection_refused_is_connection_failed) {
    const std::uint16_t port = pick_free_port();  // 取完即放，无人监听
    DEBUG_ASSERT_NE(port, 0);
    auto transport = make_socket_transport();
    HttpRequest request;
    request.host = "127.0.0.1";
    request.port = port;
    request.timeout_ms = 1000;
    auto response = transport->send(request);
    DEBUG_EXPECT_FALSE(response.ok());
    DEBUG_EXPECT_EQ(response.error(), LlamaError::connection_failed);
}

DEBUG_TEST(llama_transport, stall_hits_request_timeout) {
    const std::uint16_t port = pick_free_port();
    DEBUG_ASSERT_NE(port, 0);
    FixtureServer fixture;
    FixtureOptions options;
    options.stall = true;
    DEBUG_ASSERT_TRUE(fixture.bind_listener(port, options));
    fixture.serve_thread();

    auto transport = make_socket_transport();
    HttpRequest request;
    request.host = "127.0.0.1";
    request.port = port;
    request.timeout_ms = 300;
    const auto began = std::chrono::steady_clock::now();
    auto response = transport->send(request);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - began)
                             .count();
    DEBUG_EXPECT_FALSE(response.ok());
    DEBUG_EXPECT_EQ(response.error(), LlamaError::timeout);
    DEBUG_EXPECT_TRUE(elapsed >= 250);
    DEBUG_EXPECT_TRUE(elapsed < 3000);

    fixture.stop();
}

DEBUG_TEST(llama_transport, truncated_response_is_rejected) {
    const std::uint16_t port = pick_free_port();
    DEBUG_ASSERT_NE(port, 0);
    FixtureServer fixture;
    FixtureOptions options;
    options.truncate = true;
    DEBUG_ASSERT_TRUE(fixture.bind_listener(port, options));
    fixture.serve_thread();

    auto transport = make_socket_transport();
    HttpRequest request;
    request.host = "127.0.0.1";
    request.port = port;
    request.timeout_ms = 2000;
    auto response = transport->send(request);
    DEBUG_EXPECT_FALSE(response.ok());
    DEBUG_EXPECT_EQ(response.error(), LlamaError::request_failed);

    fixture.stop();
}

DEBUG_TEST(llama_transport, request_validation_rejects_bad_input) {
    auto transport = make_socket_transport();
    HttpRequest request;
    request.host = "127.0.0.1";
    request.port = 8080;

    request.path = "health";
    DEBUG_EXPECT_EQ(transport->send(request).error(), LlamaError::invalid_argument);
    request.path = "/ok\r\nInjected: 1";
    DEBUG_EXPECT_EQ(transport->send(request).error(), LlamaError::invalid_argument);

    request.path = "/health";
    request.port = 0;
    DEBUG_EXPECT_EQ(transport->send(request).error(), LlamaError::invalid_argument);

    request.port = 8080;
    request.host.clear();
    DEBUG_EXPECT_EQ(transport->send(request).error(), LlamaError::invalid_argument);

    request.host = "127.0.0.1";
    request.method.clear();
    DEBUG_EXPECT_EQ(transport->send(request).error(), LlamaError::invalid_argument);
    request.method = "GE T";
    DEBUG_EXPECT_EQ(transport->send(request).error(), LlamaError::invalid_argument);

    request.method = "GET";
    request.timeout_ms = 0;
    DEBUG_EXPECT_EQ(transport->send(request).error(), LlamaError::invalid_argument);
}

// ============================================================================
// 4. HTTP 接口层（mock 编排 + 夹具集成）
// ============================================================================

DEBUG_TEST(llama_api, health_reports_ready_and_loading) {
    auto mock = std::make_shared<MockTransport>();
    mock->steps = {mock_http(503, R"({"status":"loading"})"),
                   mock_http(200, R"({"status":"ok"})")};
    LlamaApi api("127.0.0.1", 18080, mock);

    auto loading = api.health();
    DEBUG_ASSERT_TRUE(loading.ok());
    DEBUG_EXPECT_FALSE(loading.value().ready);
    DEBUG_EXPECT_EQ(loading.value().status_code, 503);
    DEBUG_EXPECT_EQ(loading.value().status, std::string("loading"));

    auto ready = api.health();
    DEBUG_ASSERT_TRUE(ready.ok());
    DEBUG_EXPECT_TRUE(ready.value().ready);
    DEBUG_EXPECT_EQ(ready.value().status, std::string("ok"));

    DEBUG_ASSERT_EQ(static_cast<int>(mock->requests.size()), 2);
    DEBUG_EXPECT_EQ(mock->requests[0].method, std::string("GET"));
    DEBUG_EXPECT_EQ(mock->requests[0].path, std::string("/health"));
    DEBUG_EXPECT_EQ(mock->requests[0].host, std::string("127.0.0.1"));
    DEBUG_EXPECT_EQ(mock->requests[0].port, 18080);
}

DEBUG_TEST(llama_api, wait_ready_retries_transport_errors) {
    auto mock = std::make_shared<MockTransport>();
    mock->steps = {mock_error(LlamaError::connection_failed),
                   mock_error(LlamaError::connection_failed),
                   mock_http(200, R"({"status":"ok"})")};
    LlamaApi api("127.0.0.1", 18081, mock);

    auto result = api.wait_ready(2000, 10);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value().ready);
    DEBUG_EXPECT_EQ(mock->calls, 3);
}

DEBUG_TEST(llama_api, wait_ready_times_out_on_loading) {
    auto mock = std::make_shared<MockTransport>();
    mock->steps = {mock_http(503, R"({"status":"loading"})")};
    LlamaApi api("127.0.0.1", 18082, mock);

    auto result = api.wait_ready(150, 20);
    DEBUG_EXPECT_FALSE(result.ok());
    DEBUG_EXPECT_EQ(result.error(), LlamaError::timeout);
    DEBUG_EXPECT_TRUE(mock->calls >= 3);
    DEBUG_EXPECT_TRUE(result.message().find("503") != std::string::npos);

    DEBUG_EXPECT_EQ(api.wait_ready(0, 10).error(), LlamaError::invalid_argument);
    DEBUG_EXPECT_EQ(api.wait_ready(100, 0).error(), LlamaError::invalid_argument);
}

DEBUG_TEST(llama_api, complete_builds_request_and_parses_response) {
    auto mock = std::make_shared<MockTransport>();
    mock->steps = {
        mock_http(200, R"({"content":"hello","stop_reason":"stop","tokens_predicted":42})")};
    LlamaApi api("127.0.0.1", 18083, mock);

    CompletionRequest request;
    request.prompt = "a\"b\nc";
    request.n_predict = 16;
    request.temperature = 0.7f;
    request.stop = {"x", "y"};
    auto result = api.complete(request);
    DEBUG_ASSERT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().content, std::string("hello"));
    DEBUG_EXPECT_EQ(result.value().stop_reason, std::string("stop"));
    DEBUG_EXPECT_EQ(result.value().tokens_predicted, 42);
    DEBUG_EXPECT_TRUE(result.value().raw_json.find("\"content\"") != std::string::npos);

    DEBUG_ASSERT_EQ(static_cast<int>(mock->requests.size()), 1);
    const HttpRequest& sent = mock->requests[0];
    DEBUG_EXPECT_EQ(sent.method, std::string("POST"));
    DEBUG_EXPECT_EQ(sent.path, std::string("/completion"));
    DEBUG_EXPECT_EQ(sent.content_type, std::string("application/json"));
    DEBUG_EXPECT_TRUE(sent.body.find(json_quote(request.prompt)) != std::string::npos);
    DEBUG_EXPECT_TRUE(sent.body.find("\"n_predict\":16") != std::string::npos);
    DEBUG_EXPECT_TRUE(sent.body.find("\"temperature\":0.7") != std::string::npos);
    DEBUG_EXPECT_TRUE(sent.body.find(json_string_array({"x", "y"})) !=
                      std::string::npos);
}

DEBUG_TEST(llama_api, complete_error_paths) {
    LlamaApi api("127.0.0.1", 18084, std::make_shared<MockTransport>());

    // 空 prompt 在发线前拒绝
    CompletionRequest empty;
    DEBUG_EXPECT_EQ(api.complete(empty).error(), LlamaError::invalid_argument);

    auto mock = std::make_shared<MockTransport>();
    mock->steps = {mock_http(500, R"({"error":"boom"})")};
    LlamaApi failing("127.0.0.1", 18085, mock);
    CompletionRequest request;
    request.prompt = "hi";
    auto http_failure = failing.complete(request);
    DEBUG_EXPECT_FALSE(http_failure.ok());
    DEBUG_EXPECT_EQ(http_failure.error(), LlamaError::http_error);
    DEBUG_EXPECT_TRUE(http_failure.message().find("500") != std::string::npos);

    mock->steps = {mock_http(200, R"({"n_ctx":2048})")};
    auto missing_content = failing.complete(request);
    DEBUG_EXPECT_EQ(missing_content.error(), LlamaError::parse_error);

    mock->steps = {mock_http(200, "not json at all")};
    auto garbage = failing.complete(request);
    DEBUG_EXPECT_EQ(garbage.error(), LlamaError::parse_error);

    mock->steps = {mock_error(LlamaError::connection_failed)};
    auto transport_failure = failing.complete(request);
    DEBUG_EXPECT_EQ(transport_failure.error(), LlamaError::connection_failed);
}

DEBUG_TEST(llama_api, props_and_extension_points) {
    auto mock = std::make_shared<MockTransport>();
    mock->steps = {mock_http(200, R"({"n_ctx":2048})")};
    LlamaApi api("127.0.0.1", 18086, mock);

    auto props = api.props_json();
    DEBUG_ASSERT_TRUE(props.ok());
    DEBUG_EXPECT_TRUE(props.value().find("n_ctx") != std::string::npos);

    // get/post 扩展点：非 2xx 原样透传，由调用方判定
    auto custom = api.get("/custom/endpoint");
    DEBUG_ASSERT_TRUE(custom.ok());
    DEBUG_EXPECT_EQ(custom.value().status_code, 200);
    DEBUG_EXPECT_EQ(mock->requests.back().path, std::string("/custom/endpoint"));

    auto posted = api.post("/custom/post", "payload", "text/plain");
    DEBUG_ASSERT_TRUE(posted.ok());
    DEBUG_EXPECT_EQ(mock->requests.back().body, std::string("payload"));
    DEBUG_EXPECT_EQ(mock->requests.back().content_type, std::string("text/plain"));

    DEBUG_EXPECT_EQ(api.get("no-slash").error(), LlamaError::invalid_argument);
    DEBUG_EXPECT_EQ(api.post("no-slash", "").error(), LlamaError::invalid_argument);
    DEBUG_EXPECT_EQ(api.base_url(), std::string("http://127.0.0.1:18086"));
}

DEBUG_TEST(llama_api, fixture_integration_roundtrip) {
    const std::uint16_t port = pick_free_port();
    DEBUG_ASSERT_NE(port, 0);
    FixtureServer fixture;
    FixtureOptions options;
    options.argv = {"--fixture-server"};
    DEBUG_ASSERT_TRUE(fixture.bind_listener(port, options));
    fixture.serve_thread();

    LlamaApi api("127.0.0.1", port);
    auto health = api.health();
    DEBUG_ASSERT_TRUE(health.ok());
    DEBUG_EXPECT_TRUE(health.value().ready);
    DEBUG_EXPECT_EQ(health.value().status, std::string("ok"));

    // prompt 经请求 JSON 转义、服务端反转义、响应再转义后回传——全链路无损
    CompletionRequest request;
    request.prompt = "say \"hi\"\nnext\tline 中文";
    auto completion = api.complete(request);
    DEBUG_ASSERT_TRUE(completion.ok());
    DEBUG_EXPECT_EQ(completion.value().content, std::string("echo:") + request.prompt);
    DEBUG_EXPECT_EQ(completion.value().stop_reason, std::string("stop"));
    DEBUG_EXPECT_EQ(completion.value().tokens_predicted, 3);

    auto props = api.props_json();
    DEBUG_ASSERT_TRUE(props.ok());
    DEBUG_EXPECT_TRUE(props.value().find("\"n_ctx\":2048") != std::string::npos);

    // 404 端点：get 原样透传非 2xx
    auto missing = api.get("/nope");
    DEBUG_ASSERT_TRUE(missing.ok());
    DEBUG_EXPECT_EQ(missing.value().status_code, 404);

    fixture.stop();
}

// ============================================================================
// 5. 生命周期（子进程夹具经 comm::ProcessPipe 拉起）
// ============================================================================

DEBUG_TEST(llama_server, argv_building_is_pure_and_optional) {
    ServerConfig config;
    config.model_path = "m.gguf";
    config.host = "0.0.0.0";
    config.port = 9999;
    config.ctx_size = 4096;
    config.threads = 8;
    config.extra_args = {"--verbose"};
    DEBUG_EXPECT_EQ(
        join_argv(build_server_argv(config)),
        std::string("--model|m.gguf|--host|0.0.0.0|--port|9999|--ctx-size|4096|--threads|8|--verbose"));

    // 数值为 0、字段为空时省略对应开关，host 回退 127.0.0.1
    ServerConfig minimal;
    minimal.port = 8080;
    DEBUG_EXPECT_EQ(join_argv(build_server_argv(minimal)),
                    std::string("--host|127.0.0.1|--port|8080"));
}

DEBUG_TEST(llama_server, start_validates_arguments) {
    LlamaServer server;
    ServerConfig config;

    auto empty = server.start(config);
    DEBUG_EXPECT_FALSE(empty.ok());
    DEBUG_EXPECT_EQ(empty.error(), LlamaError::invalid_argument);
    DEBUG_EXPECT_EQ(server.state(), ServerState::idle);

    config.executable_path = "E:/definitely/not/here/llama-server-does-not-exist.exe";
    config.port = 1234;
    auto missing = server.start(config);
    DEBUG_EXPECT_FALSE(missing.ok());
    DEBUG_EXPECT_EQ(missing.error(), LlamaError::executable_not_found);
    DEBUG_EXPECT_EQ(server.state(), ServerState::idle);

    config.executable_path = to_utf8(file::get_executable_path());
    config.port = 0;
    auto bad_port = server.start(config);
    DEBUG_EXPECT_FALSE(bad_port.ok());
    DEBUG_EXPECT_EQ(bad_port.error(), LlamaError::invalid_argument);
    DEBUG_EXPECT_EQ(server.state(), ServerState::idle);

    // 未启动即等待/停止
    DEBUG_EXPECT_EQ(server.wait_ready().error(), LlamaError::invalid_state);
    DEBUG_EXPECT_EQ(server.stop().error(), LlamaError::invalid_state);
    DEBUG_EXPECT_EQ(server.process_id(), 0UL);
}

DEBUG_TEST(llama_server, lifecycle_ready_argv_and_graceful_stop) {
    const std::uint16_t port = pick_free_port();
    DEBUG_ASSERT_NE(port, 0);

    LlamaServer server;
    ServerConfig config;
    config.executable_path = to_utf8(file::get_executable_path());
    config.model_path = "D:/models/fixture.gguf";
    config.port = port;
    config.ready_timeout_ms = 10000;
    config.ready_interval_ms = 50;
    // 夹具剧本：300ms 后就绪；尾部带元字符的单参数验证 argv 化不被 shell 解释
    config.extra_args = {"--fixture-server", "--ready-delay-ms", "300", "--alias",
                         "a b&c|d\"e"};

    auto started = server.start(config);
    DEBUG_ASSERT_TRUE(started.ok());
    DEBUG_EXPECT_EQ(server.state(), ServerState::running);
    DEBUG_EXPECT_TRUE(server.process_alive());
    DEBUG_EXPECT_TRUE(server.process_id() > 0);
    DEBUG_EXPECT_TRUE(server.native_process_handle() != nullptr);

    // 重复启动被状态机拒绝
    DEBUG_EXPECT_EQ(server.start(config).error(), LlamaError::invalid_state);

    auto ready = server.wait_ready();
    DEBUG_ASSERT_TRUE(ready.ok());
    DEBUG_EXPECT_EQ(server.state(), ServerState::running);

    auto health = server.api().health();
    DEBUG_ASSERT_TRUE(health.ok());
    DEBUG_EXPECT_TRUE(health.value().ready);

    // argv 透传核对：基础开关与特殊字符参数逐字回显
    auto props = server.api().props_json();
    DEBUG_ASSERT_TRUE(props.ok());
    DEBUG_EXPECT_TRUE(props.value().find(json_quote("--model")) != std::string::npos);
    DEBUG_EXPECT_TRUE(props.value().find(json_quote("D:/models/fixture.gguf")) !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(props.value().find(json_quote("--port")) != std::string::npos);
    DEBUG_EXPECT_TRUE(
        props.value().find(json_quote(std::to_string(port))) != std::string::npos);
    DEBUG_EXPECT_TRUE(props.value().find(json_quote("a b&c|d\"e")) != std::string::npos);

    auto stopped = server.stop();
    DEBUG_ASSERT_TRUE(stopped.ok());
    DEBUG_EXPECT_TRUE(stopped.value().was_running);
    DEBUG_EXPECT_TRUE(stopped.value().graceful);  // 夹具实现 shutdown 端点
    DEBUG_EXPECT_FALSE(server.process_alive());
    DEBUG_EXPECT_EQ(server.state(), ServerState::stopped);
    DEBUG_EXPECT_EQ(server.process_exit_code(), 0UL);

    // 幂等：再次 stop 不再杀进程
    auto again = server.stop();
    DEBUG_ASSERT_TRUE(again.ok());
    DEBUG_EXPECT_FALSE(again.value().was_running);
    DEBUG_EXPECT_EQ(server.state(), ServerState::stopped);
}

DEBUG_TEST(llama_server, wait_ready_times_out_but_server_keeps_running) {
    const std::uint16_t port = pick_free_port();
    DEBUG_ASSERT_NE(port, 0);

    LlamaServer server;
    ServerConfig config;
    config.executable_path = to_utf8(file::get_executable_path());
    config.port = port;
    config.ready_interval_ms = 50;
    config.extra_args = {"--fixture-server", "--ready-delay-ms", "3000"};

    DEBUG_ASSERT_TRUE(server.start(config).ok());
    auto ready = server.wait_ready(400, 50);
    DEBUG_EXPECT_FALSE(ready.ok());
    DEBUG_EXPECT_EQ(ready.error(), LlamaError::timeout);
    DEBUG_EXPECT_EQ(server.state(), ServerState::running);  // 超时不是进程故障

    auto stopped = server.stop();
    DEBUG_ASSERT_TRUE(stopped.ok());
    DEBUG_EXPECT_EQ(server.state(), ServerState::stopped);
}

DEBUG_TEST(llama_server, process_death_during_wait_is_detected) {
    const std::uint16_t port = pick_free_port();
    DEBUG_ASSERT_NE(port, 0);

    LlamaServer server;
    ServerConfig config;
    config.executable_path = to_utf8(file::get_executable_path());
    config.port = port;
    config.ready_interval_ms = 50;
    config.extra_args = {"--fixture-server", "--exit-after-ms", "100"};

    DEBUG_ASSERT_TRUE(server.start(config).ok());
    auto ready = server.wait_ready(5000, 50);
    DEBUG_EXPECT_FALSE(ready.ok());
    DEBUG_EXPECT_EQ(ready.error(), LlamaError::process_not_running);
    DEBUG_EXPECT_EQ(server.state(), ServerState::failed);
    DEBUG_EXPECT_FALSE(server.process_alive());
    sleep_ms(200);  // 读线程回填退出码
    DEBUG_EXPECT_EQ(server.process_exit_code(), 7UL);

    auto stopped = server.stop();
    DEBUG_ASSERT_TRUE(stopped.ok());
    DEBUG_EXPECT_FALSE(stopped.value().was_running);
    DEBUG_EXPECT_EQ(server.state(), ServerState::stopped);
}

DEBUG_TEST(llama_server, stop_force_fallback_when_shutdown_rejected) {
    // 优雅路径：夹具接受 shutdown 端点
    const std::uint16_t graceful_port = pick_free_port();
    DEBUG_ASSERT_NE(graceful_port, 0);
    LlamaServer graceful;
    ServerConfig graceful_config;
    graceful_config.executable_path = to_utf8(file::get_executable_path());
    graceful_config.port = graceful_port;
    graceful_config.extra_args = {"--fixture-server", "--shutdown", "ok"};
    DEBUG_ASSERT_TRUE(graceful.start(graceful_config).ok());
    // 先等夹具真正开始服务再停机，避免子进程启动竞态把优雅路径误判成强停
    DEBUG_ASSERT_TRUE(graceful.wait_ready(5000, 50).ok());
    auto graceful_stop = graceful.stop();
    DEBUG_ASSERT_TRUE(graceful_stop.ok());
    DEBUG_EXPECT_TRUE(graceful_stop.value().was_running);
    DEBUG_EXPECT_TRUE(graceful_stop.value().graceful);
    DEBUG_EXPECT_FALSE(graceful.process_alive());
    DEBUG_EXPECT_EQ(graceful.state(), ServerState::stopped);

    // 强制兜底：夹具拒绝 shutdown（501），超时后强停
    const std::uint16_t force_port = pick_free_port();
    DEBUG_ASSERT_NE(force_port, 0);
    LlamaServer forced;
    ServerConfig force_config;
    force_config.executable_path = to_utf8(file::get_executable_path());
    force_config.port = force_port;
    force_config.stop_grace_ms = 500;
    force_config.extra_args = {"--fixture-server", "--shutdown", "ignore"};
    DEBUG_ASSERT_TRUE(forced.start(force_config).ok());
    auto force_stop = forced.stop();
    DEBUG_ASSERT_TRUE(force_stop.ok());
    DEBUG_EXPECT_TRUE(force_stop.value().was_running);
    DEBUG_EXPECT_FALSE(force_stop.value().graceful);
    DEBUG_EXPECT_FALSE(forced.process_alive());
    DEBUG_EXPECT_EQ(forced.state(), ServerState::stopped);
}

DEBUG_TEST(llama_server, destructor_force_stops_leftover_process) {
    unsigned long pid = 0;
    {
        LlamaServer server;
        ServerConfig config;
        config.executable_path = to_utf8(file::get_executable_path());
        const std::uint16_t port = pick_free_port();
        DEBUG_ASSERT_NE(port, 0);
        config.port = port;
        config.extra_args = {"--fixture-server", "--ready-delay-ms", "60000"};
        DEBUG_ASSERT_TRUE(server.start(config).ok());
        pid = server.process_id();
        DEBUG_ASSERT_TRUE(pid > 0);
        // 不调用 stop：作用域结束时析构必须自行强停
    }
    DEBUG_EXPECT_TRUE(wait_process_exit(pid, 8000));
    DEBUG_EXPECT_TRUE(process_exited(pid));
}

// ============================================================================
// 入口：测试程序同时充当 llama-server 夹具子进程（--fixture-server 剧本）
// ============================================================================

int main(int argc, char** argv) {
    // 测试进程与夹具子进程都直接创建套接字（端口探测、夹具监听），先于任何
    // 库传输调用；必须在入口一次性初始化 Winsock，否则 socket 返回 10093。
    // （库内 ensure_socket_layer 的惰性初始化只覆盖库自己的调用路径）
#ifdef _WIN32
    WSADATA wsa_data;
    WSAStartup(MAKEWORD(2, 2), &wsa_data);
#endif
    // 夹具子进程的 --fixture-server 不在 argv[1]：生命周期用例经 build_server_argv
    // 生成的 argv 是 exe --model … --fixture-server …，必须全参数扫描，否则子进程
    // 会误入测试主流程、递归拉起孙子进程。
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--fixture-server") {
            return run_fixture_child(argc, argv);
        }
    }
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
