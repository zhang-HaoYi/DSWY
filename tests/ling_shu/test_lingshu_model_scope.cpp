/// @file test_lingshu_model_scope.cpp
/// @brief 灵枢魔搭链路单元测试（debug::test 框架，全程离线不依赖外网）
///
/// 覆盖方案 T5 质量门的测试项：
/// - fetch_body 接缝：录播真实 chunked 字节流喂公开入口，断言净荷不被二次解码（回归前任致命 bug）
/// - chunked 解码正确性（多块 / 扩展字段 / 大写十六进制 / trailer / 非法 / 截断）
/// - dechunk_file 流式解码与截断断言删残（方案 0.4 第三层）
/// - SHA-256 已知向量与文件哈希、哈希比对口径
/// - 魔搭搜索 / 文件清单 / 详情响应解析（用实测录制的 fixture，不依赖网络）
/// - install 路径解析（config models 相对路径已由 load_config 按 exe 目录解析，
///   本处覆盖在其下拼仓库目录名与非法名拒绝）
/// - 安装清单过滤（质量轮挂账项）：.gguf 全要 + 根级 1MB 内元数据，其余跳过
/// - 下载进度回调（T4）：重定向多跳累加 / chunked 后置净荷 / 缺 total 容错 / 多文件汇总
///
/// C10：本 TU 不包含任何 JSON 头（JSON 细节封装在 model_scope_client.cpp 内）。

#include <debug/test.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "network/network.hpp"
#include "network/platform.hpp"
#include "network/socket.hpp"
#include "model_scope/chunked_decode.h"
#include "model_scope/http_fetch.h"
#include "model_scope/model_scope_client.h"
#include "model_scope/sha256.h"
#include "task/task_registry.h"

namespace fs = std::filesystem;

namespace {

// 独立临时目录（不污染仓库树）
fs::path make_test_dir(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_bytes(const fs::path& path, const std::string& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
}

std::string read_all(const fs::path& path, bool& ok) {
    std::ifstream in(path, std::ios::binary);
    ok = in.is_open();
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return data;
}

// ---- fetch_body 接缝回归：录播真实 chunked 响应的原始分帧字节 ----

// 由 parse_search_response 可解析的干净 JSON 净荷（录播对象）
const char* k_chunked_json_payload =
    "{\"Code\":200,\"Data\":{\"Model\":{\"TotalCount\":1,\"Models\":["
    "{\"Path\":\"Qwen\",\"Name\":\"Qwen2.5-0.5B-Instruct\",\"ChineseName\":\"千问2.5\","
    "\"Downloads\":15418679,\"License\":\"apache-2.0\",\"Revision\":\"master\"}]}}}";

// 把净荷切成多块，含大写十六进制 size 行、size 行扩展字段、以及终止块后的 trailer；
// 长度行与 trailer 残留若被带进净荷，parse_search_response 必然解析失败。
std::string make_chunked_wire(const std::string& payload, bool truncated) {
    const std::size_t split = payload.size() / 2;
    const std::string head = payload.substr(0, split);
    const std::string tail = payload.substr(split);
    const char hex[] = "0123456789ABCDEF";
    const auto size_line = [&](std::size_t n) {
        std::string digits;  // 先收集低位，再反转成正常十六进制顺序
        do {
            digits.push_back(hex[n & 0xF]);
            n >>= 4;
        } while (n > 0);
        return std::string(digits.rbegin(), digits.rend());
    };
    std::string wire;
    // HTTP 响应头（chunked 无 Content-Length）：request_once 先读到 \r\n\r\n 为止
    wire += "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n";
    wire += size_line(head.size()) + ";ext=1\r\n" + head + "\r\n";  // 扩展字段 + 大写十六进制
    if (!truncated) {
        wire += size_line(tail.size()) + "\r\n" + tail + "\r\n";
        wire += "0\r\nX-Trailer: v\r\n\r\n";  // 终止块 + trailer
    }
    // truncated=true 时只发第一块即关闭连接，终止块缺失
    return wire;
}

// 本地回环录播服务端：用 network socket 原语监听 127.0.0.1:0，接受一次连接后把
// 录播的 chunked 字节流原样吐出并关闭写端；全程不访问外网，但 fetch_body 走的是
// 真实的 request_once + ChunkedDecoder + fetch_body 消费路径。
class ChunkedReplayServer {
public:
    explicit ChunkedReplayServer(std::string wire)
        : listener_(network::protocol_type::tcp), wire_(std::move(wire)), stop_(false) {}

    ~ChunkedReplayServer() {
        stop_.store(true);
        if (listener_.get_handle() != 0 && listener_.is_open()) {
            listener_.close();  // 唤醒 accept 的阻塞读
        }
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    bool start() {
        if (!network::init()) {
            return false;
        }
        auto result = listener_.open();
        if (!result.ok()) {
            return false;
        }
        result = listener_.bind(network::ipv4_address::loopback(0));
        if (!result.ok()) {
            return false;
        }
        listen_handle_ = listener_.get_handle();
        result = network::platform::detail::listen_socket(listen_handle_, 1);
        if (!result.ok()) {
            return false;
        }
        // port 由 bind(loopback(0)) 分配，getsockname 取回
        struct sockaddr_in addr;
        socklen_t addr_len = sizeof(addr);
        if (getsockname(listen_handle_, reinterpret_cast<struct sockaddr*>(&addr), &addr_len) != 0) {
            return false;
        }
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this]() { serve_loop(); });
        return true;
    }

    uint16_t port() const { return port_; }

private:
    void serve_loop() {
        while (!stop_.load()) {
            struct sockaddr_in peer;
            std::memset(&peer, 0, sizeof(peer));
            size_t peer_len = sizeof(peer);
            auto accepted = network::platform::detail::accept_socket(
                listen_handle_, &peer, &peer_len);
            if (!accepted.ok()) {
                if (stop_.load()) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            const auto client = accepted.value();
            char buf[1024];
            // 读掉客户端请求头（fetch_body 只发一次），随后回录播字节
            network::platform::detail::receive_socket(client, buf, sizeof(buf));
            std::size_t sent = 0;
            while (sent < wire_.size() && !stop_.load()) {
                const int n = network::platform::detail::send_socket(
                    client, wire_.data() + sent, wire_.size() - sent);
                if (n <= 0) {
                    break;
                }
                sent += static_cast<std::size_t>(n);
            }
            network::platform::detail::close_socket(client);
            break;  // 本测试只需服务一次请求
        }
    }

    network::socket listener_;
    std::string wire_;
    uint16_t port_ = 0;
    network::handle_type listen_handle_ = 0;  // start() 里 open 后 get_handle 覆盖
    std::atomic<bool> stop_;
    std::thread thread_;
};

// ---- 实测录制样例（2026-12-03，节选自真实响应，字段结构未改动） ----

const char* k_search_fixture =
    "{\"Code\":200,\"Data\":{\"Model\":{\"TotalCount\":709,\"Models\":["
    "{\"Path\":\"Qwen\",\"Name\":\"Qwen2.5-0.5B-Instruct\",\"ChineseName\":\"千问2.5-0.5B-Instruct\","
    "\"Downloads\":15418679,\"License\":\"apache-2.0\",\"Revision\":\"master\"},"
    "{\"Path\":\"Qwen\",\"Name\":\"Qwen2.5-0.5B\",\"ChineseName\":\"千问2.5-0.5B-预训练\","
    "\"Downloads\":475733,\"License\":\"apache-2.0\",\"Revision\":\"master\"}]}}}";

const char* k_files_fixture =
    "{\"Code\":200,\"Data\":{\"Files\":["
    "{\"Path\":\".gitattributes\",\"Size\":1519,\"Sha256\":\"11ad7efa24975ee4b0c3c3a38ed18737f0658a5f75a0a96787b576a78a023361\",\"Type\":\"blob\"},"
    "{\"Path\":\"LICENSE\",\"Size\":11343,\"Sha256\":\"832dd9e00a68dd83b3c3fb9f5588dad7dcf337a0db50f7d9483f310cd292e92e\",\"Type\":\"blob\"},"
    "{\"Path\":\"configs\",\"Size\":0,\"Sha256\":\"\",\"Type\":\"tree\"},"
    "{\"Path\":\"config.json\",\"Size\":659,\"Sha256\":\"18e18afcaccafade98daf13a54092927904649e1dd4eba8299ab717d5d94ff45\",\"Type\":\"blob\"}]}}";

const char* k_detail_fixture =
    "{\"Code\":200,\"Data\":{\"Path\":\"Qwen\",\"Name\":\"Qwen2.5-0.5B-Instruct\","
    "\"ChineseName\":\"千问2.5-0.5B-Instruct\",\"License\":\"apache-2.0\","
    "\"Downloads\":15418679,\"StorageSize\":999604128,"
    "\"Description\":\"Qwen 2.5系列开源模型基于更大的训练数据集训练而成，"
    "在编程能力、数学能力以及指令遵循能力等方面都有显著提升。\"}}";

// 多连接顺序录播服务端：按连接次序逐条吐出响应字节流（如 302 + 200 两跳），
// 全程只监听 127.0.0.1，不访问外网。
class MultiResponseReplayServer {
public:
    explicit MultiResponseReplayServer(std::vector<std::string> wires)
        : listener_(network::protocol_type::tcp), wires_(std::move(wires)), stop_(false) {}

    ~MultiResponseReplayServer() {
        stop_.store(true);
        if (listener_.get_handle() != 0 && listener_.is_open()) {
            listener_.close();
        }
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    bool start() {
        if (!network::init()) {
            return false;
        }
        auto result = listener_.open();
        if (!result.ok()) {
            return false;
        }
        result = listener_.bind(network::ipv4_address::loopback(0));
        if (!result.ok()) {
            return false;
        }
        listen_handle_ = listener_.get_handle();
        result = network::platform::detail::listen_socket(listen_handle_, 4);
        if (!result.ok()) {
            return false;
        }
        struct sockaddr_in addr;
        socklen_t addr_len = sizeof(addr);
        if (getsockname(listen_handle_, reinterpret_cast<struct sockaddr*>(&addr), &addr_len) != 0) {
            return false;
        }
        port_ = ntohs(addr.sin_port);
        thread_ = std::thread([this]() { serve_loop(); });
        return true;
    }

    uint16_t port() const { return port_; }

private:
    void serve_loop() {
        for (const std::string& wire : wires_) {
            if (stop_.load()) {
                break;
            }
            struct sockaddr_in peer;
            std::memset(&peer, 0, sizeof(peer));
            size_t peer_len = sizeof(peer);
            auto accepted = network::platform::detail::accept_socket(
                listen_handle_, &peer, &peer_len);
            if (!accepted.ok()) {
                break;
            }
            const auto client = accepted.value();
            char buf[1024];
            network::platform::detail::receive_socket(client, buf, sizeof(buf));
            std::size_t sent = 0;
            while (sent < wire.size() && !stop_.load()) {
                const int n = network::platform::detail::send_socket(
                    client, wire.data() + sent, wire.size() - sent);
                if (n <= 0) {
                    break;
                }
                sent += static_cast<std::size_t>(n);
            }
            network::platform::detail::close_socket(client);
        }
    }

    network::socket listener_;
    std::vector<std::string> wires_;
    uint16_t port_ = 0;
    network::handle_type listen_handle_ = 0;
    std::atomic<bool> stop_;
    std::thread thread_;
};

} // namespace

// ==================== fetch_body 接缝回归（前任二次解码致命 bug） ====================

// 录播真实 chunked 帧（含分帧头 / 扩展字段 / trailer）喂公开入口 fetch_body，
// 断言输出是可直接被 parse_search_response 解析的干净 JSON：若 fetch_body 把
// 已解码净荷当分帧二次解码，会因首字符 '{' 非十六进制而报“分帧非法”并失败。
DEBUG_TEST(lingshu_model_scope, fetch_body_chunked_seam_decodes_once) {
    ChunkedReplayServer server(make_chunked_wire(k_chunked_json_payload, false));
    DEBUG_ASSERT_TRUE(server.start());  // 本地回环服务端起来才继续，避免阻塞挂起

    const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) + "/api/v1/dolphin/models";
    std::string body;
    lingshu::FetchStats stats;
    std::string error;
    const bool ok = lingshu::fetch_body(url, "GET", "", 1024 * 1024, body, stats, error);
    DEBUG_ASSERT_TRUE(ok);  // 前置失败即终止本用例，避免后续解引用空模型数组崩溃
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(stats.chunked);
    DEBUG_EXPECT_EQ(stats.status_code, 200);

    // 断言 1：输出即完整净荷，可被后续 parse_* 直接解析
    std::vector<lingshu::ModelSummary> models;
    long long total = 0;
    DEBUG_EXPECT_TRUE(lingshu::parse_search_response(body, models, total));
    DEBUG_EXPECT_EQ(total, 1LL);
    DEBUG_EXPECT_EQ(models.size(), std::size_t(1));
    DEBUG_EXPECT_EQ(models[0].id, std::string("Qwen/Qwen2.5-0.5B-Instruct"));

    // 断言 2：输出不含分帧头 / 长度行 / trailer 残留（逐字符比对录播净荷）
    DEBUG_EXPECT_EQ(body, std::string(k_chunked_json_payload));
    DEBUG_EXPECT_EQ(stats.written_bytes, static_cast<long long>(std::strlen(k_chunked_json_payload)));
    DEBUG_EXPECT_TRUE(body.find("X-Trailer") == std::string::npos);
    DEBUG_EXPECT_TRUE(body.find("\r\n") == std::string::npos);
}

// 截断的分帧流：终止块缺失，接缝处应报错而非静默产出半截 JSON
DEBUG_TEST(lingshu_model_scope, fetch_body_chunked_seam_truncated_reports_error) {
    ChunkedReplayServer server(make_chunked_wire(k_chunked_json_payload, true));
    DEBUG_ASSERT_TRUE(server.start());

    const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) + "/api/v1/dolphin/models";
    std::string body;
    lingshu::FetchStats stats;
    std::string error;
    const bool ok = lingshu::fetch_body(url, "GET", "", 1024 * 1024, body, stats, error);
    DEBUG_EXPECT_FALSE(ok);  // 错误从 request_once 的 feed_final 一路传播到 fetch_body
    DEBUG_EXPECT_TRUE(body.empty());
    DEBUG_EXPECT_TRUE(!error.empty());
    DEBUG_EXPECT_TRUE(error.find("分帧") != std::string::npos);
}

// ==================== chunked 解码 ====================

// 多块解码 + 大写十六进制 + size 行扩展字段 + 终止块后 trailer 容忍
DEBUG_TEST(lingshu_chunked, decode_multi_chunk_with_extension_and_trailer) {
    const std::string raw = "3\r\nabc\r\nA;ext=1\r\n0123456789\r\n0\r\nX-Trailer: v\r\n\r\n";
    std::string out;
    DEBUG_EXPECT_TRUE(lingshu::dechunk_buffer(raw, out));
    DEBUG_EXPECT_EQ(out, std::string("abc0123456789"));
}

// 单块与空净荷（合法但长度 0，由调用方断言 >0）
DEBUG_TEST(lingshu_chunked, decode_single_chunk) {
    std::string out;
    DEBUG_EXPECT_TRUE(lingshu::dechunk_buffer("5\r\nhello\r\n0\r\n\r\n", out));
    DEBUG_EXPECT_EQ(out, std::string("hello"));
}

// 非法分帧：size 行非十六进制 -> false 且不产出数据
DEBUG_TEST(lingshu_chunked, reject_invalid_size_line) {
    std::string out;
    DEBUG_EXPECT_FALSE(lingshu::dechunk_buffer("xyz\r\nabc\r\n0\r\n\r\n", out));
    DEBUG_EXPECT_TRUE(out.empty());

    std::string out2;
    DEBUG_EXPECT_FALSE(lingshu::dechunk_buffer("3\r\nabcXX", out2));  // 块后缺 CRLF
    DEBUG_EXPECT_TRUE(out2.empty());
}

// 截断：中途 EOF 未见终止块 -> false 且不产出数据（绝不静默交付半包）
DEBUG_TEST(lingshu_chunked, reject_truncated_stream) {
    std::string out;
    DEBUG_EXPECT_FALSE(lingshu::dechunk_buffer("A\r\n0123456789\r\n", out));
    DEBUG_EXPECT_TRUE(out.empty());

    std::string out2;
    DEBUG_EXPECT_FALSE(lingshu::dechunk_buffer("", out2));
    DEBUG_EXPECT_TRUE(out2.empty());
}

// 跨 feed 边界：size 行与块数据被任意切开仍能正确解码（增量状态机）
DEBUG_TEST(lingshu_chunked, decode_across_feed_boundaries) {
    const std::string raw = "0A\r\n0123456789\r\n5\r\nhello\r\n0\r\n\r\n";
    lingshu::ChunkedDecoder decoder;
    std::string out;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        DEBUG_EXPECT_TRUE(decoder.feed(&raw[i], 1, out));
    }
    DEBUG_EXPECT_TRUE(decoder.feed_final());
    DEBUG_EXPECT_EQ(out, std::string("0123456789hello"));
}

// 流式文件解码：净荷一致；截断输入 -> false 且不留输出文件（删残断言）
DEBUG_TEST(lingshu_chunked, dechunk_file_ok_and_truncated) {
    const fs::path dir = make_test_dir("lingshu_chunked_file_test");

    // 正常：多块净荷落盘一致
    const fs::path raw = dir / "raw.bin";
    const fs::path out = dir / "decoded.bin";
    const std::string framed = "6\r\nabcdef\r\n4\r\nghij\r\n0\r\n\r\n";
    write_bytes(raw, framed);
    long long decoded = 0;
    DEBUG_EXPECT_TRUE(lingshu::dechunk_file(raw, out, decoded));
    DEBUG_EXPECT_EQ(decoded, 10LL);
    bool ok = false;
    DEBUG_EXPECT_EQ(read_all(out, ok), std::string("abcdefghij"));
    DEBUG_EXPECT_TRUE(ok);

    // 截断：块声明 10 字节只到 4 字节 -> false，且输出文件已删除
    const fs::path raw2 = dir / "raw2.bin";
    const fs::path out2 = dir / "decoded2.bin";
    write_bytes(raw2, "A\r\n0123\r\n0\r\n\r\n");
    long long decoded2 = 0;
    DEBUG_EXPECT_FALSE(lingshu::dechunk_file(raw2, out2, decoded2));
    DEBUG_EXPECT_EQ(decoded2, 0LL);
    DEBUG_EXPECT_TRUE(!fs::exists(out2));

    // 输入不存在 -> false
    long long decoded3 = 0;
    DEBUG_EXPECT_FALSE(lingshu::dechunk_file(dir / "missing.bin", dir / "out3.bin", decoded3));
}

// ==================== SHA-256 ====================

// FIPS 已知向量：空串 / abc / 较长句子
DEBUG_TEST(lingshu_sha256, known_vectors) {
    bool ok = false;
    const std::string empty = lingshu::sha256_hex_data("", 0, ok);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(empty, std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

    const std::string abc = lingshu::sha256_hex_data("abc", 3, ok);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(abc, std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));

    const char* fox = "The quick brown fox jumps over the lazy dog";
    const std::string fox_hash = lingshu::sha256_hex_data(fox, 43, ok);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(fox_hash,
                    std::string("d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592"));
}

// 文件哈希（跨块流式读取口径）与比对口径（大小写不敏感、空期望跳过）
DEBUG_TEST(lingshu_sha256, file_hash_and_matches) {
    const fs::path dir = make_test_dir("lingshu_sha256_test");
    const fs::path file = dir / "abc.txt";
    write_bytes(file, "abc");
    bool ok = false;
    DEBUG_EXPECT_EQ(lingshu::sha256_hex_file(file, ok),
                    std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    DEBUG_EXPECT_TRUE(ok);

    // 长内容（跨 64 字节块边界 + carry 缝隙）
    const fs::path big = dir / "big.bin";
    std::string data;
    for (int i = 0; i < 1000; ++i) {
        data.push_back(static_cast<char>('a' + (i % 26)));
    }
    write_bytes(big, data);
    const std::string mem_hash = lingshu::sha256_hex_data(data.data(), data.size(), ok);
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(lingshu::sha256_hex_file(big, ok), mem_hash);

    DEBUG_EXPECT_TRUE(lingshu::sha256_matches("ABC", "abc"));
    DEBUG_EXPECT_FALSE(lingshu::sha256_matches("abd", "abc"));
    DEBUG_EXPECT_TRUE(lingshu::sha256_matches("whatever", ""));  // 空期望 = 跳过
}

// ==================== 魔搭响应解析（录制样例，不依赖网络） ====================

DEBUG_TEST(lingshu_model_scope, parse_search_response_fixture) {
    std::vector<lingshu::ModelSummary> models;
    long long total = 0;
    DEBUG_EXPECT_TRUE(lingshu::parse_search_response(k_search_fixture, models, total));
    DEBUG_EXPECT_EQ(total, 709LL);
    DEBUG_EXPECT_EQ(models.size(), std::size_t(2));
    DEBUG_EXPECT_EQ(models[0].id, std::string("Qwen/Qwen2.5-0.5B-Instruct"));
    DEBUG_EXPECT_EQ(models[0].downloads, 15418679LL);
    DEBUG_EXPECT_EQ(models[0].license, std::string("apache-2.0"));
    DEBUG_EXPECT_EQ(models[1].name, std::string("Qwen2.5-0.5B"));

    // 非 200 / 非对象 / 截断 JSON 一律判失败
    std::vector<lingshu::ModelSummary> none;
    DEBUG_EXPECT_FALSE(lingshu::parse_search_response("{\"Code\":500}", none, total));
    DEBUG_EXPECT_FALSE(lingshu::parse_search_response("{truncated", none, total));
    DEBUG_EXPECT_FALSE(lingshu::parse_search_response("[]", none, total));
}

DEBUG_TEST(lingshu_model_scope, parse_files_response_fixture) {
    std::vector<lingshu::RepoFile> files;
    std::vector<std::string> dirs;
    DEBUG_EXPECT_TRUE(lingshu::parse_files_response(k_files_fixture, files, dirs));
    DEBUG_EXPECT_EQ(files.size(), std::size_t(3));  // tree 条目不入文件表
    DEBUG_EXPECT_EQ(dirs.size(), std::size_t(1));
    DEBUG_EXPECT_EQ(dirs[0], std::string("configs"));
    DEBUG_EXPECT_EQ(files[0].path, std::string(".gitattributes"));
    DEBUG_EXPECT_EQ(files[0].size, 1519LL);
    DEBUG_EXPECT_EQ(files[2].path, std::string("config.json"));
    DEBUG_EXPECT_EQ(files[2].sha256,
                    std::string("18e18afcaccafade98daf13a54092927904649e1dd4eba8299ab717d5d94ff45"));

    std::vector<lingshu::RepoFile> none;
    std::vector<std::string> no_dirs;
    DEBUG_EXPECT_FALSE(lingshu::parse_files_response("{\"Code\":404}", none, no_dirs));
    DEBUG_EXPECT_FALSE(lingshu::parse_files_response("", none, no_dirs));
}

DEBUG_TEST(lingshu_model_scope, parse_detail_response_fixture) {
    lingshu::RemoteDetail detail;
    DEBUG_EXPECT_TRUE(lingshu::parse_detail_response(k_detail_fixture, detail));
    DEBUG_EXPECT_EQ(detail.id, std::string("Qwen/Qwen2.5-0.5B-Instruct"));
    DEBUG_EXPECT_EQ(detail.chinese_name, std::string("千问2.5-0.5B-Instruct"));
    DEBUG_EXPECT_EQ(detail.license, std::string("apache-2.0"));
    DEBUG_EXPECT_EQ(detail.downloads, 15418679LL);
    DEBUG_EXPECT_EQ(detail.storage_size, 999604128LL);

    lingshu::RemoteDetail none;
    DEBUG_EXPECT_FALSE(lingshu::parse_detail_response("{\"Code\":500}", none));
    DEBUG_EXPECT_FALSE(lingshu::parse_detail_response("{\"Code\":200}", none));  // 缺 Data
}

// ==================== 路径与 URL 口径 ====================

// 安装目录名（T9 两层口径）：发布者/模型 复合名保持两层；裸名直接用原名；
// 非法（空 / 点目录 / 多层名段）返回空
DEBUG_TEST(lingshu_model_scope, model_dir_name_rules) {
    DEBUG_EXPECT_EQ(lingshu::ModelScopeClient::model_dir_name("Qwen/Qwen2.5-0.5B-Instruct"),
                    std::string("Qwen/Qwen2.5-0.5B-Instruct"));
    DEBUG_EXPECT_EQ(lingshu::ModelScopeClient::model_dir_name("bare-model"),
                    std::string("bare-model"));
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name("..").empty());
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name(".").empty());
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name("org/..").empty());
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name("../name").empty());
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name("org/").empty());
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name("/name").empty());
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name("org/a/b").empty());
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::model_dir_name("").empty());
}

// install 路径解析（T9 两层落盘口径）：models 根目录（config 相对路径已按 exe 目录
// 解析为绝对）下拼 发布者/模型 两层目录，与 LM Studio 结构同构
DEBUG_TEST(lingshu_model_scope, resolve_install_dir) {
    std::string out_dir;
    std::string error;
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::resolve_install_dir(
        "E:/models", "Qwen/Qwen2.5-0.5B-Instruct", out_dir, error));
    DEBUG_EXPECT_EQ(out_dir, std::string("E:/models/Qwen/Qwen2.5-0.5B-Instruct"));

    out_dir.clear();
    DEBUG_EXPECT_FALSE(lingshu::ModelScopeClient::resolve_install_dir("", "Qwen/m", out_dir, error));
    DEBUG_EXPECT_TRUE(!error.empty());

    out_dir.clear();
    error.clear();
    DEBUG_EXPECT_FALSE(
        lingshu::ModelScopeClient::resolve_install_dir("E:/models", "..", out_dir, error));
    DEBUG_EXPECT_TRUE(!error.empty());
}

// 安装清单过滤（质量轮挂账项修复）：.gguf 全要 + 根级 1MB 内元数据也要；
// 深层无关文件与超大根级文件跳过，skipped 清单齐全
DEBUG_TEST(lingshu_model_scope, filter_install_files_gguf_and_root_metadata) {
    std::vector<lingshu::RepoFile> files;
    // 根级元数据（应保留）
    lingshu::RepoFile config;
    config.path = "config.json";
    config.size = 700;
    files.push_back(config);
    lingshu::RepoFile readme;
    readme.path = "README.md";
    readme.size = 4096;
    files.push_back(readme);
    lingshu::RepoFile license;
    license.path = "LICENSE";
    license.size = 11357;
    files.push_back(license);
    // .gguf 多量化变体（全保留，大小写不敏感后缀）
    for (const char* name : {"model-Q4_K_M.gguf", "model-Q8_0.GGUF", "model.gguf"}) {
        lingshu::RepoFile g;
        g.path = name;
        g.size = 1000000;
        files.push_back(g);
    }
    // 变体子目录里的深层 gguf（保留：口径只看后缀不看层级）
    lingshu::RepoFile deep_gguf;
    deep_gguf.path = "variants/sub/model-f16.gguf";
    deep_gguf.size = 500;
    files.push_back(deep_gguf);
    // 应跳过：深层重复 LICENSE / 无关 md / 杂项 / 超阈值根级文件
    lingshu::RepoFile deep_license;
    deep_license.path = "variants/sub/LICENSE";
    deep_license.size = 11357;
    files.push_back(deep_license);
    lingshu::RepoFile deep_md;
    deep_md.path = "docs/notes.md";
    deep_md.size = 100;
    files.push_back(deep_md);
    lingshu::RepoFile junk;
    junk.path = "assets/logo.png";
    junk.size = 20480;
    files.push_back(junk);
    lingshu::RepoFile huge_root;
    huge_root.path = "big-blob.bin";
    huge_root.size = 2LL * 1024 * 1024;  // 超过 1MB 阈值
    files.push_back(huge_root);

    std::vector<std::string> skipped;
    const std::vector<lingshu::RepoFile> kept = lingshu::filter_install_files(files, skipped);

    // 保留：3 个根级元数据 + 4 个 gguf（3 变体 + 1 深层）
    DEBUG_EXPECT_EQ(kept.size(), std::size_t(7));
    std::size_t gguf_count = 0;
    for (const lingshu::RepoFile& f : kept) {
        if (f.path.find("gguf") != std::string::npos || f.path.find("GGUF") != std::string::npos) {
            ++gguf_count;
        }
    }
    DEBUG_EXPECT_EQ(gguf_count, std::size_t(4));

    // 跳过：深层 LICENSE + docs/notes.md + assets/logo.png + 超阈值根级 big-blob.bin
    DEBUG_EXPECT_EQ(skipped.size(), std::size_t(4));
    DEBUG_EXPECT_TRUE(std::find(skipped.begin(), skipped.end(),
                                std::string("variants/sub/LICENSE")) != skipped.end());
    DEBUG_EXPECT_TRUE(std::find(skipped.begin(), skipped.end(),
                                std::string("docs/notes.md")) != skipped.end());
    DEBUG_EXPECT_TRUE(std::find(skipped.begin(), skipped.end(),
                                std::string("assets/logo.png")) != skipped.end());
    DEBUG_EXPECT_TRUE(std::find(skipped.begin(), skipped.end(),
                                std::string("big-blob.bin")) != skipped.end());
}

// 安装清单过滤边界：空清单、全 gguf（无跳过）、根级恰好 1MB 保留
DEBUG_TEST(lingshu_model_scope, filter_install_files_edges) {
    // 空清单：空输出
    std::vector<std::string> skipped;
    DEBUG_EXPECT_TRUE(lingshu::filter_install_files({}, skipped).empty());
    DEBUG_EXPECT_TRUE(skipped.empty());

    // 全 gguf：无跳过
    std::vector<lingshu::RepoFile> all_gguf;
    lingshu::RepoFile g;
    g.path = "m.gguf";
    g.size = 10;
    all_gguf.push_back(g);
    const std::vector<lingshu::RepoFile> kept = lingshu::filter_install_files(all_gguf, skipped);
    DEBUG_EXPECT_EQ(kept.size(), std::size_t(1));
    DEBUG_EXPECT_TRUE(skipped.empty());

    // 根级恰好 1MB：保留（阈值边界 <=）
    std::vector<lingshu::RepoFile> boundary;
    lingshu::RepoFile b;
    b.path = "tokenizer.json";
    b.size = 1024 * 1024;
    boundary.push_back(b);
    std::vector<std::string> skipped2;
    DEBUG_EXPECT_EQ(lingshu::filter_install_files(boundary, skipped2).size(), std::size_t(1));
    DEBUG_EXPECT_TRUE(skipped2.empty());
}

// 下载 URL 拼接与百分号编码（保留斜杠，空格编码）
DEBUG_TEST(lingshu_model_scope, download_url_and_encoding) {
    DEBUG_EXPECT_EQ(lingshu::ModelScopeClient::download_file_url(
                        "Qwen/Qwen2.5-0.5B-Instruct", "config.json"),
                    std::string("https://modelscope.cn/models/Qwen/Qwen2.5-0.5B-Instruct/"
                                "resolve/master/config.json"));
    DEBUG_EXPECT_EQ(lingshu::ModelScopeClient::encode_path_segment("a b/c+d"),
                    std::string("a%20b/c%2Bd"));
    DEBUG_EXPECT_FALSE(lingshu::ModelScopeClient::is_full_repo_id("Qwen"));
    DEBUG_EXPECT_TRUE(lingshu::ModelScopeClient::is_full_repo_id("Qwen/Qwen2.5"));
}

// ==================== 下载进度回调（T4：与 llama 同构的 download 字段） ====================

// 重定向多跳：bytes_received 跨跳累加，bytes_total 取最后一跳，redirects 透传
// 本地回环录播 302 -> 200，全程不访问外网
DEBUG_TEST(lingshu_model_scope, download_progress_redirect_accumulates_bytes) {
    const fs::path dir = make_test_dir("lingshu_progress_redirect_test");
    MultiResponseReplayServer server({
        "HTTP/1.1 302 Found\r\nLocation: /cdn/model.gguf\r\nContent-Length: 0\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123456789"});
    DEBUG_ASSERT_TRUE(server.start());

    const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) +
                            "/resolve/master/model.gguf";
    std::vector<std::pair<long long, long long>> snapshots;
    int last_redirects = -1;
    lingshu::FetchStats stats;
    std::string error;
    const bool ok = lingshu::ModelScopeClient::download_to_file(
        url, dir / "model.gguf", "", stats, error,
        [&](long long received, long long total, int redirects) {
            snapshots.emplace_back(received, total);
            last_redirects = redirects;
        });
    DEBUG_ASSERT_TRUE(ok);  // 前置失败即终止，避免断言空回调数组
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_EQ(stats.redirects, 1);
    DEBUG_EXPECT_EQ(stats.written_bytes, 10LL);
    DEBUG_EXPECT_EQ(stats.content_length, 10LL);
    DEBUG_EXPECT_FALSE(snapshots.empty());
    DEBUG_EXPECT_EQ(last_redirects, 1);
    for (const auto& item : snapshots) {
        DEBUG_EXPECT_EQ(item.second, 10LL);  // total 取最后一跳
    }
    DEBUG_EXPECT_EQ(snapshots.back().first, 10LL);
    bool read_ok = false;
    DEBUG_EXPECT_EQ(read_all(dir / "model.gguf", read_ok), std::string("0123456789"));
    DEBUG_EXPECT_TRUE(read_ok);
}

// chunked：前置回调 total=-1 且报原始分帧字节；dechunk 后置回调报净荷字节
DEBUG_TEST(lingshu_model_scope, download_progress_chunked_unknown_total_and_dechunk_post) {
    const fs::path dir = make_test_dir("lingshu_progress_chunked_test");
    MultiResponseReplayServer server({make_chunked_wire("abcdefghij", false)});
    DEBUG_ASSERT_TRUE(server.start());

    const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) +
                            "/resolve/master/chunk.bin";
    std::vector<long long> received;
    std::vector<long long> totals;
    int last_redirects = -1;
    lingshu::FetchStats stats;
    std::string error;
    const bool ok = lingshu::download_to_file(
        url, dir / "chunk.bin", "", stats, error,
        [&](long long bytes, long long total, int redirects) {
            received.push_back(bytes);
            totals.push_back(total);
            last_redirects = redirects;
        });
    DEBUG_ASSERT_TRUE(ok);
    DEBUG_EXPECT_TRUE(stats.chunked);
    DEBUG_EXPECT_EQ(stats.written_bytes, 10LL);
    DEBUG_EXPECT_FALSE(received.empty());
    DEBUG_EXPECT_EQ(last_redirects, 0);
    for (long long total : totals) {
        DEBUG_EXPECT_EQ(total, -1LL);  // chunked 总量未知
    }
    DEBUG_EXPECT_EQ(received.back(), 10LL);  // dechunk 后置与落盘净荷一致
    DEBUG_EXPECT_TRUE(*std::max_element(received.begin(), received.end()) > 10LL);
    bool read_ok = false;
    DEBUG_EXPECT_EQ(read_all(dir / "chunk.bin", read_ok), std::string("abcdefghij"));
    DEBUG_EXPECT_TRUE(read_ok);
}

// 无 Content-Length 非 chunked：读到 EOF，total=-1 且末次回调等于落盘字节
DEBUG_TEST(lingshu_model_scope, download_progress_missing_content_length) {
    const fs::path dir = make_test_dir("lingshu_progress_eof_test");
    MultiResponseReplayServer server({
        "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nhello-world"});
    DEBUG_ASSERT_TRUE(server.start());

    const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) +
                            "/resolve/master/eof.bin";
    std::vector<long long> received;
    std::vector<long long> totals;
    lingshu::FetchStats stats;
    std::string error;
    const bool ok = lingshu::download_to_file(
        url, dir / "eof.bin", "", stats, error,
        [&](long long bytes, long long total, int) {
            received.push_back(bytes);
            totals.push_back(total);
        });
    DEBUG_ASSERT_TRUE(ok);
    DEBUG_EXPECT_FALSE(stats.has_content_length);
    DEBUG_EXPECT_EQ(stats.written_bytes, 11LL);
    DEBUG_EXPECT_FALSE(received.empty());
    for (long long total : totals) {
        DEBUG_EXPECT_EQ(total, -1LL);
    }
    DEBUG_EXPECT_EQ(received.back(), 11LL);
    bool read_ok = false;
    DEBUG_EXPECT_EQ(read_all(dir / "eof.bin", read_ok), std::string("hello-world"));
    DEBUG_EXPECT_TRUE(read_ok);
}

// 多文件汇总与容错：按 RepoFile.size 汇总 bytes_total、files_done/files_total、
// current_file、percent 钳制、缺 size 与 resolve 阶段全部 -1
DEBUG_TEST(lingshu_model_scope, model_download_progress_aggregate) {
    std::vector<lingshu::RepoFile> files;
    lingshu::RepoFile config;
    config.path = "config.json";
    config.size = 100;
    files.push_back(config);
    lingshu::RepoFile gguf;
    gguf.path = "model.gguf";
    gguf.size = 900;
    files.push_back(gguf);
    lingshu::RepoFile unknown;
    unknown.path = "README.md";
    unknown.size = 0;
    files.push_back(unknown);

    const auto resolving = lingshu::make_model_download_progress(
        "Org/Model", "resolve", {}, -1, 0, "", -1, 0, false);
    DEBUG_EXPECT_EQ(resolving.phase, std::string("resolve"));
    DEBUG_EXPECT_EQ(resolving.source, std::string("Org/Model"));
    DEBUG_EXPECT_EQ(resolving.files_total, -1LL);
    DEBUG_EXPECT_EQ(resolving.files_done, -1LL);
    DEBUG_EXPECT_EQ(resolving.bytes_received, -1LL);
    DEBUG_EXPECT_EQ(resolving.bytes_total, -1LL);
    DEBUG_EXPECT_EQ(resolving.percent, -1LL);
    DEBUG_EXPECT_EQ(resolving.redirects, 0LL);
    DEBUG_EXPECT_FALSE(resolving.hash_verified);

    const auto first = lingshu::make_model_download_progress(
        "Org/Model", "fetch", files, 0, 0, "config.json", 50, 1, false);
    DEBUG_EXPECT_EQ(first.files_total, 3LL);
    DEBUG_EXPECT_EQ(first.files_done, 0LL);
    DEBUG_EXPECT_EQ(first.bytes_total, 1000LL);
    DEBUG_EXPECT_EQ(first.bytes_received, 50LL);
    DEBUG_EXPECT_EQ(first.percent, 5LL);
    DEBUG_EXPECT_EQ(first.current_file, std::string("config.json"));
    DEBUG_EXPECT_EQ(first.redirects, 1LL);
    DEBUG_EXPECT_FALSE(first.hash_verified);

    const auto second = lingshu::make_model_download_progress(
        "Org/Model", "fetch", files, 1, 100, "model.gguf", 900, 2, false);
    DEBUG_EXPECT_EQ(second.files_done, 1LL);
    DEBUG_EXPECT_EQ(second.bytes_received, 1000LL);
    DEBUG_EXPECT_EQ(second.percent, 100LL);
    DEBUG_EXPECT_EQ(second.current_file, std::string("model.gguf"));

    // 越界容错：字节数超出清单不溢出，百分比钳在 100
    const auto overshoot = lingshu::make_model_download_progress(
        "Org/Model", "fetch", files, 1, 100, "model.gguf", 5000000000LL, 2, false);
    DEBUG_EXPECT_EQ(overshoot.bytes_received, 5000000100LL);
    DEBUG_EXPECT_EQ(overshoot.percent, 100LL);

    const auto verified = lingshu::make_model_download_progress(
        "Org/Model", "verify", files, 3, 1000, "", 0, 2, true);
    DEBUG_EXPECT_EQ(verified.phase, std::string("verify"));
    DEBUG_EXPECT_EQ(verified.files_done, 3LL);
    DEBUG_EXPECT_EQ(verified.bytes_received, 1000LL);
    DEBUG_EXPECT_EQ(verified.percent, 100LL);
    DEBUG_EXPECT_EQ(verified.redirects, 2LL);
    DEBUG_EXPECT_TRUE(verified.hash_verified);

    // 清单缺 size：总量未知 -1、百分比 -1，已收字节照常上报
    std::vector<lingshu::RepoFile> unknown_files;
    unknown_files.push_back(unknown);
    const auto partial = lingshu::make_model_download_progress(
        "Org/Model", "fetch", unknown_files, 0, 0, "README.md", 42, 0, false);
    DEBUG_EXPECT_EQ(partial.bytes_total, -1LL);
    DEBUG_EXPECT_EQ(partial.percent, -1LL);
    DEBUG_EXPECT_EQ(partial.bytes_received, 42LL);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
