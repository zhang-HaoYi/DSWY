/**
 * @file reply_format.cpp
 * @brief 业务命令成功结果的人读排版实现（前端展示层，固定模板无业务判断）
 *
 * 模板分派表逐命令落地；所有取值走容错读取（缺字段占位，不崩）。
 * 对齐只按显示字节宽度（UTF-8 中文宽度不做双列折算，帮助文本同口径）。
 */

#include "roles/reply_format.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace lingshu {
namespace {

using parser::json::json_value;

/// 缺字段占位
const char* const k_placeholder = "-";

/// 安全取对象字段（缺键返回 null 值，不抛出）
const json_value& field_of(const json_value& obj, const char* key) {
    static const json_value k_null;
    if (!obj.is_object()) {
        return k_null;
    }
    return obj[key];
}

/// JSON 值转人读展示串
std::string display_value(const json_value& value) {
    if (value.is_null()) {
        return k_placeholder;
    }
    if (value.is_string()) {
        const std::string& s = value.as_string();
        return s.empty() ? k_placeholder : s;
    }
    if (value.is_number()) {
        const double d = value.as_number();
        if (d == static_cast<long long>(d)) {
            return std::to_string(static_cast<long long>(d));
        }
        return std::to_string(d);
    }
    if (value.is_boolean()) {
        return value.as_bool() ? "true" : "false";
    }
    if (value.is_array()) {
        std::string joined;
        const json_value::array_type& items = value.as_array();
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i > 0) {
                joined += ", ";
            }
            joined += display_value(items[i]);
        }
        return joined.empty() ? k_placeholder : joined;
    }
    return value.serialize();  // 对象回退紧凑 JSON
}

/// 键值块：键左对齐补空格到定宽（中文按字节算，帮助文本同口径）
std::string pad_key(const std::string& key, std::size_t width) {
    if (key.size() >= width) {
        return key;
    }
    return key + std::string(width - key.size(), ' ');
}

/// 字节数转人读大小（B / KB / MB / GB，保留 2 位小数）；未知或非数返回占位符
std::string display_size(const json_value& value) {
    if (!value.is_number()) {
        return k_placeholder;
    }
    const long long bytes = static_cast<long long>(value.as_number());
    if (bytes <= 0) {
        return k_placeholder;
    }
    static const char* const k_units[] = {"B", "KB", "MB", "GB", "TB"};
    double amount = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (amount >= 1024.0 && unit + 1 < sizeof(k_units) / sizeof(k_units[0])) {
        amount /= 1024.0;
        ++unit;
    }
    char buf[32] = {0};
    if (unit == 0) {
        std::snprintf(buf, sizeof(buf), "%lld B", bytes);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f %s", amount, k_units[unit]);
    }
    return buf;
}

/// 追加一行 键: 值
void append_kv(std::vector<std::pair<std::string, std::string>>& lines,
               const char* label, const std::string& value) {
    lines.emplace_back(label, value);
}

/// --list：表头 + 逐行（模型名、类型/来源列）
std::string format_list(const json_value& data) {
    std::string out;
    out += "已安装模型：\n";
    const json_value& models = field_of(data, "models");
    const json_value& kinds = field_of(data, "kinds");
    if (!models.is_array() || models.size() == 0) {
        out += "  （无）\n";
        const json_value& dir = field_of(data, "models_dir");
        if (dir.is_string()) {
            out += "模型目录: " + dir.as_string() + "\n";
        }
        return out;
    }
    out += "  模型名                                                类型\n";
    for (std::size_t i = 0; i < models.size(); ++i) {
        const std::string name = models[i].is_string() ? models[i].as_string() : k_placeholder;
        std::string kind = k_placeholder;
        if (kinds.is_array() && i < kinds.size() && kinds[i].is_string()) {
            kind = kinds[i].as_string() == "two_level" ? "发布者/模型" : "单层目录";
        }
        out += "  " + pad_key(name, 54) + kind + "\n";
    }
    const json_value& dir = field_of(data, "models_dir");
    if (dir.is_string()) {
        out += "模型目录: " + dir.as_string() + "\n";
    }
    return out;
}

/// --show：字段对齐块
std::string format_show(const json_value& data) {
    std::string out;
    out += "模型详情：\n";
    std::vector<std::pair<std::string, std::string>> lines;
    append_kv(lines, "名称", display_value(field_of(data, "name")));
    append_kv(lines, "repo_id", display_value(field_of(data, "repo_id")));
    append_kv(lines, "本地状态", field_of(data, "exists").is_boolean()
                                       ? (field_of(data, "exists").as_bool() ? "已安装" : "未安装")
                                       : std::string(k_placeholder));
    append_kv(lines, "路径", display_value(field_of(data, "path")));
    const json_value& files = field_of(data, "files");
    if (files.is_array() && files.size() > 0) {
        append_kv(lines, "文件清单", display_value(files));
    } else {
        append_kv(lines, "文件清单", "（无 .gguf 等模型文件）");
    }
    const json_value& remote = field_of(data, "remote");
    if (remote.is_object()) {
        append_kv(lines, "中文名", display_value(field_of(remote, "chinese_name")));
        append_kv(lines, "许可证", display_value(field_of(remote, "license")));
        append_kv(lines, "下载次数", display_value(field_of(remote, "downloads")));
        append_kv(lines, "存储体积", display_value(field_of(remote, "storage_size")));
        append_kv(lines, "简介", display_value(field_of(remote, "description")));
    }
    const json_value& remote_error = field_of(data, "remote_error");
    if (remote_error.is_string() && !remote_error.as_string().empty()) {
        append_kv(lines, "远端信息", remote_error.as_string());
    }
    const json_value& llama = field_of(data, "llama_run_config");
    if (llama.is_object()) {
        append_kv(lines, "llama 状态", display_value(field_of(llama, "status")));
        append_kv(lines, "llama-server", display_value(field_of(llama, "exe")));
        // suggested_args 已删（用户裁定）：不再输出建议参数行；
        // note 口径在 llama 状态下方无独立键（后端 note 经 --llama 模板展示）
    }
    out += format_key_value_lines(lines);

    // T4 默认参数两段：全局运行参数现值 + 该模型固定内参（缺字段占位）
    out += "\n全局运行参数：\n";
    const json_value& globals = field_of(data, "global_runtime_params");
    std::vector<std::pair<std::string, std::string>> param_lines;
    if (globals.is_object()) {
        const char* const keys[] = {"context_length", "gpu_layers", "thread_count", "n_batch",
                                    "mlock", "offload_kv_to_gpu", "flash_attn", "kv_cache_type",
                                    "cil_max_history"};
        for (const char* key : keys) {
            append_kv(param_lines, key, display_value(field_of(globals, key)));
        }
    }
    out += param_lines.empty() ? std::string("  （无）\n") : format_key_value_lines(param_lines);

    out += "\n模型固定内参：\n";
    const json_value& fixed = field_of(data, "model_fixed_params");
    std::vector<std::pair<std::string, std::string>> fixed_lines;
    if (fixed.is_object()) {
        append_kv(fixed_lines, "model", display_value(field_of(fixed, "model")));
        append_kv(fixed_lines, "gguf", display_value(field_of(fixed, "gguf")));
        append_kv(fixed_lines, "source", display_value(field_of(fixed, "source")));
        append_kv(fixed_lines, "max_context_length",
                  display_value(field_of(fixed, "max_context_length")));
        append_kv(fixed_lines, "total_layers", display_value(field_of(fixed, "total_layers")));
        append_kv(fixed_lines, "note", display_value(field_of(fixed, "note")));
    }
    out += fixed_lines.empty() ? std::string("  （无）\n") : format_key_value_lines(fixed_lines);
    return out;
}

/// --set / --install / --llama / --search：键值对齐 + 列表逐行
std::string format_set(const json_value& data) {
    std::string out;
    out += "配置写入完成：\n";
    std::vector<std::pair<std::string, std::string>> lines;
    append_kv(lines, "写入项", display_value(field_of(data, "written")));
    append_kv(lines, "配置文件", display_value(field_of(data, "config")));
    out += format_key_value_lines(lines);
    return out;
}

std::string format_install(const json_value& data) {
    std::string out;
    out += "安装完成：\n";
    std::vector<std::pair<std::string, std::string>> lines;
    append_kv(lines, "模型", display_value(field_of(data, "name")));
    append_kv(lines, "安装目录", display_value(field_of(data, "install_dir")));
    append_kv(lines, "文件数", display_value(field_of(data, "files_done")));
    append_kv(lines, "总字节", display_value(field_of(data, "bytes_total")));
    // 安装清单过滤（质量轮挂账项）：跳过的非模型文件计数（有跳过才显示）
    const json_value& skipped = field_of(data, "skipped_count");
    if (skipped.is_number() && skipped.as_number() > 0.0) {
        append_kv(lines, "已跳过",
                  display_value(skipped) + " 个非模型文件（仅装 .gguf 与根级元数据）");
    }
    out += format_key_value_lines(lines);
    return out;
}

std::string format_llama(const json_value& data) {
    std::string out;
    out += "llama.cpp 状态：\n";
    std::vector<std::pair<std::string, std::string>> lines;
    const json_value& installed = field_of(data, "installed");
    append_kv(lines, "安装状态",
              installed.is_boolean() ? (installed.as_bool() ? "已安装" : "未安装")
                                     : std::string(k_placeholder));
    append_kv(lines, "版本", display_value(field_of(data, "version")));
    append_kv(lines, "版本来源", display_value(field_of(data, "version_source")));
    append_kv(lines, "源码目录", display_value(field_of(data, "source_dir")));
    append_kv(lines, "产物目录", display_value(field_of(data, "bin_dir")));
    const json_value& built = field_of(data, "built");
    append_kv(lines, "构建状态",
              built.is_boolean() ? (built.as_bool() ? "已构建" : "未构建")
                                 : std::string(k_placeholder));
    append_kv(lines, "说明", display_value(field_of(data, "note")));
    out += format_key_value_lines(lines);
    return out;
}

/// --search 的魔搭分支：逐行列表 + 汇总
std::string format_search_models(const json_value& data) {
    std::string out;
    out += "魔搭搜索结果：\n";
    const json_value& models = field_of(data, "models");
    if (!models.is_array() || models.size() == 0) {
        out += "  （无结果）\n";
        return out;
    }
    out += "  模型 ID                                              下载次数        大小          许可证\n";
    for (std::size_t i = 0; i < models.size(); ++i) {
        const json_value& item = models[i];
        const std::string id = display_value(field_of(item, "id"));
        out += "  " + pad_key(id, 54) + pad_key(display_value(field_of(item, "downloads")), 16) +
               pad_key(display_size(field_of(item, "size")), 14) +
               display_value(field_of(item, "license")) + "\n";
    }
    out += "共 " + display_value(field_of(data, "total_count")) + " 个结果\n";
    return out;
}

/// --search 的 llama 分支：版本列表
std::string format_search_releases(const json_value& data) {
    std::string out;
    out += "GitHub releases（ggml-org/llama.cpp）：\n";
    const json_value& releases = field_of(data, "releases");
    if (!releases.is_array() || releases.size() == 0) {
        out += "  （无结果）\n";
        return out;
    }
    out += "  Tag                                                  预发布  资产数  总大小\n";
    for (std::size_t i = 0; i < releases.size(); ++i) {
        const json_value& item = releases[i];
        const std::string tag = display_value(field_of(item, "tag_name"));
        std::string pre = k_placeholder;
        if (field_of(item, "prerelease").is_boolean()) {
            pre = field_of(item, "prerelease").as_bool() ? "是" : "否";
        }
        std::string asset_count = "0";
        long long release_bytes = 0;
        const json_value& assets = field_of(item, "assets");
        if (assets.is_array()) {
            asset_count = std::to_string(assets.size());
            for (std::size_t j = 0; j < assets.size(); ++j) {
                const json_value& size = field_of(assets[j], "size");
                if (size.is_number()) {
                    release_bytes += static_cast<long long>(size.as_number());
                }
            }
        }
        json_value total_size(static_cast<double>(release_bytes));
        out += "  " + pad_key(tag, 54) + pad_key(pre, 8) + pad_key(asset_count, 8) +
               display_size(total_size) + "\n";
    }
    return out;
}

} // namespace

std::string format_key_value_lines(
    const std::vector<std::pair<std::string, std::string>>& kvs) {
    std::size_t width = 0;
    for (const auto& kv : kvs) {
        width = std::max(width, kv.first.size());
    }
    std::string out;
    for (const auto& kv : kvs) {
        out += "  " + pad_key(kv.first, width) + "  : " + kv.second + "\n";
    }
    return out;
}

std::string json_value_display(const json_value& value) {
    return display_value(value);
}

std::string format_command_data(const std::string& cmd, const std::string& data_text) {
    json_value data;
    try {
        data = json_value::parse(data_text);
    } catch (...) {
        return "命令结果（原始 JSON）：\n  " + data_text + "\n";
    }
    if (!data.is_object()) {
        return "命令结果（原始 JSON）：\n  " + data_text + "\n";
    }
    if (cmd == "list") {
        return format_list(data);
    }
    if (cmd == "show") {
        return format_show(data);
    }
    if (cmd == "set") {
        return format_set(data);
    }
    if (cmd == "install") {
        return format_install(data);
    }
    if (cmd == "llama") {
        return format_llama(data);
    }
    if (cmd == "search") {
        // 模板固定、不含业务判断：按后端给的 source 字段选两套表头（展示映射）
        const json_value& source = field_of(data, "source");
        if (source.is_string() && source.as_string() == "github") {
            return format_search_releases(data);
        }
        return format_search_models(data);
    }
    // 未知命令回退通用键值块（扩展位）
    std::vector<std::pair<std::string, std::string>> lines;
    for (const auto& entry : data.as_object()) {
        lines.emplace_back(entry.first, display_value(entry.second));
    }
    std::sort(lines.begin(), lines.end(),
              [](const std::pair<std::string, std::string>& a,
                 const std::pair<std::string, std::string>& b) { return a.first < b.first; });
    return "命令结果：\n" + format_key_value_lines(lines);
}

} // namespace lingshu
