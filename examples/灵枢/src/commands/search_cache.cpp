/**
 * @file search_cache.cpp
 * @brief --search 结果缓存的纯逻辑实现（路径生成、命中判定、原子读写、force 剥离）
 */

#include "commands/search_cache.h"

#include "config/path_text.h"
#include "file/file.hpp"
#include "file/path.hpp"
#include "parser/json/json_value.h"

#include <cstdint>
#include <stdexcept>

namespace lingshu {

namespace {

std::filesystem::path to_fs_path(const std::string& utf8) {
    return path_from_utf8(utf8);
}

} // namespace

std::string search_cache_key(const std::string& keyword) {
    std::string key;
    key.reserve(keyword.size());
    for (unsigned char c : keyword) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|') {
            key.push_back('_');
        } else {
            key.push_back(static_cast<char>(c));
        }
    }
    while (!key.empty() && key.back() == ' ') key.pop_back();
    if (key.empty() || key == "." || key == "..") key = "_";
    return key;
}

std::filesystem::path search_cache_root(const std::filesystem::path& temp_root) {
    return temp_root / "lingshu" / "search";
}

std::filesystem::path search_cache_dir(const std::string& keyword,
                                       const std::filesystem::path& temp_root) {
    return search_cache_root(temp_root) / to_fs_path(search_cache_key(keyword));
}

std::filesystem::path search_cache_file_path(const std::string& keyword,
                                             const std::filesystem::path& temp_root) {
    return search_cache_dir(keyword, temp_root) / "result.json";
}

bool search_cache_read(const std::filesystem::path& path, std::string& out_data) {
    out_data.clear();
    try {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) return false;
        auto bytes = file::read_bytes(path);
        if (!bytes.ok()) return false;
        const std::string raw(reinterpret_cast<const char*>(bytes.value().data()),
                              bytes.value().size());
        auto parsed = parser::json::json_value::parse(raw);
        // 校验与取数放 try 内：parse 抛异常一律按 miss 处理
        if (!parsed.is_object()) return false;
        // 缓存内容即 do_search 的 data 本身，回读时还原为规范化 JSON 文本
        out_data = parsed.serialize();
        return true;
    } catch (const std::exception&) {
        // 损坏缓存一律当 miss，绝不让搜索崩溃（约束 C3）
        out_data.clear();
        return false;
    }
}

bool search_cache_write(const std::filesystem::path& path, const std::string& data,
                        std::string& error) {
    error.clear();
    try {
        auto dir = path.parent_path();
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec)) {
            auto made = file::mkdir(dir, true);
            // path_exists 视为成功（并发创建或已存在均可）
            if (!made.ok() &&
                made.error() != file::mkdir_error::path_exists) {
                error = made.error_string();
                return false;
            }
        }
        // 落盘内容与 do_search 返回的 data 同形，回读用 json_value::parse 还原
        auto parsed = parser::json::json_value::parse(data);
        const std::string text = parsed.serialize();
        file::write_options opts;
        opts.atomic = true;
        auto wrote = file::write_bytes(
            path, std::span<const uint8_t>(
                      reinterpret_cast<const uint8_t*>(text.data()), text.size()),
            opts);
        if (!wrote.ok()) {
            error = wrote.error_string();
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool search_cache_strip_force(std::vector<std::string>& args) {
    if (!args.empty() && args.back() == "--force") {
        args.pop_back();
        return true;
    }
    return false;
}

} // namespace lingshu
