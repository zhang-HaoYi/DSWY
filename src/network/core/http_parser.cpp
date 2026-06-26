/**
 * @file http_parser.cpp
 * @brief HTTP 协议解析器实现
 */

#include "network/core/http_parser.hpp"
#include <sstream>
#include <algorithm>

namespace network::http {

http_parse_error::http_parse_error(const std::string& message)
    : std::runtime_error("HTTP parse error: " + message) {}

void http_parser::parse_request_line(const std::string& line,
                                     method& out_method,
                                     std::string& out_url,
                                     version& out_version) {
    std::istringstream iss(line);
    std::string method_str, version_str;
    iss >> method_str >> out_url >> version_str;

    out_method = string_to_method(method_str);

    if (version_str == "HTTP/1.0") {
        out_version = version::http_1_0;
    } else if (version_str == "HTTP/1.1") {
        out_version = version::http_1_1;
    } else if (version_str == "HTTP/2.0") {
        out_version = version::http_2_0;
    } else {
        out_version = version::http_1_1;
    }
}

void http_parser::parse_status_line(const std::string& line,
                                    version& out_version,
                                    int& out_status_code,
                                    std::string& out_reason) {
    std::istringstream iss(line);
    std::string version_str;
    iss >> version_str >> out_status_code;
    std::getline(iss, out_reason);

    // 去除前导空格
    if (!out_reason.empty() && out_reason[0] == ' ') {
        out_reason = out_reason.substr(1);
    }

    if (version_str == "HTTP/1.0") {
        out_version = version::http_1_0;
    } else if (version_str == "HTTP/1.1") {
        out_version = version::http_1_1;
    } else if (version_str == "HTTP/2.0") {
        out_version = version::http_2_0;
    } else {
        out_version = version::http_1_1;
    }
}

headers_type http_parser::parse_headers(const std::string& header_block) {
    headers_type headers;
    std::istringstream iss(header_block);
    std::string line;

    while (std::getline(iss, line)) {
        // 去除 \r
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) continue;

        auto colon = line.find(':');
        if (colon != std::string::npos) {
            std::string key = line.substr(0, colon);
            std::string value = line.substr(colon + 1);
            // 去除 value 前导空格
            auto start = value.find_first_not_of(" \t");
            if (start != std::string::npos) {
                value = value.substr(start);
            }
            // 去除 value 尾部空格
            auto end = value.find_last_not_of(" \t");
            if (end != std::string::npos) {
                value = value.substr(0, end + 1);
            }
            headers[key] = value;
        }
    }
    return headers;
}

request http_parser::parse_request(const std::string& raw) {
    request req;

    // 分离头部和 body
    auto header_end = raw.find("\r\n\r\n");
    std::string header_block;
    std::string body_part;

    if (header_end != std::string::npos) {
        header_block = raw.substr(0, header_end);
        body_part = raw.substr(header_end + 4);
    } else {
        header_block = raw;
    }

    // 解析请求行
    std::istringstream iss(header_block);
    std::string request_line;
    std::getline(iss, request_line);
    if (!request_line.empty() && request_line.back() == '\r') {
        request_line.pop_back();
    }

    parse_request_line(request_line, req.method_, req.url_, req.version_);

    // 解析头部
    std::string remaining_headers;
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        remaining_headers += line + "\n";
    }
    req.headers = parse_headers(remaining_headers);

    // 解析 URL 中的 path 与 query string，填充 query_params
    // 注意：请求行中的 URL 通常是相对路径（如 /echo?msg=test），
    // url::parse 仅支持完整 URL，因此这里手动剥离 query string 后解析参数
    {
        std::string query_str;
        auto qmark = req.url_.find('?');
        if (qmark != std::string::npos) {
            query_str = req.url_.substr(qmark + 1);
            // 去掉 fragment（若有）
            auto hash = query_str.find('#');
            if (hash != std::string::npos) {
                query_str = query_str.substr(0, hash);
            }
        }
        if (!query_str.empty()) {
            // 复用 url::parse_query 的逻辑：按 & 分割，按 = 拆 key/value，URL 解码
            std::istringstream qiss(query_str);
            std::string pair;
            while (std::getline(qiss, pair, '&')) {
                if (pair.empty()) continue;
                auto eq = pair.find('=');
                if (eq != std::string::npos) {
                    req.query_params[url::decode(pair.substr(0, eq))] =
                        url::decode(pair.substr(eq + 1));
                } else {
                    req.query_params[url::decode(pair)] = "";
                }
            }
        }
    }

    // 设置 body：若声明了 Content-Length，则严格按长度截断
    // （避免 pipelining 场景下后续请求数据污染当前 body）
    if (!body_part.empty()) {
        auto cl_it = req.headers.find("Content-Length");
        if (cl_it == req.headers.end()) {
            cl_it = req.headers.find("content-length");
        }
        if (cl_it != req.headers.end()) {
            size_t declared = 0;
            try {
                declared = static_cast<size_t>(std::stoull(cl_it->second));
            } catch (...) {
                declared = body_part.size();
            }
            size_t body_len = std::min(declared, body_part.size());
            req.body.assign(body_part, 0, body_len);
        } else {
            req.body = body_part;
        }
        if (!req.body.empty()) {
            req.body_type_ = body_type::text;
        }
    }

    return req;
}

std::optional<request> http_parser::try_parse_request(const std::string& buffer, size_t& consumed) {
    consumed = 0;

    // 1. 等待完整头部结束标记
    auto header_end = buffer.find("\r\n\r\n");
    if (header_end == std::string::npos) {
        return std::nullopt;
    }

    size_t header_total = header_end + 4;  // 含 \r\n\r\n

    // 2. 先解析头部，取出 Content-Length
    //    （仅解析头部，body 留待 parse_request 统一处理）
    std::string header_block = buffer.substr(0, header_end);
    std::istringstream iss(header_block);
    std::string request_line;
    std::getline(iss, request_line);
    if (!request_line.empty() && request_line.back() == '\r') {
        request_line.pop_back();
    }

    method m = method::get;
    std::string url_str;
    version v = version::http_1_1;
    parse_request_line(request_line, m, url_str, v);

    std::string remaining_headers;
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        remaining_headers += line + "\n";
    }
    auto headers = parse_headers(remaining_headers);

    // 3. 判断 body 是否完整
    size_t body_required = 0;
    auto cl_it = headers.find("Content-Length");
    if (cl_it == headers.end()) {
        cl_it = headers.find("content-length");
    }
    if (cl_it != headers.end()) {
        try {
            body_required = static_cast<size_t>(std::stoull(cl_it->second));
        } catch (...) {
            body_required = 0;
        }
    } else {
        // 不支持 chunked 请求体的流式解析；无 Content-Length 时按无 body 处理
        body_required = 0;
    }

    if (buffer.size() < header_total + body_required) {
        return std::nullopt;  // body 尚未到齐
    }

    // 4. 数据完整，截取当前请求范围交给 parse_request
    std::string one_request = buffer.substr(0, header_total + body_required);
    consumed = one_request.size();
    return parse_request(one_request);
}

response http_parser::parse_response(const std::string& raw) {
    response resp;

    auto header_end = raw.find("\r\n\r\n");
    std::string header_block;
    std::string body_part;

    if (header_end != std::string::npos) {
        header_block = raw.substr(0, header_end);
        body_part = raw.substr(header_end + 4);
    } else {
        header_block = raw;
    }

    // 解析状态行
    std::istringstream iss(header_block);
    std::string status_line;
    std::getline(iss, status_line);
    if (!status_line.empty() && status_line.back() == '\r') {
        status_line.pop_back();
    }

    parse_status_line(status_line, resp.version_, resp.status_code, resp.reason_phrase);

    // 解析头部
    std::string remaining_headers;
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        remaining_headers += line + "\n";
    }
    resp.headers = parse_headers(remaining_headers);

    // 设置 body
    resp.body = body_part;
    resp.body_binary.assign(body_part.begin(), body_part.end());

    return resp;
}

std::string http_parser::read_line(read_fn& reader, std::string& leftover) {
    // 先从 leftover 中查找
    auto pos = leftover.find("\r\n");
    if (pos != std::string::npos) {
        std::string line = leftover.substr(0, pos);
        leftover = leftover.substr(pos + 2);
        return line;
    }

    // 从 socket 继续读取
    char buf[1024];
    while (true) {
        int n = reader(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
        if (n <= 0) {
            std::string line = leftover;
            leftover.clear();
            return line;
        }
        leftover.append(buf, n);
        pos = leftover.find("\r\n");
        if (pos != std::string::npos) {
            std::string line = leftover.substr(0, pos);
            leftover = leftover.substr(pos + 2);
            return line;
        }
    }
}

response http_parser::read_response(read_fn reader, uint32_t timeout_ms) {
    (void)timeout_ms;
    std::string leftover;
    response resp;

    // 读取状态行
    std::string status_line = read_line(reader, leftover);
    if (status_line.empty()) {
        throw http_parse_error("Empty response");
    }
    parse_status_line(status_line, resp.version_, resp.status_code, resp.reason_phrase);

    // 读取头部
    std::string header_block;
    while (true) {
        std::string line = read_line(reader, leftover);
        if (line.empty()) break;
        header_block += line + "\n";
    }
    resp.headers = parse_headers(header_block);

    // 读取 body
    read_body(reader, resp, leftover, timeout_ms);

    return resp;
}

void http_parser::read_body(read_fn& reader, response& resp, const std::string& leftover_in, uint32_t timeout_ms) {
    (void)timeout_ms;
    std::string leftover = leftover_in;

    // 检查 Content-Length
    auto cl_it = resp.headers.find("Content-Length");
    if (cl_it == resp.headers.end()) {
        cl_it = resp.headers.find("content-length");
    }
    if (cl_it != resp.headers.end()) {
        size_t length = std::stoull(cl_it->second);
        resp.body = read_content_length_body(reader, length, leftover);
        resp.body_binary.assign(resp.body.begin(), resp.body.end());
        return;
    }

    // 检查 chunked
    auto te_it = resp.headers.find("Transfer-Encoding");
    if (te_it == resp.headers.end()) {
        te_it = resp.headers.find("transfer-encoding");
    }
    if (te_it != resp.headers.end() && te_it->second.find("chunked") != std::string::npos) {
        resp.body = read_chunked_body(reader, leftover);
        resp.body_binary.assign(resp.body.begin(), resp.body.end());
        return;
    }

    // 无 body（如 HEAD 响应、204、304）
    resp.body = leftover;
    resp.body_binary.assign(leftover.begin(), leftover.end());
}

std::string http_parser::read_content_length_body(read_fn& reader, size_t length, std::string& leftover) {
    std::string body;
    body.reserve(length);

    // 先从 leftover 取
    size_t to_copy = std::min(length, leftover.size());
    body.append(leftover, 0, to_copy);
    leftover = leftover.substr(to_copy);

    // 继续从 socket 读取
    char buf[4096];
    while (body.size() < length) {
        size_t remaining = length - body.size();
        size_t to_read = std::min(remaining, sizeof(buf));
        int n = reader(reinterpret_cast<uint8_t*>(buf), to_read);
        if (n <= 0) break;
        body.append(buf, n);
    }

    return body;
}

std::string http_parser::read_chunked_body(read_fn& reader, std::string& leftover) {
    std::string body;

    while (true) {
        std::string chunk_size_line = read_line(reader, leftover);
        if (chunk_size_line.empty()) break;

        // 解析 chunk 大小（十六进制）
        size_t chunk_size = 0;
        try {
            chunk_size = std::stoul(chunk_size_line, nullptr, 16);
        } catch (...) {
            break;
        }

        if (chunk_size == 0) {
            // 读取最后一个 \r\n
            read_line(reader, leftover);
            break;
        }

        // 读取 chunk 数据
        while (body.size() - (body.size() - body.size()) < chunk_size) { // simplified
            size_t have = leftover.size();
            if (have >= chunk_size) {
                body.append(leftover, 0, chunk_size);
                leftover = leftover.substr(chunk_size);
                break;
            }
            body.append(leftover);
            chunk_size -= have;
            leftover.clear();

            char buf[4096];
            int n = reader(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
            if (n <= 0) break;
            leftover.append(buf, n);
        }

        // 读取 chunk 后的 \r\n
        read_line(reader, leftover);
    }

    return body;
}

}
