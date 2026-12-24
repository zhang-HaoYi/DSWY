/**
 * @file readme_cache.cpp
 * @brief 搜索详情 README 双级缓存实现（路径推导、文本读写、llama 分支判定）
 */

#include "commands/readme_cache.h"

#include "commands/search_cache.h"
#include "config/model_config.h"
#include "config/path_text.h"
#include "file/file.hpp"
#include "file/path.hpp"

#include <cstdint>

namespace lingshu {
namespace {

/// 共享的文本写入（目录创建 + 原子写）：readme_write_file 与错误归一
bool write_text_impl(const std::filesystem::path& path, const std::string& content,
                     std::string& error) {
    error.clear();
    try {
        const std::filesystem::path dir = path.parent_path();
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec)) {
            const auto made = file::mkdir(dir, true);
            if (!made.ok() && made.error() != file::mkdir_error::path_exists) {
                error = made.error_string();
                return false;
            }
        }
        file::write_options opts;
        opts.atomic = true;
        const auto wrote = file::write_bytes(
            path, std::span<const uint8_t>(
                      reinterpret_cast<const uint8_t*>(content.data()), content.size()),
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

} // namespace

bool readme_supported(const std::string& model_name) {
    // 字面量 llama 走 GitHub releases 分支：不提供 readme，数据服务设置页版本信息
    return !model_name.empty() && model_name != "llama";
}

std::filesystem::path readme_cache_root(const std::filesystem::path& temp_root) {
    return temp_root / "lingshu" / "readme";
}

std::filesystem::path readme_cache_file(const std::string& model_name,
                                        const std::filesystem::path& temp_root) {
    // 键规则复用 search_cache_key：斜杠与保留字符归一，空与点点段归下划线；
    // 键是 UTF-8 文本，经 path_from_utf8 进路径（与 search_cache 同纪律）
    return readme_cache_root(temp_root) /
           path_from_utf8(search_cache_key(model_name) + ".md");
}

std::filesystem::path readme_persistent_file(const std::filesystem::path& exe_dir,
                                             const std::string& model_name) {
    return model_readme_file(exe_dir, model_name);
}

bool readme_read_file(const std::filesystem::path& path, std::string& out) {
    out.clear();
    try {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) return false;
        const auto bytes = file::read_bytes(path);
        if (!bytes.ok()) return false;
        if (bytes.value().empty()) return false;  // 空文件按 miss 处理
        out.assign(reinterpret_cast<const char*>(bytes.value().data()),
                   bytes.value().size());
        return true;
    } catch (const std::exception&) {
        out.clear();
        return false;
    }
}

bool readme_write_file(const std::filesystem::path& path, const std::string& content,
                       std::string& error) {
    if (path.empty()) {
        error = "readme 路径为空";
        return false;
    }
    return write_text_impl(path, content, error);
}

} // namespace lingshu
