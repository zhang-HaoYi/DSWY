/**
 * @file model_config.h
 * @brief 每模型运行参数分目录读写（exe 旁 config/model/<发布者>/<模型名>/params.json，LM Studio 两级目录同构）
 *
 * T1 模型参数分目录迁移：运行参数键与资源预算键从 exe 旁 config.json 拆出，
 * 按模型落盘（路径经用户裁定多套一层 model）：
 *   两级名（发布者/模型）：exe_dir/config/model/<owner>/<name>/params.json
 *   裸  名（单段名）    ：exe_dir/config/model/<name>/params.json
 * 目录键口径与 commands/model_resolve.cpp 的 resolve_model_dir 对齐（同一
 * model_scope_client.cpp 的 model_dir_name 规则：含斜杠展开两级、裸名单级、
 * 空段与点点段一律判非法；畸形名返回空路径且不落盘）。
 *
 * 键面（11 键 = runtime_param_defaults() 的 9 个运行参数键 + 2 个资源预算键）：
 *   context_length / gpu_layers / thread_count / n_batch / mlock /
 *   offload_kv_to_gpu / flash_attn / kv_cache_type / cil_max_history /
 *   kv_cache_budget_bytes / context_budget_tokens
 * port、models_dir、外部四键与 v1 四键仍是 config.json 的键面，
 * 归属表见 docs/开发手册/examples/灵枢/config.md 第 1 节。
 *
 * 读侧：目录或 params.json 缺失一律返回内置默认值且不写盘；文件存在才解析，
 * 单键类型或值非法回默认并记告警，解析失败不抛不崩（C10）。
 * 写侧：自动创建目录，底稿为内置默认值（已有文件的键覆盖默认）再合并 k=v，
 * 原子写；键面外的键与非法值一律拒绝。同目录 README.md 的路径一并提供，
 * 内容回写由后续任务负责，本模块只提供路径与目录创建能力。
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * UTF-8 路径纪律同 lingshu_config.cpp：文本值经 path_text.h 的 to_utf8 /
 * path_from_utf8，不用 path::string() 取配置值。
 */
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace lingshu {

/// 模型名 -> 参数目录相对名（两级 "owner/name" 或裸名 "name"；
/// 空名、空段、点点段、多余斜杠等畸形名返回空串）
std::string model_params_relative_dir(const std::string& model_name);

/// 模型参数目录（exe_dir/config/model/<相对名>；畸形模型名返回空路径）
std::filesystem::path model_params_dir(const std::filesystem::path& exe_dir,
                                       const std::string& model_name);

/// 模型参数文件路径（参数目录 / params.json；畸形模型名返回空路径）
std::filesystem::path model_params_file(const std::filesystem::path& exe_dir,
                                        const std::string& model_name);

/// 与参数文件同目录的 README.md 路径（只给路径与目录创建能力，内容回写归后续任务）
std::filesystem::path model_readme_file(const std::filesystem::path& exe_dir,
                                        const std::string& model_name);

/// 参数键面判定：9 个运行参数键或 2 个资源预算键（本模块可读写的 11 键）
bool is_model_param_key(const std::string& key);

/**
 * @brief 读取某模型的运行参数与预算（只读不写）
 *
 * 目录或 params.json 缺失 -> 返回 11 键内置默认值（运行参数同
 * runtime_param_defaults()，预算两键为 0 = 不设限），不写盘、不记告警；
 * 文件存在时按键合并，单键类型或值非法回默认并记告警。
 * 模型名为空或畸形 -> 返回内置默认值（无模型上下文，调用方按
 * model_params_file 为空判断并注明默认值来源）。
 *
 * @param exe_dir exe 所在目录（参数目录的根）
 * @param model_name 模型名（裸名 / 发布者/模型 复合名）
 * @param warnings 读取期告警（类型错误 / 解析失败），只追加不清理
 */
std::map<std::string, std::string> load_model_params(
    const std::filesystem::path& exe_dir, const std::string& model_name,
    std::vector<std::string>& warnings);

/**
 * @brief 把 k=v 对写入该模型的 params.json（自动建目录 + 原子写）
 *
 * 键面只收 11 个模型参数键（is_model_param_key），键面外的键直接报错；
 * 形态校验复用 config 层 validate_config_value 口径（数值范围 / 开关 0-1 /
 * kv_cache_type 非空串 / 预算键正整数与 1048576 上限）。落盘内容 =
 * 内置默认值（已有文件的键覆盖默认）再合并本次 k=v，因此首次写入即写出完整键面。
 *
 * @param error 失败时写入人读原因（成功时清空）
 * @return true 成功
 */
bool write_model_params(const std::filesystem::path& exe_dir,
                        const std::string& model_name,
                        const std::vector<std::pair<std::string, std::string>>& kvs,
                        std::string& error);

} // namespace lingshu
