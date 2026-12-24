/**
 * @file command_router.cpp
 * @brief 后端命令路由实现：set（原子写 config）/ list（扫模型目录两层口径）/
 *        show（本地+魔搭详情）/ search（魔搭搜索 / 字面量 llama 走 GitHub releases）/
 *        install（魔搭三层策略下载 / 字面量 llama 走 clone 构建）/ llama（版本/路径/构建状态推断）/
 *        variants（魔搭仓库 .gguf 量化变体清单，T10C 人工验收第 7 项）。
 *
 * 分工边界（方案 0.3）：本文件是后端职责 3/4；魔搭链路经 model_scope 客户端与
 * http_fetch 下载层（0.4 三层策略），llama 链路经 llama_repo 客户端（T6）。
 * T4：--set 经固定内参基准校验 ctx/gpu_layers 合理性；--show 追加该模型运行参数
 * 现值与模型固定内参两段（gguf 元数据只读，不写回 config）。
 * T1：--set 按键面分流（模型参数键带 model= 写 config/model/<模型>/params.json），
 * --show 的运行参数段与预算段改读该模型参数文件。
 * T9 裁定：list/show 扫描改两层口径（发布者/模型，LM Studio 同构），
 * install 落盘同改两层；首次执行时自动生成默认 config.json。
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * 运行期日志走 MES（常驻后端请求线程，role_server 已初始化日志管理器）。
 */

#include "commands/command_router.h"

#include <algorithm>
#include <system_error>

#include "commands/model_cache.h"
#include "commands/model_inventory.h"
#include "commands/model_resolve.h"
#include "commands/runtime_params.h"
#include "commands/search_cache.h"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"
#include "llama_repo/llama_repo_client.h"
#include "message/print.hpp"
#include "model_scope/http_fetch.h"
#include "model_scope/model_scope_client.h"
#include "model_scope/model_variants.h"
#include "parser/json/json_value.h"  // C10：仅此 JSON 头

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// 成功结果（data 为 JSON 文本）
CommandResult ok(parser::json::json_value data) {
    CommandResult r;
    r.code = 0;
    r.data = data.serialize();
    return r;
}

/// 失败结果
CommandResult fail(int code, std::string message) {
    CommandResult r;
    r.code = code;
    r.error = std::move(message);
    return r;
}

/// 业务命令路径的 config 就绪（T9：首次执行自动生成默认 config.json，失败不阻断用默认值）
LingshuConfig load_config_with_auto_generate(const fs::path& exe_dir) {
    std::string gen_error;
    ensure_default_config(exe_dir, gen_error);
    return load_config(exe_dir);
}

/// 按展示名/裸名定位已安装模型目录
///
/// 口径唯一实现见 commands/model_resolve.cpp 的 resolve_model_dir()（T8 归一）：
/// 与 --run 的 resolve_run_model_dir、/api/resource/query 的 resolve_model_dir
/// 三处共用同一函数，对同一模型名的判定逐分支等价。
fs::path resolve_installed_model_dir(const std::string& model_name, const LingshuConfig& cfg) {
    return resolve_model_dir(cfg.models_dir, model_name);
}

/// long long 数值写入 JSON（数字以 double 存储，2^53 内精确；serialize 按整数打印）
parser::json::json_value json_ll(long long value) {
    return parser::json::json_value(static_cast<double>(value));
}

/// 搜索条目 -> JSON 对象
parser::json::json_value summary_to_json(const ModelSummary& summary) {
    parser::json::json_value::object_type obj;
    obj["id"] = parser::json::json_value(summary.id);
    obj["path"] = parser::json::json_value(summary.path);
    obj["name"] = parser::json::json_value(summary.name);
    obj["chinese_name"] = parser::json::json_value(summary.chinese_name);
    obj["downloads"] = json_ll(summary.downloads);
    obj["license"] = parser::json::json_value(summary.license);
    // 模型大小（字节）；搜索响应缺 StorageSize 时由详情接口补齐，未知为 0
    obj["size"] = json_ll(summary.storage_size);
    return parser::json::json_value(std::move(obj));
}

/// 把裸名解析为完整 repo_id（含斜杠直接用；否则魔搭搜索取首条；失败写 error）
bool resolve_repo_id(const std::string& raw_name, std::string& repo_id, std::string& error) {
    if (raw_name.empty()) {
        error = "模型名称为空";
        return false;
    }
    if (ModelScopeClient::is_full_repo_id(raw_name)) {
        repo_id = raw_name;
        return true;
    }
    ModelScopeClient client;
    std::vector<ModelSummary> hits;
    long long total = 0;
    if (!client.search(raw_name, 10, hits, total, error)) {
        error = "裸名解析失败（魔搭搜索）： " + error;
        return false;
    }
    if (hits.empty()) {
        error = "魔搭无名为 " + raw_name + " 的公开模型";
        return false;
    }
    repo_id = hits[0].id;
    return true;
}

/// --set：全局键写 exe 旁 config.json（原子写，见 lingshu_config）；
/// 运行参数键必须带 model=，按模型写 config/model/<模型>/params.json（见 model_config）
CommandResult do_set(const std::vector<std::string>& args, const fs::path& exe_dir) {
    if (args.empty()) {
        return fail(1, "set 缺少 k=v 参数");
    }
    std::vector<std::pair<std::string, std::string>> kvs;
    std::vector<std::pair<std::string, std::string>> model_kvs;
    std::string target_model;
    for (const std::string& item : args) {
        const std::size_t eq = item.find('=');
        if (eq == std::string::npos || eq == 0) {
            return fail(1, "set 参数须为 k=v 形式（收到 " + item + "）");
        }
        // T9 键归一展示：models 别名归一为 models_dir（与写入侧同一口径）
        std::string key = item.substr(0, eq);
        if (key == "models") {
            key = "models_dir";
        }
        // T4/T1：model= 是目标模型键，不落盘；运行参数键按它分文件
        if (key == "model") {
            target_model = item.substr(eq + 1);
            continue;
        }
        // T1 分流：运行参数键与预算键按模型落 params.json，其余键照旧写 config.json
        if (is_model_param_key(key)) {
            model_kvs.emplace_back(key, item.substr(eq + 1));
        } else {
            kvs.emplace_back(key, item.substr(eq + 1));
        }
    }
    if (kvs.empty() && model_kvs.empty()) {
        return fail(1, "set 缺少可写入的 k=v 参数（model= 用于指定目标模型）");
    }
    // T1 裁定：仅模型运行参数按模型分文件，运行参数键必须带 model=
    if (!model_kvs.empty() && target_model.empty()) {
        return fail(1, "set 写运行参数键需要 model=<模型名>（" + model_kvs.front().first +
                       " 按模型写入 config/model/<模型>/params.json）；全局键可直接写 config.json");
    }
    // 运行参数键先过形态校验，避免全局键已落盘后模型侧才报错的半程写
    for (const auto& kv : model_kvs) {
        std::string value_error;
        if (!validate_config_value(kv.first, kv.second, value_error)) {
            return fail(1, "set 写入失败：" + value_error);
        }
    }
    // T4 固定内参校验：context_length/gpu_layers 配合 model= 时按 gguf 元数据
    // 上限校验（ctx 不超训练上限、gpu 层数不超总层数）；缺目标模型、缺 gguf
    // 或元数据缺键时跳过，不阻塞写入。
    bool has_limit_key = false;
    for (const auto& kv : model_kvs) {
        if (kv.first == "context_length" || kv.first == "gpu_layers") {
            has_limit_key = true;
            break;
        }
    }
    if (has_limit_key && !target_model.empty()) {
        const LingshuConfig cfg = load_config_with_auto_generate(exe_dir);
        const fs::path model_dir = resolve_installed_model_dir(target_model, cfg);
        const ModelFixedParams fixed = inspect_model_fixed_params_in_dir(target_model, model_dir);
        std::string limit_error;
        if (!validate_runtime_params(model_kvs, fixed, limit_error)) {
            return fail(1, "set 合理性校验失败：" + limit_error);
        }
    }
    std::string error;
    if (!kvs.empty() && !write_config_pairs(exe_dir, kvs, error)) {
        return fail(1, "set 写入失败：" + error);
    }
    if (!model_kvs.empty() &&
        !write_model_params(exe_dir, target_model, model_kvs, error)) {
        return fail(1, "set 写入失败：" + error);
    }
    parser::json::json_value::object_type data;
    parser::json::json_value::array_type written;
    for (const auto& kv : kvs) {
        written.emplace_back(kv.first + "=" + kv.second);
    }
    for (const auto& kv : model_kvs) {
        written.emplace_back(kv.first + "=" + kv.second);
    }
    data["written"] = parser::json::json_value(std::move(written));
    data["config"] = parser::json::json_value(to_utf8(config_file_path(exe_dir)));
    if (!model_kvs.empty()) {
        data["params_file"] =
            parser::json::json_value(to_utf8(model_params_file(exe_dir, target_model)));
    }
    return ok(parser::json::json_value(std::move(data)));
}

/// --list：列已安装模型。常驻后端（cache 非空）读缓存结果（T9 定期增量扫描的
/// 消费端）；直连场景（cache 为空）退化为现扫现答。目录不存在 = 空列表，不算错。
/// T9 两层口径：一层目录（自家旧安装）直接列名；发布者/模型 两层复合名列出。
CommandResult do_list(const fs::path& exe_dir, ModelCache* cache) {
    if (cache != nullptr) {
        const std::vector<InstalledModel> cached = cache->list();
        parser::json::json_value::array_type names;
        parser::json::json_value::array_type kinds;
        for (const InstalledModel& model : cached) {
            names.emplace_back(model.name);
            kinds.emplace_back(model.two_level ? "two_level" : "one_level");
        }
        const LingshuConfig cfg = load_config_with_auto_generate(exe_dir);
        parser::json::json_value::object_type data;
        data["models"] = parser::json::json_value(std::move(names));
        data["kinds"] = parser::json::json_value(std::move(kinds));
        data["models_dir"] = parser::json::json_value(cfg.models_dir);
        data["from_cache"] = parser::json::json_value(true);
        return ok(parser::json::json_value(std::move(data)));
    }

    const LingshuConfig cfg = load_config_with_auto_generate(exe_dir);
    std::vector<InstalledModel> models;
    scan_installed_models(cfg.models_dir, models);

    parser::json::json_value::array_type names;
    parser::json::json_value::array_type kinds;  // one_level / two_level 展示来源列
    for (const InstalledModel& model : models) {
        names.emplace_back(model.name);
        kinds.emplace_back(model.two_level ? "two_level" : "one_level");
    }
    parser::json::json_value::object_type data;
    data["models"] = parser::json::json_value(std::move(names));
    data["kinds"] = parser::json::json_value(std::move(kinds));
    data["models_dir"] = parser::json::json_value(cfg.models_dir);
    return ok(parser::json::json_value(std::move(data)));
}

/// --show：本地目录扫描能给的详情 + 对应 llama 运行配置占位（T6 补全）。
/// T9 两层口径：复合名（发布者/模型）与裸名（自家单层目录）都能定位模型目录。
CommandResult do_show(const std::vector<std::string>& args, const fs::path& exe_dir) {
    if (args.size() != 1 || args[0].empty()) {
        return fail(1, "show 需要且仅需要一个模型名称");
    }
    const LingshuConfig cfg = load_config_with_auto_generate(exe_dir);
    // T9 定位口径：先按安装落盘口径（两层 发布者/模型 或裸名单层）拼路径；
    // 裸名再回退一层复合名直查（用户可能只给模型段名）。
    const std::string rel_path = ModelScopeClient::model_dir_name(args[0]);
    const fs::path root = path_from_utf8(cfg.models_dir);
    fs::path model_dir = rel_path.empty() ? root : root / path_from_utf8(rel_path);
    std::error_code exists_ec;
    bool exists = fs::is_directory(model_dir, exists_ec) && !exists_ec;
    if (!exists && args[0].find('/') == std::string::npos && !rel_path.empty()) {
        // 裸名回退：扫两层找 展示名或模型段 命中（自家一层目录名 / 发布者/模型 的模型段）
        std::vector<InstalledModel> models;
        scan_installed_models(cfg.models_dir, models);
        for (const InstalledModel& model : models) {
            const std::size_t slash = model.name.find('/');
            const std::string bare = slash == std::string::npos
                                         ? model.name
                                         : model.name.substr(slash + 1);
            if (model.name == args[0] || bare == args[0]) {
                model_dir = path_from_utf8(model.dir_utf8);
                exists = true;
                break;
            }
        }
    }

    parser::json::json_value::object_type data;
    data["name"] = parser::json::json_value(args[0]);
    data["models_dir"] = parser::json::json_value(cfg.models_dir);

    std::error_code ec;
    const bool dir_exists = fs::is_directory(model_dir, ec) && !ec;
    const bool show_exists = exists && dir_exists;
    data["exists"] = parser::json::json_value(show_exists);
    if (show_exists) {
        data["path"] = parser::json::json_value(to_utf8(model_dir));
        // 目录内文件清单（一层扫描，按文件名排序）
        parser::json::json_value::array_type files;
        std::vector<std::string> sorted;
        std::error_code iter_ec;
        for (const auto& entry : fs::directory_iterator(model_dir, iter_ec)) {
            if (iter_ec) {
                break;
            }
            std::error_code type_ec;
            if (entry.is_regular_file(type_ec)) {
                sorted.push_back(to_utf8(entry.path().filename()));
            }
        }
        std::sort(sorted.begin(), sorted.end());
        for (std::string& f : sorted) {
            files.emplace_back(std::move(f));
        }
        data["files"] = parser::json::json_value(std::move(files));
    }

    // llama 运行配置（T6）：基于安装状态生成模型路径 + llama-server 启动参数建议
    LlamaInstallInfo llama_info;
    inspect_llama(exe_dir, llama_info, cfg.llama_backend);
    parser::json::json_value llama_cfg;
    try {
        llama_cfg = parser::json::json_value::parse(make_llama_run_config(
            to_utf8(model_dir.empty() ? path_from_utf8(cfg.models_dir) : model_dir), llama_info));
    } catch (...) {
        llama_cfg = parser::json::json_value();
    }
    data["llama_run_config"] = std::move(llama_cfg);

    // ---- T1 模型运行参数：读 config/model/<模型>/params.json，缺文件回内置默认 ----
    // 无模型上下文（空名/畸形名）同样给默认值，并以 source 字段注明来源
    std::vector<std::string> param_warnings;
    const std::map<std::string, std::string> model_params =
        load_runtime_params(exe_dir, args[0], param_warnings);
    parser::json::json_value::object_type param_obj;
    for (const auto& entry : model_params) {
        param_obj[entry.first] = parser::json::json_value(entry.second);
    }
    data["model_runtime_params"] = parser::json::json_value(std::move(param_obj));
    const fs::path params_path = model_params_file(exe_dir, args[0]);
    data["model_params_file"] = parser::json::json_value(to_utf8(params_path));
    std::error_code params_ec;
    const bool params_from_file =
        !params_path.empty() && fs::is_regular_file(params_path, params_ec) &&
        !params_ec;
    data["model_params_source"] =
        parser::json::json_value(params_from_file ? "file" : "defaults");
    if (!param_warnings.empty()) {
        parser::json::json_value::array_type warn_items;
        for (const std::string& warning : param_warnings) {
            warn_items.emplace_back(warning);
        }
        data["model_runtime_warnings"] =
            parser::json::json_value(std::move(warn_items));
    }

    // T3 外部内存调控配置（键表随 cfg 展开，--show 可见；不动 help_text.cpp 的键白名单展示段）
    parser::json::json_value::object_type external_obj;
    external_obj["external_memory_control"] =
        parser::json::json_value(cfg.external_memory_control);
    external_obj["external_memory_base_url"] =
        parser::json::json_value(cfg.external_memory_base_url);
    external_obj["external_memory_timeout_ms"] =
        json_ll(cfg.external_memory_timeout_ms);
    external_obj["external_callback_token"] =
        parser::json::json_value(cfg.external_callback_token);
    data["external_memory_config"] = parser::json::json_value(std::move(external_obj));

    // T4 资源预算（两键：kv 超限拒绝、ctx 超限钳制）。
    // T1 起读该模型 params.json（缺目录缺文件回内置默认 0），不再取 config.json 快照
    auto model_budget = [&model_params](const char* key) -> long long {
        const auto it = model_params.find(key);
        if (it == model_params.end()) {
            return 0;
        }
        try {
            std::size_t pos = 0;
            const long long value = std::stoll(it->second, &pos, 10);
            return pos == it->second.size() && value >= 0 ? value : 0;
        } catch (...) {
            return 0;
        }
    };
    parser::json::json_value::object_type budget_obj;
    budget_obj["kv_cache_budget_bytes"] =
        json_ll(model_budget("kv_cache_budget_bytes"));
    budget_obj["context_budget_tokens"] =
        json_ll(model_budget("context_budget_tokens"));
    data["memory_budget_config"] = parser::json::json_value(std::move(budget_obj));

    // T5 v1 API 键（jit 开关、两个 ttl 与 v1_auth，纯追加不动既有段）
    parser::json::json_value::object_type v1_obj;
    v1_obj["jit"] = parser::json::json_value(cfg.jit);
    v1_obj["model_ttl"] = json_ll(cfg.model_ttl);
    v1_obj["cache_ttl"] = json_ll(cfg.cache_ttl);
    v1_obj["v1_auth"] = parser::json::json_value(cfg.v1_auth);
    data["v1_api_config"] = parser::json::json_value(std::move(v1_obj));

    const ModelFixedParams fixed =
        inspect_model_fixed_params_in_dir(args[0], show_exists ? model_dir : fs::path());
    parser::json::json_value::object_type fixed_obj;
    fixed_obj["model"] = parser::json::json_value(fixed.model);
    fixed_obj["gguf"] = parser::json::json_value(fixed.gguf);
    fixed_obj["source"] = parser::json::json_value(fixed.source);
    fixed_obj["max_context_length"] = json_ll(fixed.max_context_length);
    fixed_obj["total_layers"] = json_ll(fixed.total_layers);
    fixed_obj["note"] = parser::json::json_value(fixed.note);
    data["model_fixed_params"] = parser::json::json_value(std::move(fixed_obj));

    // ---- 魔搭远端详情（T5）：裸名先搜索解析；失败不拖垮本地详情 ----
    std::string repo_id;
    std::string repo_error;
    if (resolve_repo_id(args[0], repo_id, repo_error)) {
        data["repo_id"] = parser::json::json_value(repo_id);
        ModelScopeClient client;
        RemoteDetail remote;
        if (client.fetch_detail(repo_id, remote, repo_error)) {
            parser::json::json_value::object_type remote_obj;
            remote_obj["id"] = parser::json::json_value(remote.id);
            remote_obj["chinese_name"] = parser::json::json_value(remote.chinese_name);
            remote_obj["license"] = parser::json::json_value(remote.license);
            remote_obj["downloads"] = json_ll(remote.downloads);
            remote_obj["storage_size"] = json_ll(remote.storage_size);
            remote_obj["description"] = parser::json::json_value(remote.description);
            data["remote"] = parser::json::json_value(std::move(remote_obj));
        } else {
            data["remote_error"] = parser::json::json_value("魔搭详情获取失败：" + repo_error);
        }
    } else {
        data["repo_id"] = parser::json::json_value(args[0]);
        data["remote_error"] = parser::json::json_value("魔搭解析失败：" + repo_error);
    }

    // 本地模型不存在且远端也拿不到：视为业务失败
    const bool has_remote = data.find("remote") != data.end();
    if (!show_exists && !has_remote) {
        return fail(1, "本地未安装且魔搭远端不可达：" + args[0]);
    }
    return ok(parser::json::json_value(std::move(data)));
}

/// --search 实际取数（仅网络/解析，不含缓存）：成功把 data JSON 写入 out 返回 0
int do_search_fetch(const std::string& keyword, parser::json::json_value& out,
                    std::string& error) {
    if (keyword == "llama") {
        std::vector<LlamaRelease> releases;
        int rate_remaining = -1;
        if (!fetch_llama_releases(10, releases, rate_remaining, error)) {
            error = "GitHub releases 搜索失败：" + error;
            return 1;
        }
        parser::json::json_value::object_type data;
        data["source"] = parser::json::json_value("github");
        data["repo"] = parser::json::json_value("ggml-org/llama.cpp");
        data["rate_remaining"] = json_ll(rate_remaining);
        parser::json::json_value::array_type items;
        for (const LlamaRelease& release : releases) {
            parser::json::json_value::object_type obj;
            obj["tag_name"] = parser::json::json_value(release.tag_name);
            obj["name"] = parser::json::json_value(release.name);
            obj["draft"] = parser::json::json_value(release.draft);
            obj["prerelease"] = parser::json::json_value(release.prerelease);
            obj["published_at"] = parser::json::json_value(release.published_at);
            parser::json::json_value::array_type assets;
            for (const LlamaReleaseAsset& asset : release.assets) {
                parser::json::json_value::object_type a;
                a["name"] = parser::json::json_value(asset.name);
                a["size"] = json_ll(asset.size);
                a["browser_download_url"] = parser::json::json_value(asset.browser_download_url);
                assets.emplace_back(std::move(a));
            }
            obj["assets"] = parser::json::json_value(std::move(assets));
            items.emplace_back(std::move(obj));
        }
        data["releases"] = parser::json::json_value(std::move(items));
        out = parser::json::json_value(std::move(data));
        return 0;
    }
    ModelScopeClient client;
    std::vector<ModelSummary> models;
    long long total = 0;
    if (!client.search(keyword, 10, models, total, error)) {
        error = "魔搭搜索失败：" + error;
        return 1;
    }
    parser::json::json_value::object_type data;
    data["query"] = parser::json::json_value(keyword);
    data["total_count"] = json_ll(total);
    parser::json::json_value::array_type items;
    for (const ModelSummary& m : models) {
        // 搜索响应缺 StorageSize 时用详情接口按仓库 id 补齐大小（失败保留 0，不阻断搜索）
        if (m.storage_size <= 0) {
            RemoteDetail detail;
            std::string detail_error;
            if (client.fetch_detail(m.id, detail, detail_error) && detail.storage_size > 0) {
                ModelSummary enriched = m;
                enriched.storage_size = detail.storage_size;
                items.emplace_back(summary_to_json(enriched));
                continue;
            }
        }
        items.emplace_back(summary_to_json(m));
    }
    data["models"] = parser::json::json_value(std::move(items));
    out = parser::json::json_value(std::move(data));
    return 0;
}

/// --search：魔搭搜索列模型（0.1 #6 的模型部分；字面量 llama 走 GitHub，属 T6）
/// --force（CLI 透传 token）绕过缓存强刷；命中缓存直接返回、不发网络请求（T3）
CommandResult do_search(const std::vector<std::string>& args) {
    std::vector<std::string> search_args = args;
    const bool force = search_cache_strip_force(search_args);
    if (search_args.size() != 1 || search_args[0].empty()) {
        return fail(1, "search 需要且仅需要一个模型名称关键字");
    }
    const std::string keyword = search_args[0];

    auto fetcher = [&keyword](std::string& out_data, std::string& out_error) -> int {
        parser::json::json_value data;
        const int code = do_search_fetch(keyword, data, out_error);
        if (code == 0) out_data = data.serialize();
        return code;
    };
    SearchCacheResult cached =
        search_cached(keyword, force, fs::temp_directory_path(), fetcher);
    if (cached.code != 0) {
        return fail(cached.code, cached.error);
    }
    try {
        return ok(parser::json::json_value::parse(cached.data));
    } catch (const std::exception&) {
        return fail(1, "搜索缓存数据损坏，请使用 --force 强刷");
    }
}

/// 变体清单缓存路径：%TEMP%/lingshu/variants/<repo 键>.json（与搜索缓存同纪律，命中 0 网络）
fs::path variants_cache_path(const std::string& repo_id) {
    return fs::temp_directory_path() / "lingshu" / "variants" /
           (search_cache_key(repo_id) + ".json");
}

/// --variants <repo_id>：只读列出同一仓库的 .gguf 量化变体（path/size/quant）
CommandResult do_variants(const std::vector<std::string>& args) {
    if (args.size() != 1 || args[0].empty()) {
        return fail(1, "variants 需要且仅需要一个模型仓库 id");
    }
    if (args[0] == "llama") {
        return fail(1, "llama 分支无魔搭量化变体（版本信息见设置页）");
    }
    std::string repo_id;
    std::string error;
    if (!resolve_repo_id(args[0], repo_id, error)) {
        return fail(1, error);
    }
    const fs::path cache_path = variants_cache_path(repo_id);
    std::string cached;
    if (search_cache_read(cache_path, cached)) {
        try {
            const parser::json::json_value parsed =
                parser::json::json_value::parse(cached);
            if (parsed.is_object() && parsed["variants"].is_array()) {
                return ok(parsed);
            }
        } catch (const std::exception&) {
            // 损坏缓存按 miss 处理，重新取数
        }
    }
    ModelScopeClient client;
    std::vector<RepoFile> files;
    if (!client.list_repo_files(repo_id, files, error)) {
        return fail(1, "获取量化变体清单失败：" + error);
    }
    const std::vector<ModelVariant> variants = variants_from_files(files);
    if (variants.empty()) {
        return fail(1, "魔搭仓库无 .gguf 量化变体: " + repo_id);
    }
    parser::json::json_value::object_type data;
    data["repo_id"] = parser::json::json_value(repo_id);
    parser::json::json_value::array_type items;
    for (const ModelVariant& variant : variants) {
        parser::json::json_value::object_type obj;
        obj["path"] = parser::json::json_value(variant.path);
        obj["size"] = json_ll(variant.size);
        obj["quant"] = parser::json::json_value(variant.quant);
        items.emplace_back(std::move(obj));
    }
    data["variants"] = parser::json::json_value(std::move(items));
    const CommandResult result = ok(parser::json::json_value(std::move(data)));
    std::string cache_error;
    search_cache_write(cache_path, result.data, cache_error);
    return result;
}

/// --install：按 0.4 三层策略把魔搭仓库下载到 config models/ 所指路径（0.1 #7 模型部分）
/// T10C：第二参数可选，指定单个 .gguf 量化变体路径；缺省行为与既有完全一致。
CommandResult do_install(const std::vector<std::string>& args, const fs::path& exe_dir,
                         const task::TaskProgressFn& progress) {
    // --install llama 的 --update 与四个后端开关由 CLI 以约定 token 经 args 透传，
    // 从末尾循环剥离：重复/冲突/未知尾部 token 一律退 2。
    std::vector<std::string> install_args = args;
    LlamaInstallTokens tokens;
    std::string token_error;
    if (!parse_llama_install_tokens(install_args, tokens, token_error)) {
        return fail(2, token_error);
    }
    const bool allow_update = tokens.allow_update;
    const LlamaBuildBackend backend = tokens.backend;
    if (install_args.empty() || install_args[0].empty() ||
        install_args.size() > 2) {
        return fail(1, "install 需要一个模型名称及可选的 1 个量化变体路径");
    }
    const std::string variant_path =
        install_args.size() == 2 ? install_args[1] : std::string();
    if (install_args.size() == 2 && variant_path.empty()) {
        return fail(1, "install 第二参数（量化变体路径）不能为空");
    }
    // 先做纯形态校验：非法变体路径不进入进度上报与下载流程
    if (!variant_path.empty() &&
        (!is_gguf_path(variant_path) || !is_safe_repo_path(variant_path))) {
        return fail(1, "非法量化变体路径（须为仓库内 .gguf 文件）：" + variant_path);
    }
    if (allow_update && install_args[0] != "llama") {
        return fail(2, "--update 只允许与 --install llama 同现");
    }
    if (tokens.backend_explicit && install_args[0] != "llama") {
        return fail(2, "后端开关只允许与 --install llama 同现");
    }
    if (install_args[0] == "llama") {
        if (!variant_path.empty()) {
            return fail(2, "量化变体参数只允许用于魔搭模型安装");
        }
        // 显式后端覆盖本次并写回 config 白名单键（走既有 write_config_pairs）。
        if (tokens.backend_explicit) {
            std::string config_error;
            const std::vector<std::pair<std::string, std::string>> pairs = {
                {"llama_backend", llama_backend_config_value(backend)}};
            if (!write_config_pairs(exe_dir, pairs, config_error)) {
                return fail(2, "写回 llama_backend 配置失败：" + config_error);
            }
        }
        LlamaInstallResult result;
        std::string error;
        task::BuildProgressFn on_build;
        task::DownloadProgressFn on_download;
        if (progress) {
            on_build = [progress](const task::BuildProgress& build) {
                task::TaskProgress update;
                update.has_build = true;
                update.build = build;
                progress(update);
            };
            on_download = [progress](const task::DownloadProgress& download) {
                task::TaskProgress update;
                update.has_download = true;
                update.download = download;
                progress(update);
            };
        }
        if (!install_llama(exe_dir, allow_update, result, error, on_build,
                           backend, on_download)) {
            return fail(1, "llama.cpp 安装失败：" + error);
        }
        parser::json::json_value::object_type data;
        data["source_dir"] = parser::json::json_value(result.source_dir);
        data["bin_dir"] = parser::json::json_value(result.bin_dir);
        data["cloned"] = parser::json::json_value(result.cloned);
        data["pulled"] = parser::json::json_value(result.pulled);
        data["built"] = parser::json::json_value(result.built);
        data["already_installed"] = parser::json::json_value(result.already_installed);
        data["version"] = parser::json::json_value(result.version);
        data["version_source"] = parser::json::json_value(result.version_source);
        data["backend"] = parser::json::json_value(llama_backend_config_value(backend));
        parser::json::json_value::array_type artifacts;
        for (const std::string& name : result.copied_artifacts) {
            artifacts.emplace_back(name);
        }
        data["copied_artifacts"] = parser::json::json_value(std::move(artifacts));
        data["git_log"] = parser::json::json_value(result.git_log);
        data["build_log"] = parser::json::json_value(result.build_log);
        return ok(parser::json::json_value(std::move(data)));
    }

    std::string repo_id;
    std::string error;
    if (!resolve_repo_id(install_args[0], repo_id, error)) {
        return fail(1, error);
    }

    const LingshuConfig cfg = load_config_with_auto_generate(exe_dir);
    std::string install_dir_utf8;
    if (!ModelScopeClient::resolve_install_dir(cfg.models_dir, repo_id, install_dir_utf8,
                                               error)) {
        return fail(1, "安装目录解析失败：" + error);
    }
    const fs::path install_dir = path_from_utf8(install_dir_utf8);

    ModelScopeClient client;
    std::vector<RepoFile> files;
    if (!client.list_repo_files(repo_id, files, error)) {
        return fail(1, "获取文件清单失败：" + error);
    }
    // 质量轮挂账项修复：全仓库落盘体积失控（单模型拉下全部量化变体约 2.7GB），
    // 按 .gguf + 根级小文件过滤；有变体时再收窄到该 .gguf + 根级元数据小文件。
    // resolve 进度只在全部校验通过后发出，非法或不存在变体不写进度文件。
    std::vector<std::string> skipped_files;
    if (!prepare_install_files(files, repo_id, variant_path, progress,
                               skipped_files, error)) {
        return fail(1, error);
    }
    // T4（C6）：模型下载进度经同一 TaskProgressFn 的 download 字段上报，
    // 与 --install llama 的 clone/pull 同构；阶段 resolve|fetch|verify。
    task::DownloadProgressFn emit_download;
    if (progress) {
        emit_download = [progress](const task::DownloadProgress& p) {
            task::TaskProgress update;
            update.has_download = true;
            update.download = p;
            progress(update);
        };
    }

    std::error_code ec;
    fs::create_directories(install_dir, ec);
    if (ec) {
        return fail(1, "创建安装目录失败（" + install_dir_utf8 + "）：" + ec.message());
    }

    long long bytes_total = 0;
    long long completed_bytes = 0;
    int redirects_total = 0;
    std::size_t files_done_count = 0;
    long long expected_hash_count = 0;
    long long verified_hash_count = 0;
    std::vector<fs::path> downloaded_paths;  // 本轮已写文件，失败时回滚删除
    for (const RepoFile& file : files) {
        // 本地路径 = 安装目录 / 仓库内相对路径（子目录按需创建）
        const fs::path local = install_dir / path_from_utf8(file.path);
        const fs::path parent = local.parent_path();
        if (!parent.empty()) {
            fs::create_directories(parent, ec);
            if (ec) {
                error = "创建子目录失败（" + to_utf8(parent) + "）：" + ec.message();
                break;
            }
        }
        FetchStats stats;
        const std::string url = ModelScopeClient::download_file_url(repo_id, file.path);
        if (emit_download) {
            emit_download(make_model_download_progress(
                repo_id, "fetch", files, static_cast<long long>(files_done_count),
                completed_bytes, file.path, 0, redirects_total, false));
        }
        DownloadBytesFn on_bytes;
        if (emit_download) {
            on_bytes = [&](long long received, long long, int redirects) {
                emit_download(make_model_download_progress(
                    repo_id, "fetch", files, static_cast<long long>(files_done_count),
                    completed_bytes, file.path, received, redirects_total + redirects, false));
            };
        }
        if (!client.download_to_file(url, local, file.sha256, stats, error, on_bytes)) {
            error = "下载 " + file.path + " 失败：" + error;
            break;
        }
        downloaded_paths.push_back(local);
        bytes_total += stats.written_bytes;
        completed_bytes += stats.written_bytes;
        redirects_total += stats.redirects;
        ++files_done_count;
        if (!file.sha256.empty()) {
            ++expected_hash_count;
            if (stats.hash_verified) {
                ++verified_hash_count;
            }
        }
        if (emit_download) {
            emit_download(make_model_download_progress(
                repo_id, "verify", files, static_cast<long long>(files_done_count),
                completed_bytes, file.path, 0, redirects_total, stats.hash_verified));
        }
        LOG_INFO("魔搭安装: {}/{} {} {} 字节{}（重定向 {} 次）",
                 repo_id, file.path, to_utf8(local), stats.written_bytes,
                 stats.hash_verified ? "，哈希已复核" : "", stats.redirects);
    }

    if (!error.empty()) {
        // 回滚：删除本轮已写文件；逐级删除其空父目录（fs::remove 只对空目录成功，
        // 天然不碰预存内容；路径前缀校验保证不越出安装目录）
        const std::string install_prefix = to_utf8(install_dir);
        std::vector<fs::path> empty_dirs;
        for (const fs::path& written : downloaded_paths) {
            fs::remove(written, ec);
            for (fs::path dir = written.parent_path(); !dir.empty(); dir = dir.parent_path()) {
                const std::string dir_utf8 = to_utf8(dir);
                if (dir_utf8.size() < install_prefix.size() ||
                    dir_utf8.compare(0, install_prefix.size(), install_prefix) != 0) {
                    break;  // 越出安装目录即停（防路径异常时上溯）
                }
                empty_dirs.push_back(dir);
            }
        }
        // 先删最深的目录
        std::sort(empty_dirs.begin(), empty_dirs.end(),
                  [](const fs::path& a, const fs::path& b) {
                      return to_utf8(a).size() > to_utf8(b).size();
                  });
        for (const fs::path& dir : empty_dirs) {
            fs::remove(dir, ec);  // 非空即失败，静默忽略
        }
        return fail(1, "安装失败：" + error);
    }

    if (emit_download) {
        emit_download(make_model_download_progress(
            repo_id, "verify", files, static_cast<long long>(files_done_count),
            completed_bytes, "", 0, redirects_total,
            expected_hash_count > 0 && verified_hash_count == expected_hash_count));
    }

    LOG_INFO("魔搭安装完成: {} 共 {} 个文件 {} 字节 -> {}（跳过 {} 个非模型文件）",
             repo_id, files.size(), bytes_total, install_dir_utf8, skipped_files.size());
    parser::json::json_value::object_type data;
    data["name"] = parser::json::json_value(repo_id);
    data["install_dir"] = parser::json::json_value(install_dir_utf8);
    data["files_total"] = json_ll(static_cast<long long>(files.size()));
    data["files_done"] = json_ll(static_cast<long long>(downloaded_paths.size()));
    data["bytes_total"] = json_ll(bytes_total);
    parser::json::json_value::array_type skipped_json;
    for (const std::string& path : skipped_files) {
        skipped_json.emplace_back(path);
    }
    data["skipped"] = parser::json::json_value(std::move(skipped_json));
    data["skipped_count"] = json_ll(static_cast<long long>(skipped_files.size()));
    if (!variant_path.empty()) {
        data["variant"] = parser::json::json_value(variant_path);
    }
    return ok(parser::json::json_value(std::move(data)));
}

} // namespace

CommandResult route_command(const std::string& cmd, const std::vector<std::string>& args,
                            const fs::path& exe_dir, ModelCache* cache,
                            const task::TaskProgressFn& progress) {
    if (cmd == "set") {
        return do_set(args, exe_dir);
    }
    if (cmd == "list") {
        return do_list(exe_dir, cache);
    }
    if (cmd == "show") {
        return do_show(args, exe_dir);
    }
    if (cmd == "search") {
        return do_search(args);
    }
    if (cmd == "install") {
        return do_install(args, exe_dir, progress);
    }
    if (cmd == "variants") {
        return do_variants(args);
    }
    if (cmd == "llama") {
        const LingshuConfig cfg = load_config(exe_dir);
        LlamaInstallInfo info;
        inspect_llama(exe_dir, info, cfg.llama_backend);
        parser::json::json_value::object_type data;
        data["installed"] = parser::json::json_value(info.installed);
        data["backend"] = parser::json::json_value(info.backend);
        data["version"] = parser::json::json_value(info.version);
        data["version_source"] = parser::json::json_value(info.version_source);
        data["source_dir"] = parser::json::json_value(info.source_dir);
        data["bin_dir"] = parser::json::json_value(info.bin_dir);
        data["built"] = parser::json::json_value(info.built);
        data["note"] = parser::json::json_value(info.build_note);
        return ok(parser::json::json_value(std::move(data)));
    }
    return fail(1, "未知命令: " + cmd);
}

} // namespace lingshu
