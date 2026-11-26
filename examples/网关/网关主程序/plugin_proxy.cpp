/**
 * @file plugin_proxy.cpp
 * @brief T5 接管反代实现：http_client 透传 + 路径重写（C9）
 *
 * 为什么用 http_client 而不是 socket 级手写转发（C9 裁定）：
 *   库的 network::api::http_client::send(network::http::request) 允许**逐字段**构造请求
 *   —— 方法（七种全覆盖）、headers（std::map 任意自定义头）、body（text/binary 双通道），
 *   响应侧 http_parser::parse_response 还原 status/reason/headers/body，
 *   完全满足「方法/头/体 → 状态/头/体」全透传，故**无需**降级为 socket 最小转发
 *   （方案风险节允许的降级路径未启用）。
 *
 * 已知库限制（挂账，不改库）：
 *   1) 响应体按 Content-Length 读取，回调若只发 chunked 无 Content-Length，
 *      http_client 只读首个 4096 字节缓冲 —— 网关自行 de-chunk，且当分帧不完整
 *      （即已被截断）时**返回 502**，绝不回写半包（静默数据损坏）；
 *   2) 库 send_response 恒按 body 重算 Content-Length 并覆盖 Connection/Server，
 *      故回调的这两个头不会原样回写（协议正确性优先）。
 *
 * 安全裁定（对 C9「请求头透传」的实现排除项，待用户确认）：
 *   网关自身凭证头 Authorization / Cookie / Proxy-Authorization **不转发**给插件回调，
 *   否则等于把 admin token 交给第三方插件（插件可反调 /admin 全权管理）。其余头仍原样透传。
 */

#include "plugin_proxy.hpp"

#include <exception>
#include <string>
#include <utility>

#include "auth_util.hpp"                 // json_escape / request_path_only
#include "message/print.hpp"             // 运行期日志（非退出路径，C2 安全）
#include "network/api/http_client.hpp"
#include "network/core/http_exception.hpp"
#include "network/core/url_parser.hpp"

namespace gateway {
namespace {

/// 统一 JSON 错误响应（与 T4 的 error_response 同形）
network::http::response proxy_error(int status, const std::string& code,
                                    const std::string& message) {
    network::http::response resp;
    resp.status_code = status;
    resp.reason_phrase = network::http::default_reason_phrase(status);
    resp.headers["Content-Type"] = "application/json; charset=utf-8";
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = "{\"ok\":false,\"error\":\"" + json_escape(code) + "\",\"message\":\"" +
                json_escape(message) + "\"}";
    return resp;
}

/// 逐跳头（RFC 7230 §6.1）：不得转发给回调，也不得从回调回写
bool is_hop_by_hop(const std::string& name) {
    static const char* k_hop[] = {"connection", "keep-alive", "proxy-authenticate",
                                  "proxy-authorization", "te", "trailer",
                                  "transfer-encoding", "upgrade"};
    const std::string lower = ascii_lower(name);
    for (const char* hop : k_hop) {
        if (lower == hop) {
            return true;
        }
    }
    // Host 由 http_client 按回调地址重建；Content-Length 由 set_body 重算
    return lower == "host" || lower == "content-length";
}

/**
 * @brief 网关自身的鉴权凭证头（黑名单，不转发给插件回调）
 *
 * **对 C9「请求头透传」的实现裁定（待用户确认）**：
 *   C9 字面要求请求头原样透传，但网关的 Authorization / Cookie / Proxy-Authorization
 *   是**网关自己的**凭证（`Bearer sk-…` 是 admin token，`gw_session=…` 是会话 Cookie）。
 *   原样转发等于把 admin token 交给第三方插件进程：插件拿到后能反过来调 /admin 全权
 *   管理网关，且插件一旦记录请求日志或崩溃转储，网关凭证即外泄。
 *   故实现上「透传」**排除**这几个网关凭证头，其余头仍原样逐字节转发以守 C9；
 *   插件若需鉴权，用 manifest 的 `auth` 字段语义，不由透传提供。
 *
 * 实测依据：修复前回调收到 `authorization: Bearer sk-EboP1/…`（完整明文 admin token）
 * 与 `cookie: gw_session=…`。
 */
bool is_gateway_credential_header(const std::string& name) {
    const std::string lower = ascii_lower(name);
    return lower == "authorization" || lower == "cookie" || lower == "proxy-authorization";
}

/**
 * @brief 分块传输解码（best-effort）
 *
 * ⚠ 为什么网关必须自己解（实测踩中）：
 *   库 http_client::execute 只按 **Content-Length** 读响应体（content_length()<=0 时不继续
 *   读），**不处理 Transfer-Encoding: chunked**。回调若是 Node/nginx 这类默认分块的服务，
 *   http_client 返回的 resp.body 里带着 `112\r\n<json>\r\n0\r\n\r\n` 这层分帧字节。
 *   若原样回写，客户端拿到的 body 被分帧污染（实测 Content-Length 286 vs 真实 274）。
 *   故这里在回写前把 chunked 分帧剥掉。
 *
 * 限制（挂账，不改库）：http_client 对无 Content-Length 的响应只读首个 4096 字节缓冲，
 * 大响应可能已被截断 —— 解码在截断处停止并返回 false，**调用方据此回写 502**
 * （见 proxy_to_plugin 的 is_chunked_response 分支），绝不回写半包。
 *
 * @return true = 成功解出完整分帧；false = 分帧不完整或非法（调用方不得回写已解部分）
 */
bool dechunk_body(const std::string& in, std::string& out) {
    out.clear();
    std::size_t pos = 0;
    while (pos < in.size()) {
        const std::size_t eol = in.find("\r\n", pos);
        if (eol == std::string::npos) {
            return false;   // 截断：无大小行
        }
        // 大小行可能是 "1a" 或 "1a;ext=1"
        std::string size_text = in.substr(pos, eol - pos);
        const std::size_t semi = size_text.find(';');
        if (semi != std::string::npos) {
            size_text.erase(semi);
        }
        // 去空白
        std::size_t b = size_text.find_first_not_of(" \t");
        std::size_t e = size_text.find_last_not_of(" \t");
        if (b == std::string::npos) {
            return false;
        }
        size_text = size_text.substr(b, e - b + 1);
        if (size_text.empty() || size_text.size() > 16) {
            return false;
        }
        std::size_t chunk_size = 0;
        for (const char ch : size_text) {
            int nib = -1;
            if (ch >= '0' && ch <= '9') nib = ch - '0';
            else if (ch >= 'a' && ch <= 'f') nib = ch - 'a' + 10;
            else if (ch >= 'A' && ch <= 'F') nib = ch - 'A' + 10;
            if (nib < 0) {
                return false;   // 非十六进制 → 不是分帧
            }
            chunk_size = (chunk_size << 4) | static_cast<std::size_t>(nib);
        }
        pos = eol + 2;
        if (chunk_size == 0) {
            return true;   // 终止块
        }
        if (pos + chunk_size > in.size()) {
            // 截断：把能拿到的部分解出来（不伪造缺失数据）
            out.append(in, pos, in.size() - pos);
            return false;
        }
        out.append(in, pos, chunk_size);
        pos += chunk_size;
        if (pos + 2 <= in.size() && in.compare(pos, 2, "\r\n") == 0) {
            pos += 2;
        } else if (pos < in.size()) {
            return false;   // 缺 CRLF → 不是分帧
        }
    }
    return false;
}

/// 回调响应是否声明了分块传输
bool is_chunked_response(const network::http::response& resp) {
    const std::string te = find_header(resp.headers, "Transfer-Encoding");
    return ascii_lower(te).find("chunked") != std::string::npos;
}

/// 拼接目标 URL：剥离接管前缀后接到回调 URL 之后（C9 路径重写）
std::string build_target_url(const plugin_manifest& plugin, const std::string& raw_url) {
    // raw_url 为原始请求行目标（可能含 query）
    std::string path = raw_url;
    std::string query;
    const std::size_t qmark = path.find('?');
    if (qmark != std::string::npos) {
        query = path.substr(qmark);   // 含 '?'
        path.erase(qmark);
    }

    // 剥离接管前缀（plugin.takeover 已规范化：以 '/' 开头且以 '/' 结尾）
    std::string rest;
    if (!plugin.takeover.empty() && path.compare(0, plugin.takeover.size(), plugin.takeover) == 0) {
        rest = path.substr(plugin.takeover.size());
    } else {
        rest = path;   // 理论不可达（调用方已按前缀命中）
    }

    // 回调 URL 作为基址（去掉尾部 '/'，避免出现 //）
    std::string base = plugin.callback;
    while (!base.empty() && base.back() == '/') {
        base.pop_back();
    }
    std::string target = base;
    if (!rest.empty()) {
        target += "/" + rest;
    } else if (!query.empty()) {
        target += "/";
    }
    target += query;
    return target;
}

} // namespace

network::http::response proxy_missing_callback(const plugin_manifest& plugin) {
    return proxy_error(502, "plugin_callback_missing",
                       "插件 " + plugin.name + " 接管了前缀 " + plugin.takeover +
                           " 但未配置 callback，无法转发");
}

network::http::response proxy_to_plugin(const plugin_manifest& plugin,
                                        const network::http::request& req) {
    if (plugin.callback.empty()) {
        return proxy_missing_callback(plugin);
    }

    const std::string target = build_target_url(plugin, req.url_);

    try {
        // ---- 客户端配置：连接/读超时收紧，不跟随重定向（3xx 应原样回写给客户端）----
        network::api::http_client_config cfg;
        cfg.connect_timeout_ms = 3000;
        cfg.read_timeout_ms = 15000;
        cfg.write_timeout_ms = 10000;
        cfg.follow_redirects = false;
        cfg.max_redirects = 0;
        cfg.keep_alive = false;   // 一次性连接：避免复用被回调关闭的死连接
        cfg.connection_pool_size = 2;
        cfg.user_agent = "Gateway/1.0 (plugin-proxy)";

        // 连接目标取自回调 URL 的 scheme/host/port（http_client 构造时解析 base_url）
        network::http::url parsed;
        if (!parsed.parse(plugin.callback)) {
            return proxy_error(502, "plugin_callback_invalid",
                               "插件 " + plugin.name + " 的 callback 无法解析：" + plugin.callback);
        }
        cfg.base_url = std::string(parsed.is_https() ? "https://" : "http://") + parsed.host +
                       ":" + std::to_string(parsed.port != 0 ? parsed.port
                                                             : (parsed.is_https() ? 443 : 80));

        network::api::http_client client(cfg);

        // ---- 逐字段透传请求（方法/头/体）----
        network::http::request upstream;
        upstream.method_ = req.method_;   // 任意方法原样
        upstream.set_url(target);         // 已重写的目标（http_client 只取其 path+query）
        for (const auto& kv : req.headers) {
            // 逐跳头不转发；网关自身凭证头（Authorization/Cookie/Proxy-Authorization）
            // 一律剥离，其余头原样透传（C9 实现裁定见 is_gateway_credential_header）
            if (!is_hop_by_hop(kv.first) && !is_gateway_credential_header(kv.first)) {
                upstream.headers[kv.first] = kv.second;
            }
        }
        if (!upstream.headers.count("User-Agent")) {
            upstream.headers["User-Agent"] = cfg.user_agent;
        }
        if (!req.body.empty()) {
            // 用 set_body 以便库写入正确的 Content-Length；Content-Type 沿用客户端原值
            const std::string ctype = find_header(req.headers, "Content-Type");
            upstream.set_body(req.body, ctype.empty() ? std::string("application/octet-stream")
                                                      : ctype);
        }

        network::http::response resp = client.send(upstream);

        if (resp.status_code == 0) {
            LOG_WARN("插件反代: {} → {} 未得到有效响应（status=0）", plugin.name, target);
            return proxy_error(502, "plugin_bad_response",
                               "插件 " + plugin.name + " 的回调未返回有效 HTTP 响应");
        }

        // ---- 回写状态码/响应头/响应体（剥离逐跳头；Content-Length 由库重算）----
        network::http::response out;
        out.status_code = resp.status_code;
        out.reason_phrase = resp.reason_phrase;
        for (const auto& kv : resp.headers) {
            if (!is_hop_by_hop(kv.first)) {
                out.headers[kv.first] = kv.second;
            }
        }
        std::string body = resp.body.empty() && !resp.body_binary.empty()
                               ? std::string(resp.body_binary.begin(), resp.body_binary.end())
                               : resp.body;
        // 分块传输：库不 de-chunk（见 dechunk_body 注释），网关回写前剥掉分帧
        if (is_chunked_response(resp)) {
            std::string decoded;
            if (dechunk_body(body, decoded)) {
                body = std::move(decoded);
            } else {
                // ⚠ 解码不完整 = 库只读了首个 4096 字节缓冲，响应已被截断。
                //   此时回写「已解出的部分」会让客户端拿到 200 + 合法 Content-Length 的
                //   半包（实测 9022B → 3928B），调用方**无法察觉**数据缺失，属静默数据
                //   损坏。故改为显式 502：宁可明确失败，也不交付错误的完整语义。
                LOG_WARN("插件反代: {} 的 chunked 响应不完整（库只读首个缓冲，已截断）："
                         "仅解出 {} 字节，改为回写 502 而非半包", plugin.name, decoded.size());
                return proxy_error(502, "plugin_chunked_incomplete",
                                   "插件 " + plugin.name + " 的 chunked 响应不完整（已截断，仅解出 " +
                                       std::to_string(decoded.size()) +
                                       " 字节），拒绝回写半包以免静默损坏");
            }
        }
        out.body = std::move(body);
        // 网关侧统一标记（排障用，不影响回调头）
        out.headers["X-Gateway-Proxy"] = plugin.name;
        return out;
    } catch (const network::http::http_connect_timeout& e) {
        LOG_WARN("插件反代: {} → {} 连接超时：{}", plugin.name, target, e.what());
        return proxy_error(504, "plugin_connect_timeout",
                           "连接插件回调超时：" + target + "（" + e.what() + "）");
    } catch (const network::http::http_read_timeout& e) {
        LOG_WARN("插件反代: {} → {} 读取超时：{}", plugin.name, target, e.what());
        return proxy_error(504, "plugin_read_timeout",
                           "读取插件回调超时：" + target + "（" + e.what() + "）");
    } catch (const network::http::http_exception& e) {
        // 连接失败/池关闭/协议错误 —— 明确 502，绝不崩溃
        LOG_WARN("插件反代: {} → {} 失败：{}", plugin.name, target, e.what());
        return proxy_error(502, "plugin_unreachable",
                           "插件回调不可达：" + target + "（" + e.what() + "）");
    } catch (const std::exception& e) {
        LOG_WARN("插件反代: {} → {} 异常：{}", plugin.name, target, e.what());
        return proxy_error(502, "plugin_proxy_error",
                           "插件反代异常：" + std::string(e.what()));
    } catch (...) {
        return proxy_error(502, "plugin_proxy_error", "插件反代异常（未知）");
    }
}

} // namespace gateway
