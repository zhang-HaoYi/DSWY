/**
 * @file http_fetch.cpp
 * @brief 灵枢下载层实现（方案 0.4 三层策略）
 *
 * 库使用口径（不改库）：
 *   - 文件下载首选 http_client::download（对带 Content-Length 的响应内部流式落盘）；
 *     其不跟随重定向，3xx 由本层解析 Location 并重新调用（上限 5 次）。
 *   - chunked / 无 Content-Length 响应：download 会读到 EOF 并把原始分帧字节一并
 *     落盘（download 单次连接、keep_alive=false，服务端发完终止块即关闭，流完整），
 *     本层用 chunked_decode.h 的 dechunk_file 还原净荷后断言。
 *   - API JSON 不走库 get（chunked 超 4096B 会被库静默截断，网关实测挂账），改用
 *     network::http::http_connection 自建请求通道：发请求头与体、收响应头、按
 *     Content-Length / chunked / EOF 三种口径读满，chunked 应用侧解码。
 *   - 本 TU 不含任何 parser/json 头（C10）。
 */

#include "model_scope/http_fetch.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include "network/api/http_client.hpp"
#include "network/core/http_connection.hpp"
#include "network/core/http_parser.hpp"
#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "network/core/url_parser.hpp"

#include "model_scope/chunked_decode.h"
#include "model_scope/sha256.h"

#include "config/path_text.h"

namespace lingshu {
namespace {

/// 大小写不敏感取响应头（库 headers 为精确键 map）
std::string response_header(const network::http::response& resp, const std::string& name) {
    const auto lower_of = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (const auto& kv : resp.headers) {
        if (kv.first.size() != name.size()) {
            continue;
        }
        bool same = true;
        for (std::size_t i = 0; i < name.size(); ++i) {
            if (lower_of(kv.first[i]) != lower_of(name[i])) {
                same = false;
                break;
            }
        }
        if (same) {
            return kv.second;
        }
    }
    return std::string();
}

bool is_chunked_response(const network::http::response& resp) {
    const std::string te = response_header(resp, "Transfer-Encoding");
    return te.find("chunked") != std::string::npos ||
           te.find("Chunked") != std::string::npos;
}

/// 相对 Location 解析为绝对 URL（绝对 URL 原样返回）
std::string resolve_location(const std::string& current_url, const std::string& location) {
    if (location.empty()) {
        return std::string();
    }
    if (location.find("://") != std::string::npos) {
        return location;
    }
    network::http::url parsed;
    if (!parsed.parse(current_url)) {
        return std::string();
    }
    if (!location.empty() && location[0] == '/') {
        return parsed.scheme + "://" + parsed.host_with_port() + location;
    }
    // 相对路径：取当前路径目录
    std::string base_path = parsed.path;
    const std::size_t slash = base_path.rfind('/');
    base_path = (slash == std::string::npos) ? std::string("/") : base_path.substr(0, slash + 1);
    return parsed.scheme + "://" + parsed.host_with_port() + base_path + location;
}

bool is_redirect(int status_code) {
    return status_code == 301 || status_code == 302 || status_code == 303 ||
           status_code == 307 || status_code == 308;
}

constexpr int k_max_redirects = 5;
constexpr uint32_t k_connect_timeout_ms = 15000;
constexpr uint32_t k_read_timeout_ms = 60000;

/// 单次原始请求：连接 -> 发头与体 -> 收响应头与体；不处理重定向（调用方追）
bool request_once(const std::string& url, const std::string& http_method,
                  const std::string& request_body, long long max_body_bytes,
                  network::http::response& out_resp, std::string& error) {
    error.clear();
    network::http::url parsed;
    if (!parsed.parse(url)) {
        error = "URL 无法解析: " + url;
        return false;
    }
    uint16_t port = parsed.port;
    if (port == 0) {
        port = parsed.is_https() ? 443 : 80;
    }
    std::string path = parsed.path.empty() ? "/" : parsed.path;
    if (!parsed.query.empty()) {
        path += "?" + parsed.query;
    }

    network::http::http_connection_config conn_config;
    conn_config.host = parsed.host;
    conn_config.port = port;
    conn_config.use_ssl = parsed.is_https();
    conn_config.connect_timeout_ms = k_connect_timeout_ms;
    conn_config.read_timeout_ms = k_read_timeout_ms;
    conn_config.write_timeout_ms = k_connect_timeout_ms;
    conn_config.keep_alive = false;

    network::http::http_connection conn(conn_config);
    if (!conn.connect()) {
        error = "连接失败: " + parsed.host_with_port();
        return false;
    }

    try {
        network::http::request req;
        req.set_url(url);
        if (http_method == "PUT" || http_method == "put") {
            req.set_method(network::http::method::put);
        } else {
            req.set_method(network::http::method::get);
        }
        if (!request_body.empty()) {
            req.set_body(request_body, "application/json");
        }
        // 显式声明短连接：请求完即由服务端关闭，配合 chunked 终止块即停，杜绝白等
        req.headers["Connection"] = "close";
        const std::string head = req.serialize_head();
        conn.send_body_chunk(reinterpret_cast<const uint8_t*>(head.data()), head.size());
        if (!request_body.empty()) {
            conn.send_body_chunk(reinterpret_cast<const uint8_t*>(request_body.data()),
                                 request_body.size());
        }

        // 收响应头（直到空行）
        std::string raw;
        uint8_t buffer[8192];
        std::size_t got = 0;
        while (raw.find("\r\n\r\n") == std::string::npos) {
            if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                error = "响应头接收中断: " + url;
                conn.close();
                return false;
            }
            raw.append(reinterpret_cast<char*>(buffer), got);
            if (raw.size() > 256 * 1024) {
                error = "响应头异常超大: " + url;
                conn.close();
                return false;
            }
        }

        out_resp = network::http::http_parser::parse_response(raw);
        if (is_chunked_response(out_resp)) {
            // chunked：增量解码，见到终止块即停（魔搭为 keep-alive，读到 EOF 会白等
            // 一个 socket 读超时）。首缓冲里可能已带部分分帧字节，先喂给解码器。
            ChunkedDecoder decoder;
            std::string decoded;
            long long total = static_cast<long long>(out_resp.body.size());
            decoder.feed(out_resp.body.data(), out_resp.body.size(), decoded);
            out_resp.body.clear();
            while (!decoder.finished()) {
                if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                    break;  // 提前 EOF：feed_final 会判失败
                }
                total += static_cast<long long>(got);
                if (total > max_body_bytes) {
                    error = "响应体超出上限（" + std::to_string(max_body_bytes) + " 字节）: " + url;
                    conn.close();
                    return false;
                }
                if (!decoder.feed(reinterpret_cast<char*>(buffer), got, decoded)) {
                    error = "chunked 分帧非法: " + url;
                    conn.close();
                    return false;
                }
            }
            if (!decoder.feed_final() || decoded.empty()) {
                error = decoded.empty() ? "chunked 解码后净荷为空: " + url
                                        : "chunked 分帧被截断（未见终止块）: " + url;
                conn.close();
                return false;
            }
            conn.close();
            out_resp.body = std::move(decoded);
        } else if (out_resp.content_length() <= 0) {
            // 长度未知且非 chunked：读到连接关闭
            long long total = static_cast<long long>(out_resp.body.size());
            while (true) {
                if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                    break;  // EOF：读满
                }
                total += static_cast<long long>(got);
                if (total > max_body_bytes) {
                    error = "响应体超出上限（" + std::to_string(max_body_bytes) + " 字节）: " + url;
                    conn.close();
                    return false;
                }
                out_resp.body.append(reinterpret_cast<char*>(buffer), got);
            }
            conn.close();
        } else {
            // Content-Length 已知：精确读满
            const long long cl = out_resp.content_length();
            long long have = static_cast<long long>(out_resp.body.size());
            while (have < cl) {
                if (!conn.receive_data(buffer, sizeof(buffer), got) || got == 0) {
                    error = "响应体未达 Content-Length（连接提前关闭）: " + url;
                    conn.close();
                    return false;
                }
                const long long take = std::min(static_cast<long long>(got), cl - have);
                out_resp.body.append(reinterpret_cast<char*>(buffer),
                                     static_cast<std::size_t>(take));
                have += take;
                if (have > max_body_bytes) {
                    error = "响应体超出上限（" + std::to_string(max_body_bytes) + " 字节）: " + url;
                    conn.close();
                    return false;
                }
            }
            conn.close();
        }
        return true;
    } catch (const std::exception& e) {
        error = std::string("HTTP 请求异常: ") + e.what();
        conn.close();
        return false;
    } catch (...) {
        error = "HTTP 请求未知异常";
        conn.close();
        return false;
    }
}

} // namespace

bool fetch_body(const std::string& url, const std::string& http_method,
                const std::string& request_body, long long max_body_bytes,
                std::string& out_body, FetchStats& stats, std::string& error) {
    out_body.clear();
    std::string current = url;
    for (int hops = 0; hops <= k_max_redirects; ++hops) {
        network::http::response resp;
        if (!request_once(current, http_method, request_body, max_body_bytes, resp, error)) {
            return false;
        }
        if (is_redirect(resp.status_code)) {
            const std::string location = resp.location().value_or(std::string());
            const std::string next = resolve_location(current, location);
            if (next.empty()) {
                error = "重定向缺少 Location: " + current;
                return false;
            }
            current = next;
            ++stats.redirects;
            continue;
        }
        stats.final_url = current;
        stats.status_code = resp.status_code;
        stats.chunked = is_chunked_response(resp);
        stats.content_length = resp.content_length();
        stats.has_content_length = stats.content_length > 0;
        if (resp.status_code < 200 || resp.status_code >= 300) {
            error = "HTTP " + std::to_string(resp.status_code) + ": " + current;
            return false;
        }
        if (stats.chunked) {
            // request_once 已用 ChunkedDecoder 增量解码完整个响应体（首缓冲残留分帧字节
            // 也一并喂入），resp.body 已是净荷；此处不得再解码，否则把 JSON 当分帧解析。
            if (resp.body.empty()) {
                error = "chunked 解码后净荷为空: " + current;
                return false;
            }
            stats.written_bytes = static_cast<long long>(resp.body.size());
            out_body = std::move(resp.body);
            return true;
        }
        if (!stats.has_content_length && resp.body.empty()) {
            error = "响应体为空: " + current;
            return false;
        }
        stats.written_bytes = static_cast<long long>(resp.body.size());
        out_body = std::move(resp.body);
        return true;
    }
    error = "重定向次数超过上限（" + std::to_string(k_max_redirects) + "）: " + url;
    return false;
}

bool download_to_file(const std::string& url, const std::filesystem::path& save_path,
                      const std::string& expected_sha256_hex, FetchStats& stats,
                      std::string& error, const DownloadBytesFn& on_progress) {
    error.clear();
    namespace fs = std::filesystem;

    // UTF-8 纪律：路径拼接一律走 path_text 通道，不用 u8string 与窄串直接相加
    const fs::path raw_tmp = path_from_utf8(to_utf8(save_path) + ".part");
    const fs::path dec_tmp = path_from_utf8(to_utf8(save_path) + ".dec");
    auto cleanup = [&]() {
        std::error_code ec;
        fs::remove(raw_tmp, ec);
        fs::remove(dec_tmp, ec);
    };

    std::string current = url;
    network::api::http_client_config client_config;
    client_config.connect_timeout_ms = k_connect_timeout_ms;
    client_config.read_timeout_ms = k_read_timeout_ms;
    client_config.follow_redirects = false;  // 库 download 不跟随重定向：本层自追

    // ---- 第 1/2 层：库 download 流式落盘；3xx 应用侧追重定向 ----
    // 进度折算：已完成跳的字节累加进 prior_hops_bytes，单跳内取回调最大值，
    // total 透传库回调（最后一跳的值胜出；chunked / 无 Content-Length 为 -1）。
    long long prior_hops_bytes = 0;
    long long hop_bytes = 0;
    network::http::response last_resp;
    bool got_ok = false;
    for (int hops = 0; hops <= k_max_redirects; ++hops) {
        network::api::http_client client(client_config);
        network::api::download_result result;
        hop_bytes = 0;
        network::api::download_progress_fn on_bytes;
        if (on_progress) {
            on_bytes = [&](size_t received, int64_t total) {
                hop_bytes = std::max(hop_bytes, static_cast<long long>(received));
                on_progress(prior_hops_bytes + hop_bytes, static_cast<long long>(total),
                            stats.redirects);
            };
        }
        try {
            result = client.download(current, to_utf8(raw_tmp), 0, on_bytes);
        } catch (const std::exception& e) {
            error = std::string("下载异常: ") + e.what() + "（" + current + "）";
            cleanup();
            return false;
        } catch (...) {
            error = "下载未知异常（" + current + "）";
            cleanup();
            return false;
        }
        last_resp = result.response;
        if (result.success) {
            got_ok = true;
            break;
        }
        if (is_redirect(result.response.status_code)) {
            const std::string location = result.response.location().value_or(std::string());
            const std::string next = resolve_location(current, location);
            if (next.empty()) {
                error = "重定向缺少 Location: " + current;
                cleanup();
                return false;
            }
            prior_hops_bytes += hop_bytes;
            current = next;
            ++stats.redirects;
            continue;
        }
        error = "HTTP " + std::to_string(result.response.status_code) + "，下载失败: " + current;
        cleanup();
        return false;
    }
    if (!got_ok) {
        error = "重定向次数超过上限（" + std::to_string(k_max_redirects) + "）: " + url;
        cleanup();
        return false;
    }

    stats.final_url = current;
    stats.status_code = last_resp.status_code;
    stats.chunked = is_chunked_response(last_resp);
    stats.content_length = last_resp.content_length();
    stats.has_content_length = stats.content_length > 0;

    // ---- 第 2 层：chunked 应用侧解码（库把分帧字节原样落盘，须还原） ----
    if (stats.chunked) {
        long long decoded = 0;
        if (!dechunk_file(raw_tmp, dec_tmp, decoded)) {
            error = "chunked 分帧不完整或非法（已删除残文件）: " + current;
            cleanup();
            return false;
        }
        stats.written_bytes = decoded;  // 第 3 层断言之一：解码累计自洽且 >0（dechunk_file 内保证）
        if (on_progress) {
            // 前置回调报的是原始分帧字节且 total=-1；解码后就位净荷再报一次，
            // 使最终 bytes_received 与 stats.written_bytes 同口径。
            on_progress(stats.written_bytes, -1, stats.redirects);
        }
        std::error_code ec;
        fs::remove(raw_tmp, ec);
        fs::rename(dec_tmp, save_path, ec);
        if (ec) {
            std::error_code rm_ec;
            fs::remove(save_path, rm_ec);
            ec.clear();
            fs::rename(dec_tmp, save_path, ec);
            if (ec) {
                error = "下载文件就位失败: " + ec.message();
                fs::remove(dec_tmp, rm_ec);
                return false;
            }
        }
    } else if (stats.has_content_length) {
        // ---- 第 3 层断言：落盘字节数 == Content-Length ----
        std::error_code ec;
        const long long size = static_cast<long long>(fs::file_size(raw_tmp, ec));
        if (ec) {
            error = "读取落盘文件大小失败: " + current;
            cleanup();
            return false;
        }
        if (size != stats.content_length) {
            error = "完整性断言失败：落盘 " + std::to_string(size) + " 字节 != Content-Length " +
                    std::to_string(stats.content_length) + "（已删除残文件）: " + current;
            cleanup();
            return false;
        }
        stats.written_bytes = size;
        fs::rename(raw_tmp, save_path, ec);
        if (ec) {
            std::error_code rm_ec;
            fs::remove(save_path, rm_ec);
            ec.clear();
            fs::rename(raw_tmp, save_path, ec);
            if (ec) {
                error = "下载文件就位失败: " + ec.message();
                fs::remove(raw_tmp, rm_ec);
                return false;
            }
        }
    } else {
        // 无 Content-Length 且非 chunked：读到 EOF 落盘，断言净荷非空
        std::error_code ec;
        const long long size = static_cast<long long>(fs::file_size(raw_tmp, ec));
        if (ec || size <= 0) {
            error = "响应体为空（无 Content-Length 且非 chunked）: " + current;
            cleanup();
            return false;
        }
        stats.written_bytes = size;
        fs::rename(raw_tmp, save_path, ec);
        if (ec) {
            std::error_code rm_ec;
            fs::remove(save_path, rm_ec);
            ec.clear();
            fs::rename(raw_tmp, save_path, ec);
            if (ec) {
                error = "下载文件就位失败: " + ec.message();
                fs::remove(raw_tmp, rm_ec);
                return false;
            }
        }
    }

    // ---- 第 3 层：魔搭给哈希字段则加验 ----
    if (!expected_sha256_hex.empty()) {
        bool hash_ok = false;
        const std::string actual = sha256_hex_file(save_path, hash_ok);
        if (!hash_ok) {
            error = "哈希计算失败（文件可打开性异常）: " + to_utf8(save_path);
            std::error_code ec;
            fs::remove(save_path, ec);
            return false;
        }
        if (!sha256_matches(actual, expected_sha256_hex)) {
            error = "哈希不匹配（期望 " + expected_sha256_hex + "，实际 " + actual +
                    "），已删除残文件: " + current;
            std::error_code ec;
            fs::remove(save_path, ec);
            return false;
        }
        stats.hash_verified = true;
    }
    return true;
}

} // namespace lingshu
