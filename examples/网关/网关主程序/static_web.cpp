/**
 * @file static_web.cpp
 * @brief T3 静态托管实现：MIME 表、URL 解码与路径安全、文件服务、错误页、启动期检查
 *
 * 路径安全（硬性）：先百分号解码再判定 —— 拦截 `..` 段、`%2e%2e` 变体、反斜杠
 * （`..%5c`/`%5c`）、绝对盘符与 NTFS ADS（`:`）、UNC（`//`）、空字节；
 * 之后再用 weakly_canonical 强制结果落在 web_root 之下（防符号链接/junction 逃逸）。
 * 判定不通过一律 403，全程不打开文件、不落盘。
 * C12：本 TU 不涉及 JSON 解析（无 json_parser.h / json_value.h）。
 */

#include "static_web.hpp"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <system_error>

#include "file/file.hpp"        // read_bytes（宽字符路径 I/O，中文路径字节原样）
#include "message/print.hpp"    // LOG_WARN（|WAR|，运行期日志区；退出路径禁用 —— C2）
#include "path_text.hpp"        // path ↔ UTF-8 唯一转换入口（T3 静态托管修复）

namespace fs = std::filesystem;

namespace gateway {
namespace {

// ==================== MIME ====================

struct mime_entry {
    const char* ext;
    const char* type;
};

/// 扩展名 → Content-Type（T3 质量门：html/css/js/json + 常见静态资源全覆盖）
constexpr mime_entry k_mime_table[] = {
    {".html", "text/html; charset=utf-8"},
    {".htm",  "text/html; charset=utf-8"},
    {".css",  "text/css; charset=utf-8"},
    {".js",   "text/javascript; charset=utf-8"},
    {".mjs",  "text/javascript; charset=utf-8"},
    {".json", "application/json; charset=utf-8"},
    {".map",  "application/json; charset=utf-8"},
    {".txt",  "text/plain; charset=utf-8"},
    {".xml",  "application/xml; charset=utf-8"},
    {".png",  "image/png"},
    {".jpg",  "image/jpeg"},
    {".jpeg", "image/jpeg"},
    {".gif",  "image/gif"},
    {".svg",  "image/svg+xml; charset=utf-8"},
    {".ico",  "image/x-icon"},
    {".woff", "font/woff"},
    {".woff2","font/woff2"},
    {".ttf",  "font/ttf"},
    {".wasm", "application/wasm"},
};

/// 按扩展名取 MIME；未知扩展 → application/octet-stream
std::string mime_for(const std::string& rel_path) {
    const std::size_t dot = rel_path.find_last_of('.');
    if (dot == std::string::npos) {
        return network::http::mime::application_octet_stream;
    }
    std::string ext = rel_path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const mime_entry& entry : k_mime_table) {
        if (ext == entry.ext) {
            return entry.type;
        }
    }
    return network::http::mime::application_octet_stream;
}

// ==================== 路径安全 ====================

/// 百分号解码；非法 % 序列（% 后不足两位或非十六进制）→ false（调用方回 400）
bool percent_decode(const std::string& in, std::string& out) {
    out.clear();
    out.reserve(in.size());
    auto hex = [](char h) -> int {
        if (h >= '0' && h <= '9') return h - '0';
        if (h >= 'a' && h <= 'f') return h - 'a' + 10;
        if (h >= 'A' && h <= 'F') return h - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '%') {
            out.push_back(in[i]);
            continue;
        }
        if (i + 2 >= in.size()) {
            return false;
        }
        const int hi = hex(in[i + 1]);
        const int lo = hex(in[i + 2]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
    }
    return true;
}

/// 判定 child 是否严格位于 root 之下（Windows 大小写不敏感；分隔符按平台）
bool is_under(const fs::path& child, const fs::path& root) {
#ifdef _WIN32
    std::wstring c = child.wstring();
    std::wstring r = root.wstring();
    auto lower = [](wchar_t ch) { return static_cast<wchar_t>(::towlower(ch)); };
    std::transform(c.begin(), c.end(), c.begin(), lower);
    std::transform(r.begin(), r.end(), r.begin(), lower);
    const wchar_t sep = fs::path::preferred_separator;
#else
    // 非 Windows：路径即 UTF-8 字节，统一走 path_text.hpp 的 UTF-8 通道，
    // 不在静态层出现裸 .string()（硬约束：一切 path ↔ 串经 to_utf8 / path_from_utf8）。
    std::string c = to_utf8(child);
    std::string r = to_utf8(root);
    const char sep = fs::path::preferred_separator;
#endif
    if (c.size() < r.size()) {
        return false;
    }
    if (c.compare(0, r.size(), r) != 0) {
        return false;
    }
    if (c.size() == r.size()) {
        return true;  // root 自身（rel 非空时不会走到这里）
    }
    return c[r.size()] == sep;
}

/// HTML 转义（错误页回显请求路径时防注入）
std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;";  break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

/// 短 HTML 错误页（403/404/405 统一模板；detail 须为已转义文本）
network::http::response error_page(int status, const std::string& title,
                                   const std::string& detail) {
    network::http::response resp;
    resp.status_code = status;
    resp.reason_phrase = network::http::default_reason_phrase(status);
    resp.headers["Content-Type"] = "text/html; charset=utf-8";
    resp.headers["Cache-Control"] = "no-cache";
    resp.body = "<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n"
                "<meta charset=\"UTF-8\">\n<title>" + title + "</title>\n"
                "</head>\n<body>\n<main>\n<h1>" + title + "</h1>\n<p>" + detail +
                "</p>\n</main>\n</body>\n</html>\n";
    return resp;
}

/// 取请求 path 部分（剥离 query 与 fragment，保持未解码原样）
std::string request_path(const network::http::request& req) {
    std::string raw = req.url_;
    const std::size_t cut = raw.find_first_of("?#");
    if (cut != std::string::npos) {
        raw.erase(cut);
    }
    return raw;
}

/**
 * @brief 解码 + 路径安全判定 + 分段归一化（静态服务与兜底 404 共用，单一真源）
 *
 * 静态路由只注册了 /、/index.html 与 /views/ /partials/ /css/ /js/ /plugins/ 前缀，
 * 因此 `/../x`、`/%2e%2e/x`、`/C:/...`、`//host/share` 这类**穿越/非法**请求会落到
 * 兜底 404 处理器而非静态处理器。若兜底处不做同样判定，穿越尝试就会得到 404 而不是
 * 约定的 403 —— 故两处必须共用本函数（P2 质量门：6 变体全 403）。
 *
 * @param req 原始请求
 * @param rel 输出：归一化后的相对路径（仅含 '/' 分隔的普通段，未解码为 path）
 * @param err 输出：非空即应直接返回该错误响应（400/403）
 * @return true 合法（rel 有效）；false 非法（err 已填）
 */
bool sanitize_request_path(const network::http::request& req, std::string& rel,
                           network::http::response& err) {
    const std::string raw = request_path(req);
    std::string decoded;
    if (!percent_decode(raw, decoded)) {
        err = error_page(400, "400 请求无效", "URL 百分号编码非法。");
        return false;
    }
    if (decoded.empty() || decoded[0] != '/') {
        err = error_page(403, "403 禁止访问", "请求路径不合法。");
        return false;
    }
    if (decoded.find('\0') != std::string::npos) {
        err = error_page(403, "403 禁止访问", "请求路径含非法字符。");
        return false;
    }
    if (decoded.find('\\') != std::string::npos) {
        // 反斜杠绕过：Windows 下等价于分隔符（如 /..%5c..%5cwindows）
        err = error_page(403, "403 禁止访问", "请求路径含非法字符。");
        return false;
    }
    if (decoded.find(':') != std::string::npos) {
        // 绝对盘符（/C:/...）与 NTFS 数据流（file:stream）
        err = error_page(403, "403 禁止访问", "请求路径含盘符或非法字符。");
        return false;
    }
    if (decoded.size() >= 2 && decoded[1] == '/') {
        err = error_page(403, "403 禁止访问", "请求路径不合法。");  // UNC //server/share
        return false;
    }

    // 分段归一化：拒绝 ".." 段（含 %2e%2e 解码产物），跳过空段与 "." 段
    rel.clear();
    for (std::size_t i = 0; i < decoded.size();) {
        std::size_t j = decoded.find('/', i);
        if (j == std::string::npos) {
            j = decoded.size();
        }
        const std::string seg = decoded.substr(i, j - i);
        if (seg == "..") {
            err = error_page(403, "403 禁止访问", "请求路径含目录穿越段。");
            return false;
        }
        if (!seg.empty() && seg != ".") {
            if (!rel.empty()) {
                rel += '/';
            }
            rel += seg;
        }
        i = j + 1;
    }
    return true;
}

} // namespace

// ==================== 启动期检查（C7） ====================

void check_web_root(const std::string& web_root) {
    // 路径构造/检查全包 try（C7 语义：只告警不中断）；回显走 to_utf8（宽→UTF-8 恒可完成）。
    // web_root 是 UTF-8（配置层约定），必须经 path_from_utf8 构造，不能用 fs::path(str)
    // ——后者按本地 ACP 解释窄字节，会把 UTF-8 中文路径转坏（T3 缺陷 A 根因）。
    try {
        std::error_code ec;
        const fs::path root = path_from_utf8(web_root);

        if (root.empty() || !fs::is_directory(root, ec) || ec) {
            LOG_WARN("网页: web_root 目录缺失（{}），网页不可用，服务其余功能正常（C7，进程照常启动）",
                     web_root);
            return;
        }
        ec.clear();
        if (!fs::is_regular_file(root / "index.html", ec) || ec) {
            LOG_WARN("网页: 主 html 缺失（{}），网页不可用，服务其余功能正常（C7，进程照常启动）",
                     to_utf8(root / "index.html"));
        }
        ec.clear();
        if (!fs::is_directory(root / "views", ec) || ec) {
            LOG_WARN("网页: views 片段目录缺失（{}），壳视图降级可用（C7，进程照常启动）",
                     to_utf8(root / "views"));
        }
    } catch (const std::exception& e) {
        // 任何文件系统/代码页异常都降级为告警：进程必须照常启动（C7）
        LOG_WARN("网页: 网页根检查异常（{}），网页不可用，服务其余功能正常（C7，进程照常启动）",
                 e.what());
    } catch (...) {
        LOG_WARN("网页: 网页根检查异常（未知），网页不可用，服务其余功能正常（C7，进程照常启动）");
    }
}

// ==================== 静态文件服务 ====================

network::http::response serve_static(const std::string& web_root,
                                     const network::http::request& req) {
    // ---- 1) 方法闸：本库 server.get 注册的 method::get 在 find_handler 中是
    //         「任意方法」通配，静态资源只应答 GET/HEAD，其余 405 ----
    if (req.method_ != network::http::method::get &&
        req.method_ != network::http::method::head) {
        network::http::response resp =
            error_page(405, "405 方法不允许", "静态资源仅支持 GET / HEAD。");
        resp.headers["Allow"] = "GET, HEAD";
        return resp;
    }

    // ---- 2) 解码 + 3) 路径安全（硬性，单一真源 sanitize_request_path）----
    // 先剥 query/fragment，再百分号解码（%2e%2e/%5c 在此还原为字面量），随后判定：
    // 空路径、反斜杠、盘符/ADS、UNC、空字节、.. 段 —— 命中即 400/403，不打开任何文件。
    std::string rel;
    network::http::response denied;
    if (!sanitize_request_path(req, rel, denied)) {
        return denied;
    }

    // "/" → index.html（唯一壳）；/index.html 同文件
    const bool is_index = rel.empty() || rel == "index.html";
    if (rel.empty()) {
        rel = "index.html";
    }

    // ---- 4) 归一化并强制落在 web_root 之下（防符号链接/junction 逃逸，第二道防线）----
    // ⚠ 路径一律走 u8 通道：web_root 与 URL 解码后的 rel 都是 UTF-8 字节，
    //   `fs::path(std::string)` 会按本地 ACP 二次转码（中文路径/中文资源名全坏，
    //   且 ACP 解释出的路径不存在 → weakly_canonical 前后不一致 → 误判越界 403）。
    //   整段包 try：坏路径不得把异常抛进库的请求线程（逃逸即 terminate → 0xC0000409）。
    try {
        const fs::path root = path_from_utf8(web_root);
        if (root.empty()) {
            return error_page(403, "403 禁止访问", "网页根配置不可用。");
        }
        std::error_code ec;
        fs::path root_canon = fs::weakly_canonical(root, ec);
        if (ec) {
            ec.clear();
            root_canon = fs::absolute(root, ec);
            if (ec) {
                root_canon = root.lexically_normal();
            }
        }
        const fs::path file = root / path_from_utf8(rel);  // rel 仅含 '/' 分隔的普通段
        ec.clear();
        fs::path file_canon = fs::weakly_canonical(file, ec);
        if (ec) {
            file_canon = file.lexically_normal();
        }
        if (!is_under(file_canon, root_canon)) {
            return error_page(403, "403 禁止访问", "路径超出网页根目录。");
        }

        // ---- 5) 仅服务普通文件（目录不列目录）----
        ec.clear();
        const bool is_file = fs::is_regular_file(file_canon, ec) && !ec;
        if (!is_file) {
            if (is_index) {
                return error_page(404, "404 主页缺失",
                                  "主 html 缺失（web/index.html），网页不可用，服务其余功能正常。");
            }
            return error_page(404, "404 未找到",
                              "资源不存在：" + html_escape(rel));
        }

        // ---- 6) 读文件（fs::path 宽字符 I/O：中文路径下字节与磁盘一致）----
        // HEAD 与 GET 返回同一响应体：库 send_response 按 body 计算 Content-Length 且
        // 不剥离响应体，故 HEAD 头信息（含正确 Content-Length）正确可用。
        const auto data = file::read_bytes(file_canon);
        if (!data) {
            if (is_index) {
                return error_page(404, "404 主页缺失",
                                  "主 html 缺失（web/index.html），网页不可用，服务其余功能正常。");
            }
            return error_page(404, "404 未找到", "资源读取失败：" + html_escape(rel));
        }

        network::http::response resp;
        resp.status_code = 200;
        resp.reason_phrase = "OK";
        resp.headers["Content-Type"] = mime_for(rel);
        resp.headers["Cache-Control"] = "no-cache";
        const auto& bytes = data.value();
        resp.body.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return resp;
    } catch (const std::exception& e) {
        // 路径/IO 异常不得逃逸到库的请求线程（逃逸即 terminate → 0xC0000409）
        return error_page(500, "500 服务器内部错误",
                          std::string("静态资源处理异常：") + html_escape(e.what()));
    } catch (...) {
        return error_page(500, "500 服务器内部错误", "静态资源处理异常（未知）。");
    }
}

// ==================== 兜底 404 ====================

network::http::response static_not_found(const network::http::request& req) {
    // 穿越/非法变体先按与静态服务相同的硬性判定 → 403（P2 质量门：6 变体全 403）；
    // 只有合法的未命中路径才是 404。
    std::string rel;
    network::http::response denied;
    if (!sanitize_request_path(req, rel, denied)) {
        return denied;
    }
    return error_page(404, "404 未找到",
                      "路径未命中网关静态托管范围（/、/views/、/partials/、/css/、"
                      "/js/、/plugins/）或资源不存在：" + html_escape(request_path(req)));
}

} // namespace gateway
