/**
 * @file chunked_decode.h
 * @brief 灵枢侧独立 chunked 分帧解码器（方案 0.4 第二层，网关 plugin_proxy.cpp dechunk_body 先例的移植）
 *
 * 背景约束 C13：库 http_client 不处理 Transfer-Encoding: chunked，且对无
 * Content-Length 的响应只保留首个接收缓冲内的数据（网关实测 9022B 分块响应只解出
 * 3927B）。库缺陷本体不修，灵枢在应用层规避：
 *   - ChunkedDecoder：增量状态机，边收边解，支持 size 行扩展字段、大小写十六进制；
 *     终止块（size 0）到达即视为完整（其后 trailer 按网关先例忽略）。
 *   - dechunk_buffer：完整缓冲一次性解码；分帧不完整或非法时失败且不产出任何数据
 *     （绝不静默交付半包）。
 *   - dechunk_file：流式文件到文件解码，供下载层把库 download 落盘的原始分帧
 *     流（读到 EOF，含分帧字节）还原为净荷；失败时删除输出文件。
 *
 * 本头为 inline，无库依赖，可独立单测。
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>

namespace lingshu {

/**
 * @brief 增量 chunked 解码状态机
 *
 * 用法：反复 feed 到达的字节流；feed 返回 false 即分帧非法（此后状态不再推进）；
 * 数据收尾（EOF）时调用 feed_final，只有已见终止块才算完整。
 */
class ChunkedDecoder {
public:
    /// 喂入一段原始分帧字节；解码出的净荷追加到 out
    bool feed(const char* data, std::size_t len, std::string& out) {
        if (failed_ || done_) {
            return !failed_;
        }
        buffer_.append(data, len);
        for (;;) {
            if (phase_ == Phase::size_line) {
                const std::size_t eol = buffer_.find("\r\n");
                if (eol == std::string::npos) {
                    return true;  // size 行未收全，继续等
                }
                std::size_t chunk_size = 0;
                if (!parse_chunk_size(buffer_.data(), eol, chunk_size)) {
                    failed_ = true;
                    return false;
                }
                buffer_.erase(0, eol + 2);
                if (chunk_size == 0) {
                    done_ = true;  // 终止块已见；其后 trailer 忽略
                    return true;
                }
                chunk_remaining_ = chunk_size;
                phase_ = Phase::data;
                continue;
            }
            if (phase_ == Phase::data) {
                if (buffer_.size() < chunk_remaining_) {
                    out.append(buffer_);
                    chunk_remaining_ -= buffer_.size();
                    buffer_.clear();
                    return true;  // 数据未收全，继续等
                }
                out.append(buffer_, 0, chunk_remaining_);
                buffer_.erase(0, chunk_remaining_);
                chunk_remaining_ = 0;
                phase_ = Phase::data_crlf;
                continue;
            }
            // Phase::data_crlf：块数据后的 CRLF
            if (buffer_.size() < 2) {
                return true;  // 继续等
            }
            if (buffer_[0] != '\r' || buffer_[1] != '\n') {
                failed_ = true;
                return false;
            }
            buffer_.erase(0, 2);
            phase_ = Phase::size_line;
        }
    }

    /// 数据流收尾（EOF）：只有已见终止块才算分帧完整
    bool feed_final() const { return done_ && !failed_; }

    bool finished() const { return done_; }
    bool failed() const { return failed_; }

private:
    /// 解析 size 行文本（可为 size 或 size;extension，容忍空白；非法返回 false）
    static bool parse_chunk_size(const char* line, std::size_t len, std::size_t& out_size) {
        std::size_t begin = 0;
        std::size_t end = len;
        const auto is_space = [](char c) {
            return c == ' ' || c == '\t';
        };
        while (begin < end && is_space(line[begin])) {
            ++begin;
        }
        while (end > begin && is_space(line[end - 1])) {
            --end;
        }
        // 去掉扩展字段（分号之后）
        for (std::size_t i = begin; i < end; ++i) {
            if (line[i] == ';') {
                end = i;
                break;
            }
        }
        while (end > begin && is_space(line[end - 1])) {
            --end;
        }
        if (begin == end || end - begin > 16) {
            return false;
        }
        std::size_t value = 0;
        for (std::size_t i = begin; i < end; ++i) {
            const char ch = line[i];
            int nib = -1;
            if (ch >= '0' && ch <= '9') {
                nib = ch - '0';
            } else if (ch >= 'a' && ch <= 'f') {
                nib = ch - 'a' + 10;
            } else if (ch >= 'A' && ch <= 'F') {
                nib = ch - 'A' + 10;
            }
            if (nib < 0) {
                return false;  // 非十六进制，不是合法分帧
            }
            value = (value << 4) | static_cast<std::size_t>(nib);
        }
        out_size = value;
        return true;
    }

    enum class Phase {
        size_line,  // 正在等一个块的 size 行
        data,       // 正在等块数据（还差 chunk_remaining_ 字节）
        data_crlf,  // 块数据后等 CRLF
    };

    Phase phase_ = Phase::size_line;
    std::size_t chunk_remaining_ = 0;
    bool done_ = false;
    bool failed_ = false;
    std::string buffer_;  // 尚未消费的原始字节
};

/// 完整缓冲一次性解码；分帧不完整或非法时返回 false 且 out 保证为空
inline bool dechunk_buffer(const std::string& in, std::string& out) {
    out.clear();
    ChunkedDecoder decoder;
    if (!decoder.feed(in.data(), in.size(), out) || !decoder.feed_final()) {
        out.clear();
        return false;
    }
    return true;
}

/**
 * @brief 流式 chunked 文件解码：把原始分帧流文件还原为净荷文件
 * @param decoded_bytes 成功时写入解码出的净荷字节数
 * @return true 解码完整（见终止块且净荷非空）；失败时不遗留输出文件
 */
inline bool dechunk_file(const std::filesystem::path& in_path,
                         const std::filesystem::path& out_path,
                         long long& decoded_bytes) {
    decoded_bytes = 0;
    std::error_code ec;
    std::ifstream in(in_path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    ChunkedDecoder decoder;
    std::string decoded;
    std::string piece;
    bool ok = true;
    char buf[8192];
    for (;;) {
        in.read(buf, static_cast<std::streamsize>(sizeof(buf)));
        const std::size_t got = static_cast<std::size_t>(in.gcount());
        if (got > 0) {
            piece.clear();
            if (!decoder.feed(buf, got, piece)) {
                ok = false;
                break;
            }
            if (!piece.empty()) {
                out.write(piece.data(), static_cast<std::streamsize>(piece.size()));
                if (!out.good()) {
                    ok = false;
                    break;
                }
                decoded_bytes += static_cast<long long>(piece.size());
            }
        }
        if (in.eof()) {
            break;
        }
        if (in.bad()) {
            ok = false;
            break;
        }
        if (got == 0) {
            break;  // 无进展且未到 EOF：防御性退出
        }
    }
    if (ok && !decoder.feed_final()) {
        ok = false;  // EOF 仍未见终止块：分帧被截断
    }
    if (ok && decoded_bytes <= 0) {
        ok = false;  // 完整性断言：解码累计自洽且大于 0（方案 0.4 第三层）
    }
    in.close();
    out.close();
    if (!ok) {
        std::filesystem::remove(out_path, ec);
        decoded_bytes = 0;
        return false;
    }
    return true;
}

} // namespace lingshu
