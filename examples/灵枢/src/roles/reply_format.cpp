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

#include "roles/frontend_protocol.h"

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

/// 阶段文案映射（只按协议 phase 字段展示，不含业务判断）
std::string phase_display(const std::string& phase) {
    if (phase.empty()) {
        return k_placeholder;
    }
    if (phase == "clone") return "克隆仓库";
    if (phase == "pull") return "拉取源码";
    if (phase == "resolve") return "解析模型";
    if (phase == "fetch") return "下载模型文件";
    if (phase == "verify") return "校验文件";
    if (phase == "configure") return "配置编译";
    if (phase == "build") return "编译";
    if (phase == "done") return "完成";
    return phase;
}

/// 任务状态文案映射（展示映射）
std::string state_display(const std::string& state) {
    if (state.empty()) {
        return k_placeholder;
    }
    if (state == "queued") return "排队中";
    if (state == "running") return "进行中";
    if (state == "succeeded") return "完成";
    if (state == "failed") return "失败";
    if (state == "canceled") return "已取消";
    return state;
}

/// 数字比值展示（done/total）；未知或非数字占位
std::string ratio_display(const json_value& done, const json_value& total) {
    if (!done.is_number() || !total.is_number()) {
        return k_placeholder;
    }
    const long long done_value = static_cast<long long>(done.as_number());
    const long long total_value = static_cast<long long>(total.as_number());
    if (done_value < 0 || total_value < 0) {
        return k_placeholder;
    }
    return std::to_string(done_value) + "/" + std::to_string(total_value);
}

/// 百分比展示（-1 表示未知，占位）
std::string percent_display(long long percent) {
    return percent < 0 ? std::string(k_placeholder) : std::to_string(percent) + "%";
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

    // T1 模型运行参数两段：该模型 params.json 现值 + 该模型固定内参（缺字段占位）
    out += "\n模型运行参数：\n";
    const json_value& model_params = field_of(data, "model_runtime_params");
    std::vector<std::pair<std::string, std::string>> param_lines;
    if (model_params.is_object()) {
        const char* const keys[] = {"context_length", "gpu_layers", "thread_count", "n_batch",
                                    "mlock", "offload_kv_to_gpu", "flash_attn", "kv_cache_type",
                                    "cil_max_history"};
        for (const char* key : keys) {
            append_kv(param_lines, key, display_value(field_of(model_params, key)));
        }
    }
    // 参数来源：file = 该模型 params.json；defaults = 目录或文件缺失（内置默认）
    const json_value& params_source = field_of(data, "model_params_source");
    if (params_source.is_string()) {
        append_kv(param_lines, "来源",
                  params_source.as_string() == "file" ? "params.json"
                                                      : "内置默认（未写入）");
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
    // T1：带 model= 的运行参数键另有 params.json 落盘路径（纯全局键写不显示）
    const json_value& params_file = field_of(data, "params_file");
    if (params_file.is_string() && !params_file.as_string().empty()) {
        append_kv(lines, "参数文件", display_value(params_file));
    }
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

std::string format_task_progress(const std::string& task_json) {
    json_value task;
    try {
        task = json_value::parse(task_json);
    } catch (...) {
        task = json_value();
    }
    std::vector<std::pair<std::string, std::string>> lines;
    if (!task.is_object()) {
        append_kv(lines, "任务", k_placeholder);
        append_kv(lines, "状态", k_placeholder);
        append_kv(lines, "阶段", k_placeholder);
        append_kv(lines, "进度", k_placeholder);
        return "任务进度：\n" + format_key_value_lines(lines);
    }

    append_kv(lines, "任务", display_value(field_of(task, "task_id")));
    append_kv(lines, "目标", display_value(field_of(task, "target")));
    append_kv(lines, "状态", state_display(detail::task_str(task, "state")));

    const json_value& download = field_of(task, "download");
    const task_download_progress progress = parse_download_progress(download);
    append_kv(lines, "阶段", phase_display(progress.phase));
    append_kv(lines, "进度", percent_display(download_percent(progress)));
    if (progress.present) {
        append_kv(lines, "文件", ratio_display(field_of(download, "files_done"),
                                               field_of(download, "files_total")));
        append_kv(lines, "字节", display_size(field_of(download, "bytes_received")) +
                                 " / " + display_size(field_of(download, "bytes_total")));
        if (!progress.current_file.empty()) {
            append_kv(lines, "当前文件", progress.current_file);
        }
    }

    const json_value& build = field_of(task, "build");
    const task_build_progress build_progress = parse_build_progress(build);
    if (build_progress.present) {
        append_kv(lines, "编译阶段", phase_display(build_progress.phase));
        append_kv(lines, "编译进度", percent_display(build_progress.percent));
        append_kv(lines, "编译步数", ratio_display(field_of(build, "step"),
                                                   field_of(build, "step_total")));
        if (!build_progress.last_line.empty()) {
            append_kv(lines, "编译末行", build_progress.last_line);
        }
    }
    return "任务进度：\n" + format_key_value_lines(lines);
}

/// 正数展示（端口/PID/非负计数），缺失或非法显示占位
std::string positive_display(long long value) {
    return value > 0 ? std::to_string(value) : std::string(k_placeholder);
}

/// 空闲秒数展示（保留 1 位小数），负值为未知
std::string idle_display(double seconds) {
    if (seconds < 0) {
        return k_placeholder;
    }
    char buf[32] = {0};
    std::snprintf(buf, sizeof(buf), "%.1f", seconds);
    return buf;
}

/// 运行中模型段（纯展示映射，不显示 run_token）
std::string format_running_models(const std::vector<live_model_view>& models) {
    std::string out = "运行中模型：\n";
    if (models.empty()) {
        out += "  （无）\n";
        return out;
    }
    for (std::size_t i = 0; i < models.size(); ++i) {
        const live_model_view& view = models[i];
        out += "  模型 " + std::to_string(i + 1) + "：\n";
        std::vector<std::pair<std::string, std::string>> lines;
        append_kv(lines, "模型", view.model.empty() ? k_placeholder : view.model);
        append_kv(lines, "状态", view.state.empty() ? k_placeholder : view.state);
        append_kv(lines, "端口", positive_display(view.port));
        append_kv(lines, "PID", positive_display(view.pid));
        append_kv(lines, "最近访问",
                  view.last_access_at.empty() ? k_placeholder : view.last_access_at);
        append_kv(lines, "空闲秒数", idle_display(view.idle_seconds));
        out += format_key_value_lines(lines);
    }
    return out;
}

std::string format_task_snapshot(const task_reply& reply) {
    std::vector<std::pair<std::string, std::string>> head;
    append_kv(head, "快照时间", reply.generated_at.empty() ? k_placeholder : reply.generated_at);
    append_kv(head, "运行中模型数", std::to_string(reply.running_models.size()));
    append_kv(head, "任务数", std::to_string(reply.tasks.size()));

    std::string out = "任务快照：\n" + format_key_value_lines(head);
    out += "\n" + format_running_models(reply.running_models);
    out += "\n任务列表：\n";
    if (reply.tasks.empty()) {
        out += "  当前无任务\n";
        return out;
    }
    for (std::size_t i = 0; i < reply.tasks.size(); ++i) {
        out += format_task_progress(reply.tasks[i].raw_json);
        out += "\n";
    }
    return out;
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
