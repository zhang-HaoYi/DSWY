/**
 * @file runtime_params.h
 * @brief 运行参数键面、全局配置读取、每模型固定内参与 --set 合理性校验
 *
 * 运行参数键沿用 lm studio 命名口径（context_length / gpu_layers /
 * thread_count / n_batch / mlock / offload_kv_to_gpu / flash_attn / kv_cache_type），
 * 另有 cil 前端键 cil_max_history（T10b，前端最大对话轮数）；
 * 数值一律存为 JSON number（mlock 等布尔量用 0/1 表达）。
 * T1 分目录迁移：这些键按模型存放于 exe 旁 config/model/<模型>/params.json，
 * 读写实现见 config/model_config.h，config.json 不再是它们的来源。
 * 每模型固定内参由 gguf_parser 读元数据得到：ctx 训练上限与模型总层数；
 * 读不到（文件缺失/非 gguf/缺键）时给出缺省并标记来源，校验对缺键项跳过，
 * 不阻塞 --set。固定内参作为只读基准存在，不写入 config.json。
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace lingshu {

/// context_length 内置缺省（也是「未显式 --set」的哨兵值）
inline constexpr int kDefaultContextTokens = 4096;
/// 上下文 token 防御上限（与 build_server_extra_args 的 --ctx-size 取值区间一致）
inline constexpr int kMaxContextTokens = 1048576;
/// 字符预算对上下文 token 的倍率：UTF-8 中文偏保守估算（1 字约 3 字节、
/// 约 1~2 字/token，取 1.5 字节/token 的低端以免挤压生成余量）
inline constexpr int kHistoryBytesPerTokenNumerator = 3;
inline constexpr int kHistoryBytesPerTokenDenominator = 2;
/// cil 前端最大对话轮数缺省（每个对话窗口各自维护）
inline constexpr std::size_t kDefaultMaxHistoryTurns = 8;

/// 运行参数键 -> 内置缺省值（数值字符串，0/1 表达开关；T1 起属模型参数键面）
const std::map<std::string, std::string>& runtime_param_defaults();

/// 键是否在运行参数键面内（模型参数 11 键中的 9 个）
bool is_runtime_param_key(const std::string& key);

/**
 * @brief 读取某模型的运行参数现值（T1 起读 config/model/<模型>/params.json）
 *
 * 目录或 params.json 缺失一律回内置缺省且不写盘；文件存在时按键合并，
 * 单键类型或值非法回缺省并记告警。模型名为空或畸形时回内置缺省
 * （无模型上下文，调用方按 model_params_file 为空判断来源）。
 *
 * 实现委托 config/model_config.cpp 的 load_model_params（路径拼装与读侧
 * 唯一实现），本函数是 --show / --run 的读侧入口。
 *
 * @param exe_dir exe 所在目录（参数目录的根）
 * @param model_name 目标模型名（裸名 / 发布者/模型 复合名）
 * @param warnings 读取期告警，只追加不清理
 */
std::map<std::string, std::string> load_runtime_params(
    const std::filesystem::path& exe_dir, const std::string& model_name,
    std::vector<std::string>& warnings);

/// 每模型固定内参（由 gguf 元数据推导，兼作 --set 校验基准）
struct ModelFixedParams {
    std::string model;              ///< 用户给出的模型名
    std::string gguf;               ///< 实际解析的 gguf 文件名（空表示未解析到）
    std::string source;             ///< gguf / default / not_found
    int max_context_length = 0;     ///< ctx 训练上限（0 表示元数据缺失，校验跳过）
    int total_layers = 0;           ///< 模型总层数（0 表示元数据缺失，校验跳过）
    std::string note;               ///< 读取降级说明（可为空）
};

/// 从已解析出的确切模型目录读固定内参（两层目录形态也适用；空目录走降级路径）
ModelFixedParams inspect_model_fixed_params_in_dir(const std::string& model_name,
                                                    const std::filesystem::path& model_dir);

/// 校验一组 k=v 中涉及 ctx/gpu_layers 的值是否越过固定内参基准；
/// 返回 false 并写 error 表示拒绝（缺键项跳过校验，其他键由 config 层把关）
bool validate_runtime_params(const std::vector<std::pair<std::string, std::string>>& kvs,
                             const ModelFixedParams& fixed, std::string& error);

/**
 * @brief history 有效上下文 token 推导（纯函数，T10b）
 *
 * 优先级：params 中显式设置且 != 内置默认 4096 的 context_length >
 * gguf 元数据最大上下文 > 内置默认 4096。无法区分用户是否显式 set 4096 时，
 * 按用户裁定走 gguf 兜底。
 *
 * @param params 全局运行参数现值（含 context_length）
 * @param gguf_max_context_length gguf 元数据上限（0 = 缺失）
 */
inline int effective_context_tokens(const std::map<std::string, std::string>& params,
                                    int gguf_max_context_length) {
    int configured = 0;
    const auto it = params.find("context_length");
    if (it != params.end()) {
        try {
            std::size_t pos = 0;
            const long long parsed = std::stoll(it->second, &pos, 10);
            if (pos == it->second.size() && parsed > 0 &&
                parsed <= 2147483647LL) {
                configured = static_cast<int>(parsed);
            }
        } catch (...) {
            // 非法值忽略，走后续兜底
        }
    }
    if (configured > 0 && configured != kDefaultContextTokens) {
        return configured;
    }
    if (gguf_max_context_length > 0) {
        return gguf_max_context_length;
    }
    return kDefaultContextTokens;
}

/// 由上下文 token 数推导 history 字符（UTF-8 字节）预算，见顶部倍率注释
inline std::size_t history_char_budget(int context_tokens) {
    if (context_tokens <= 0) {
        context_tokens = kDefaultContextTokens;
    }
    return static_cast<std::size_t>(context_tokens) *
           static_cast<std::size_t>(kHistoryBytesPerTokenNumerator) /
           static_cast<std::size_t>(kHistoryBytesPerTokenDenominator);
}

/// 读取 cil_max_history（缺键/非法/<=0 回落 kDefaultMaxHistoryTurns）
inline std::size_t max_history_turns_from_params(
    const std::map<std::string, std::string>& params) {
    const auto it = params.find("cil_max_history");
    if (it == params.end()) {
        return kDefaultMaxHistoryTurns;
    }
    try {
        std::size_t pos = 0;
        const long long parsed = std::stoll(it->second, &pos, 10);
        if (pos == it->second.size() && parsed > 0) {
            return static_cast<std::size_t>(parsed);
        }
    } catch (...) {
        // 非法值回落默认
    }
    return kDefaultMaxHistoryTurns;
}

} // namespace lingshu
