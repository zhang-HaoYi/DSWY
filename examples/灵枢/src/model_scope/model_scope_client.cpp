/**
 * @file model_scope_client.cpp
 * @brief 魔搭客户端实现（免鉴权 API + 响应解析）
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * 运行期日志走 MES（请求线程上下文，role_server 已初始化日志管理器）。
 */

#include "model_scope/model_scope_client.h"

#include <algorithm>
#include <chrono>
#include <string>

#include "config/path_text.h"
#include "message/print.hpp"
#include "model_scope/http_fetch.h"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头

namespace lingshu {
namespace {

/// 搜索/清单/详情响应体的安全上限（魔搭搜索单页含大字段，50MB 足够宽）
constexpr long long k_max_json_bytes = 50LL * 1024 * 1024;

/// 文件清单递归上限（防异常结构拖死请求线程）
constexpr std::size_t k_max_files = 4096;
constexpr int k_max_depth = 8;

inline constexpr const char* k_base_url = "https://modelscope.cn";

/// 仓库 id 形态校验：命名空间/名称 两段，两段均非空且不含多余分隔符
bool valid_repo_id(const std::string& repo_id) {
    const std::size_t slash = repo_id.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= repo_id.size()) {
        return false;
    }
    if (repo_id.find('/', slash + 1) != std::string::npos) {
        return false;
    }
    if (repo_id.find('\\') != std::string::npos) {
        return false;
    }
    return true;
}

/// 取对象字段（缺失或类型不符返回空值）
const parser::json::json_value& field_or_null(const parser::json::json_value& obj,
                                              const char* key) {
    static const parser::json::json_value null_value;
    const auto& found = obj[key];
    return found.is_null() ? null_value : found;
}

std::string text_of(const parser::json::json_value& v) {
    return v.is_string() ? v.as_string() : std::string();
}

long long int_of(const parser::json::json_value& v) {
    // JSON 数字以 double 存储，as_number 到 long long 在 2^53 内精确
    return v.is_number() ? static_cast<long long>(v.as_number()) : 0;
}

/// JSON 字符串字面量转义（搜索关键字来自命令行，须防引号/反斜杠破坏请求体）
std::string json_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char c : text) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                out.push_back(c);
                break;
        }
    }
    return out;
}

} // namespace

// ==================== 响应解析纯函数 ====================

bool parse_search_response(const std::string& text, std::vector<ModelSummary>& out,
                           long long& total_count) {
    out.clear();
    total_count = 0;
    parser::json::json_value root;
    try {
        root = parser::json::json_value::parse(text);
    } catch (...) {
        return false;
    }
    if (!root.is_object()) {
        return false;
    }
    const auto& code = field_or_null(root, "Code");
    if (code.is_number() && code.as_int() != 200) {
        return false;
    }
    const auto& model = field_or_null(root["Data"], "Model");
    if (model.is_null() || !model.is_object()) {
        return false;
    }
    const auto& total = field_or_null(model, "TotalCount");
    if (total.is_number()) {
        total_count = static_cast<long long>(total.as_number());
    }
    const auto& models = field_or_null(model, "Models");
    if (models.is_null() || !models.is_array()) {
        return models.is_null();  // 空结果合法；结构缺失不合法
    }
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& item = models[i];
        if (item.is_null() || !item.is_object()) {
            continue;
        }
        ModelSummary summary;
        summary.path = text_of(field_or_null(item, "Path"));
        summary.name = text_of(field_or_null(item, "Name"));
        summary.id = summary.path + "/" + summary.name;
        summary.chinese_name = text_of(field_or_null(item, "ChineseName"));
        summary.downloads = int_of(field_or_null(item, "Downloads"));
        summary.license = text_of(field_or_null(item, "License"));
        // 魔搭搜索响应部分版本带 StorageSize；缺字段或为 0 时回退详情接口补齐
        summary.storage_size = int_of(field_or_null(item, "StorageSize"));
        out.push_back(std::move(summary));
    }
    return true;
}

bool parse_files_response(const std::string& text, std::vector<RepoFile>& out_files,
                          std::vector<std::string>& out_dirs) {
    out_files.clear();
    out_dirs.clear();
    parser::json::json_value root;
    try {
        root = parser::json::json_value::parse(text);
    } catch (...) {
        return false;
    }
    if (!root.is_object()) {
        return false;
    }
    const auto& code = field_or_null(root, "Code");
    if (code.is_number() && code.as_int() != 200) {
        return false;
    }
    const auto& files = field_or_null(root["Data"], "Files");
    if (files.is_null() || !files.is_array()) {
        return false;
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& item = files[i];
        if (item.is_null() || !item.is_object()) {
            continue;
        }
        const std::string type = text_of(field_or_null(item, "Type"));
        const std::string path = text_of(field_or_null(item, "Path"));
        if (path.empty()) {
            continue;
        }
        if (type == "tree") {
            out_dirs.push_back(path);
            continue;
        }
        RepoFile entry;
        entry.path = path;
        entry.size = int_of(field_or_null(item, "Size"));
        entry.sha256 = text_of(field_or_null(item, "Sha256"));
        out_files.push_back(std::move(entry));
    }
    return true;
}

bool parse_detail_response(const std::string& text, RemoteDetail& out) {
    parser::json::json_value root;
    try {
        root = parser::json::json_value::parse(text);
    } catch (...) {
        return false;
    }
    if (!root.is_object()) {
        return false;
    }
    const auto& code = field_or_null(root, "Code");
    if (code.is_number() && code.as_int() != 200) {
        return false;
    }
    const auto& data = root["Data"];
    if (data.is_null() || !data.is_object()) {
        return false;
    }
    const auto& path = text_of(field_or_null(data, "Path"));
    const auto& name = text_of(field_or_null(data, "Name"));
    if (path.empty() || name.empty()) {
        return false;
    }
    out.id = path + "/" + name;
    out.chinese_name = text_of(field_or_null(data, "ChineseName"));
    out.license = text_of(field_or_null(data, "License"));
    out.downloads = int_of(field_or_null(data, "Downloads"));
    out.storage_size = int_of(field_or_null(data, "StorageSize"));
    out.description = text_of(field_or_null(data, "Description"));
    if (out.description.size() > 300) {
        out.description = out.description.substr(0, 300) + "...";  // 简介截断，show 面向人读
    }
    return true;
}

// ==================== ModelScopeClient ====================

ModelScopeClient::ModelScopeClient() : read_timeout_ms_(60000) {}

bool ModelScopeClient::request_json(const std::string& http_method, const std::string& url,
                                    const std::string& body, std::string& response_text,
                                    std::string& error) {
    FetchStats stats;
    return fetch_body(url, http_method, body, k_max_json_bytes, response_text, stats, error);
}

bool ModelScopeClient::search(const std::string& keyword, int page_size,
                              std::vector<ModelSummary>& out, long long& total_count,
                              std::string& error) {
    if (keyword.empty()) {
        error = "搜索关键字为空";
        return false;
    }
    if (page_size < 1 || page_size > 50) {
        page_size = 10;
    }
    // 搜索体（实测样例见 T5 检查点；SingleCriterion 为接口要求的占位空数组）
    const std::string body =
        std::string("{\"PageSize\":") + std::to_string(page_size) +
        ",\"PageNumber\":1,\"SortBy\":\"Default\",\"Target\":\"\",\"SingleCriterion\":[],\"Name\":\"" +
        json_escape(keyword) + "\"}";
    std::string text;
    if (!request_json("PUT", std::string(k_base_url) + "/api/v1/dolphin/models", body, text,
                      error)) {
        return false;
    }
    if (!parse_search_response(text, out, total_count)) {
        error = "搜索响应解析失败（结构非法或接口变更）";
        return false;
    }
    LOG_INFO("魔搭搜索: 关键字={} 命中={} 返回={}", keyword, total_count, out.size());
    return true;
}

bool ModelScopeClient::list_repo_files(const std::string& repo_id, std::vector<RepoFile>& out,
                                       std::string& error) {
    out.clear();
    if (!valid_repo_id(repo_id)) {
        error = "仓库 id 非法（须为 命名空间/名称 两段）: " + repo_id;
        return false;
    }
    // 广度优先递归目录；Root 为空串时列根目录
    std::vector<std::string> pending_dirs;
    pending_dirs.push_back(std::string());
    int depth = 0;
    while (!pending_dirs.empty()) {
        if (depth++ > k_max_depth) {
            error = "目录递归超过深度上限（" + std::to_string(k_max_depth) + "）";
            return false;
        }
        std::vector<std::string> next_dirs;
        for (const std::string& dir : pending_dirs) {
            if (out.size() > k_max_files) {
                error = "文件数超过上限（" + std::to_string(k_max_files) + "）";
                return false;
            }
            const std::string root_param = encode_path_segment(dir);
            const std::string url = std::string(k_base_url) + "/api/v1/models/" +
                                    encode_path_segment(repo_id) +
                                    "/repo/files?Revision=master&Root=" + root_param;
            std::string text;
            if (!request_json("GET", url, std::string(), text, error)) {
                return false;
            }
            std::vector<RepoFile> level_files;
            std::vector<std::string> level_dirs;
            if (!parse_files_response(text, level_files, level_dirs)) {
                error = "文件清单响应解析失败（结构非法或接口变更）: " + repo_id;
                return false;
            }
            for (RepoFile& f : level_files) {
                out.push_back(std::move(f));
            }
            for (std::string& d : level_dirs) {
                next_dirs.push_back(std::move(d));
            }
        }
        pending_dirs = std::move(next_dirs);
    }
    LOG_INFO("魔搭文件清单: {} 共 {} 个文件", repo_id, out.size());
    return true;
}

bool ModelScopeClient::fetch_detail(const std::string& repo_id, RemoteDetail& out,
                                    std::string& error) {
    if (!valid_repo_id(repo_id)) {
        error = "仓库 id 非法（须为 命名空间/名称 两段）: " + repo_id;
        return false;
    }
    const std::string url = std::string(k_base_url) + "/api/v1/models/" +
                            encode_path_segment(repo_id);
    std::string text;
    if (!request_json("GET", url, std::string(), text, error)) {
        return false;
    }
    if (!parse_detail_response(text, out)) {
        error = "详情响应解析失败（结构非法或模型不存在）: " + repo_id;
        return false;
    }
    LOG_INFO("魔搭详情: {} 下载量={} 许可证={}", repo_id, out.downloads, out.license);
    return true;
}

std::string ModelScopeClient::encode_path_segment(const std::string& segment) {
    // 百分号编码：仅保留非保留字符与斜杠（路径段分隔符），其余逐字节 %XX
    static const char k_hex[] = "0123456789ABCDEF";
    const auto is_safe = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_' || c == '.' || c == '~' || c == '/';
    };
    std::string out;
    out.reserve(segment.size() * 2);
    for (const char c : segment) {
        if (is_safe(c)) {
            out.push_back(c);
        } else {
            const auto byte = static_cast<unsigned char>(c);
            out.push_back('%');
            out.push_back(k_hex[byte >> 4]);
            out.push_back(k_hex[byte & 0xF]);
        }
    }
    return out;
}

std::string ModelScopeClient::download_file_url(const std::string& repo_id,
                                                const std::string& file_path) {
    return std::string(k_base_url) + "/models/" + encode_path_segment(repo_id) +
           "/resolve/master/" + encode_path_segment(file_path);
}

std::string ModelScopeClient::model_dir_name(const std::string& repo_id) {
    if (repo_id.empty()) {
        return std::string();
    }
    // T9 两层口径：发布者/模型 与 LM Studio 落盘同构，保留斜杠；
    // 各段不得为 "." ".."（路径穿越防护）；裸名（无斜杠）直接用原名。
    const std::size_t slash = repo_id.find('/');
    if (slash == std::string::npos) {
        if (repo_id == "." || repo_id == "..") {
            return std::string();
        }
        return repo_id;
    }
    const std::string org = repo_id.substr(0, slash);
    const std::string name = repo_id.substr(slash + 1);
    if (org.empty() || name.empty() || org == "." || org == ".." || name == "." ||
        name == ".." || name.find('/') != std::string::npos) {
        return std::string();
    }
    return repo_id;
}

bool ModelScopeClient::resolve_install_dir(const std::string& models_dir_utf8,
                                           const std::string& repo_id,
                                           std::string& out_dir_utf8, std::string& error) {
    const std::string rel_path = model_dir_name(repo_id);
    if (rel_path.empty()) {
        error = "仓库 id 非法（无法转换为安全目录路径）: " + repo_id;
        return false;
    }
    if (models_dir_utf8.empty()) {
        error = "模型根目录为空（config models_dir 键缺失或解析失败）";
        return false;
    }
    out_dir_utf8 = models_dir_utf8 + "/" + rel_path;
    return true;
}

bool ModelScopeClient::is_full_repo_id(const std::string& repo_id) {
    return repo_id.find('/') != std::string::npos;
}

bool ModelScopeClient::download_to_file(const std::string& url,
                                        const std::filesystem::path& save_path,
                                        const std::string& expected_sha256_hex,
                                        FetchStats& stats, std::string& error,
                                        const DownloadBytesFn& on_progress) {
    return lingshu::download_to_file(url, save_path, expected_sha256_hex, stats, error,
                                     on_progress);
}

bool ends_with_ci(const std::string& name, const char* suffix) {
    const std::string k(suffix);
    if (name.size() < k.size()) {
        return false;
    }
    const std::size_t offset = name.size() - k.size();
    for (std::size_t i = 0; i < k.size(); ++i) {
        const char c = name[offset + i];
        const char w = k[i];
        if (c != w && c != (w >= 'a' && w <= 'z' ? static_cast<char>(w - 'a' + 'A') : w)) {
            return false;
        }
    }
    return true;
}

std::vector<RepoFile> filter_install_files(const std::vector<RepoFile>& files,
                                           std::vector<std::string>& skipped) {
    // 根级元数据 1MB 保护性上限（口径见头文件注释）
    constexpr long long k_metadata_max_bytes = 1024 * 1024;
    std::vector<RepoFile> keep;
    for (const RepoFile& file : files) {
        const bool is_gguf = ends_with_ci(file.path, ".gguf");
        const bool is_root = file.path.find('/') == std::string::npos;
        const bool is_small_metadata = is_root && file.size <= k_metadata_max_bytes;
        if (is_gguf || is_small_metadata) {
            keep.push_back(file);
        } else {
            skipped.push_back(file.path);
        }
    }
    return keep;
}

task::DownloadProgress make_model_download_progress(
    const std::string& repo_id, const std::string& phase,
    const std::vector<RepoFile>& files, long long files_done,
    long long completed_bytes, const std::string& current_file,
    long long current_bytes_received, int redirects, bool hash_verified) {
    task::DownloadProgress out;
    out.phase = phase;
    out.source = repo_id;
    out.files_total = files.empty() ? -1 : static_cast<long long>(files.size());
    out.files_done = files_done;
    if (out.files_total >= 0) {
        out.files_done = std::max(0LL, std::min(out.files_done, out.files_total));
    } else {
        out.files_done = std::max(-1LL, out.files_done);
    }

    long long manifest_total = 0;
    for (const RepoFile& file : files) {
        if (file.size > 0) {
            manifest_total += file.size;
        }
    }
    out.bytes_total = manifest_total > 0 ? manifest_total : -1;

    if (current_bytes_received < 0) {
        out.bytes_received = -1;
    } else {
        out.bytes_received = std::max(0LL, completed_bytes) + current_bytes_received;
        if (out.bytes_received < 0) {
            out.bytes_received = -1;
        }
    }
    out.percent = -1;
    if (out.bytes_total > 0 && out.bytes_received >= 0) {
        const long double ratio = static_cast<long double>(out.bytes_received) * 100.0L /
                                  static_cast<long double>(out.bytes_total);
        out.percent = static_cast<long long>(std::min(100.0L, std::max(0.0L, ratio)));
    }
    out.current_file = current_file;
    out.redirects = std::max(0, redirects);
    out.hash_verified = hash_verified;
    return out;
}

} // namespace lingshu
