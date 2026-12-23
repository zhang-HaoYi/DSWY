/**
 * @file lingshu_config.h
 * @brief config.json 读写：三档优先级、首次自动生成、键白名单、原子写（方案 0.3-3 + T9 裁定）
 *
 * 键面（T9 裁定 + T4 运行参数键扩展，README 由 T8 同步）：
 *   port       整数 1-65535    后端 HTTP 端口（默认 8765）
 *   models_dir 字符串（UTF-8）  模型目录，相对值按 exe 目录解析（默认 exe 旁 models）
 *   models     models_dir 的读取别名（同义互认）；写入侧一律归一为 models_dir。
 *              这是 T9 用户裁定的行为变更：旧 T4 口径只有 models 键，且用户实测
 *              误写 models_dir 后 --list 不生效，故两键归一。
 * 写入白名单（T3 后端扩展后，共 11 键）：port、models_dir（models 别名归一）、
 * llama_backend（auto|cuda|rocm|vk|cpu，默认 auto）、外部四键与 v1 四键可写；
 * 运行参数键与资源预算键（共 11 键）已按模型拆到
 * exe 旁 config/model/<模型>/params.json，本文件不再接受（报错提示带 model= 走
 * config/model_config.cpp）。白名单外键报错退 1，不再静默写废键（T9 裁定）。
 * 已有文件中既有的其他键在合并写时原样保留。
 *
 * 运行参数键（T4，仿 lm studio 命名，数值一律 JSON number，布尔量用 0/1）。
 * T1 起这些键按模型存放于 config/model/<模型>/params.json（键面与读写见
 * config/model_config.h），config.json 中的历史值一律不再生效，只记告警：
 *   context_length     整数 > 0     生成上下文长度（默认 4096）
 *   gpu_layers         整数 >= -1   GPU 卸载层数，-1 表示全部（默认 -1）
 *   thread_count       整数 > 0     CPU 线程池大小（默认 4）
 *   n_batch            整数 > 0     批处理大小（默认 512）
 *   mlock              0 或 1       锁定模型内存（默认 0）
 *   offload_kv_to_gpu  0 或 1       KV 缓存驻留 GPU（默认 1）
 *   flash_attn         0 或 1       Flash Attention（默认 0）
 *   kv_cache_type      非空字符串   KV 缓存量化类型（默认 f16）
 *   cil_max_history    整数 > 0     cil 前端每对话窗最大历史轮数（默认 8）
 * 这些键的缺省值同时供 --show 展示；每模型固定内参由 gguf 元数据推导，
 * 仅作 --set 合理性校验基准，不写入任何配置文件。
 *
 * T4 资源预算键（T1 起同属模型参数键面，主来源 config/model/<模型>/params.json，
 * 写入必须带 model=；config.json 中的历史值降级为后端全局兜底，仍可读不再可写）：
 *   kv_cache_budget_bytes  正整数（字节）  KV 缓存字节预算（默认 0 不限，允许 > 2GiB）
 *   context_budget_tokens  正整数（token） 上下文 token 预算（默认 0 不限，<= 1048576）
 *
 * T5 v1 API 键（布尔量用 0/1，ttl 为非负整数秒）：
 *   jit          0 或 1       未加载模型时按需拉起（默认 1；0 仅转发已加载）
 *   model_ttl    整数 >= 0    模型空闲卸载秒数（默认 0 不卸载）
 *   cache_ttl    整数 >= 0    非流式响应缓存秒数（默认 0 不缓存）
 *   v1_auth      0 或 1       /lingshu/v1/* 是否需 Bearer ctl token（默认 0）
 *
 * 三档优先级：命令行显式值（--port / --set 结果）> config.json > 内置默认。
 * 首次自动生成（T9 推翻 T4 缺省不生成）：load_config 仍只读不写；缺省文件的
 * 自动生成分离为 ensure_default_config，由 --server 启动路径与业务命令路径
 * 首次执行时触发；已有文件哪怕损坏也不自动重写（修复语义只走 --set）。
 * 解析失败回默认：损坏 JSON 不抛出、不崩（C10），记入 warnings 由调用方输出。
 * 原子写：先写 config.json.tmp 再 rename 覆盖，读者不会看到半截文件。
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace lingshu {

/// 配置快照（load_config 的返回值）
struct LingshuConfig {
    int port = 8765;              ///< 内置默认端口（config.json 缺 port 时生效）
    std::string models_dir;       ///< 模型目录（UTF-8 绝对路径）
    std::string llama_backend = "auto";  ///< 活动 llama 后端：auto|cuda|rocm|vk|cpu（默认 auto）
    bool from_file = false;       ///< 是否成功读到 config.json
    std::vector<std::string> warnings;  ///< 读取期告警（类型错误/未知键/解析失败）

    // T3 外部内存调控键（默认关闭 / 空地址 / 2000ms / 空回调 token）
    bool external_memory_control = false;       ///< 外部内存调控总开关
    std::string external_memory_base_url;       ///< 外部调控基础地址（非空字符串）
    int external_memory_timeout_ms = 2000;      ///< 外部调控 HTTP 超时（毫秒，正整数）
    std::string external_callback_token;        ///< 外部回调灵枢时的令牌（非空字符串）

    // T4 资源预算键（0 = 该项不设限；两键互为正交，见 resource_gate.h 三步串行）
    // T1 起主来源是 config/model/<模型>/params.json；本结构的值由 config.json 读入，
    // 只作后端无模型上下文时的全局兜底（v1 jit 拉起按模型目录优先）
    std::uint64_t kv_cache_budget_bytes = 0;    ///< KV cache 字节预算（超限硬拒绝）
    int context_budget_tokens = 0;              ///< 上下文 token 预算（超限钳制不拒绝）

    // T5 v1 API 键（jit 默认开；两个 ttl 单位为秒，0 表示不启用；v1_auth 默认 false 匿名可访）
    bool jit = true;                            ///< 未加载模型时按需拉起（false 仅转发已加载）
    int model_ttl = 0;                          ///< 模型空闲卸载秒数（0 表示不自动卸载）
    int cache_ttl = 0;                          ///< 非流式响应缓存秒数（0 表示不缓存）
    bool v1_auth = false;                       ///< /lingshu/v1/* 是否需 Bearer ctl token
};

/// T3 外部内存调控键表（--show 键表可见；与 lingshu_config.cpp 写入白名单同源）
std::vector<std::string> external_config_keys();

/// T4 资源预算键表（两项；形态校验与 --show 键表共用）
std::vector<std::string> budget_config_keys();

/// 资源预算键判定（T1 起属模型参数键面：写入走 config/model/<模型>/params.json，
/// config.json 里既有的预算键只作 server 端全局兜底，不再可写）
bool is_budget_config_key(const std::string& key);

/// T5 v1 API 键表（jit/model_ttl/cache_ttl/v1_auth；写入白名单/校验共用）
std::vector<std::string> v1_config_keys();

/// config.json 路径（exe 目录 / config.json）
std::filesystem::path config_file_path(const std::filesystem::path& exe_dir);

/// 一次性读入文本文件（失败返回 false，error 给原因）；
/// config.json 与每模型 params.json 共用（UTF-8 字节原样读入）
bool read_text_file(const std::filesystem::path& path, std::string& out,
                    std::string& error);

/**
 * @brief 键值形态校验（运行参数键 / 预算键 / 外部键 / v1 键统一口径）
 *
 * 数值键按各自范围判定（context_length 等正整数、gpu_layers >= -1、
 * 开关键限 0/1、kv_cache_type 非空串、预算键正整数且 ctx 预算不超 1048576、
 * 外部与 v1 键按各自形态）。config.json 写入与每模型 params.json 写入共用
 * 同一校验，避免两处口径漂移。
 *
 * @param error 失败时写入人读原因（成功时不清空，由调用方管理）
 * @return true 通过
 */
bool validate_config_value(const std::string& key, const std::string& text,
                           std::string& error);

/**
 * @brief 原子写文本文件（先写 <path>.tmp 再 rename 覆盖，读者不见半截文件）
 *
 * config.json 与每模型 params.json 共用；目标目录不存在时返回失败，
 * 由调用方先建目录（params.json 走 write_model_params 的自动建目录）。
 *
 * @param error 失败时写入人读原因（成功时清空）
 * @return true 成功
 */
bool atomic_write_text_file(const std::filesystem::path& path,
                            const std::string& serialized, std::string& error);

/**
 * @brief 读取配置（只读不写；文件缺失或损坏一律回默认，绝不生成文件）
 *
 * 键归一（T9）：models_dir 与 models 同义互认，两键同现时以 models_dir 为准并记告警。
 * 自动生成不在本函数：首次生成由 ensure_default_config 在指定角色路径触发。
 *
 * @param exe_dir exe 所在目录（相对键按它解析）
 */
LingshuConfig load_config(const std::filesystem::path& exe_dir);

/**
 * @brief 首次运行自动生成默认 config.json（T9 裁定，推翻 T4 缺省不生成）
 *
 * 生成点：需要读 config 的 --server 启动路径与业务命令路径首次执行时调用；
 * --help / 无参探活命中等不落盘路径不调用。已有文件（哪怕损坏）一律不重写，
 * 只在文件缺失时生成含 port 与 models_dir 默认值的配置（原子写）。
 *
 * @param error 失败时写入人读原因（成功或无需生成时清空）
 * @return true 配置就绪（已存在或生成成功）；false 生成失败（可继续用默认值）
 */
bool ensure_default_config(const std::filesystem::path& exe_dir, std::string& error);

/**
 * @brief 端口三档取值：cli_port > 0 用 cli_port，否则 cfg.port（其默认即 8765）
 *
 * cfg.port 保证已在 1-65535（load_config 越界回默认），故本函数不再夹逼。
 */
int resolve_port(int cli_port, const LingshuConfig& cfg);

/**
 * @brief 把 k=v 对合并写入 config.json（原子写；文件不存在则创建）
 *
 * 键白名单（T3 后端扩展后，共 11 键）：port、models_dir、llama_backend、外部四键与
 * v1 四键可写；models 作为别名归一写入为 models_dir；白名单外键直接报错
 * （error 列出合法键名），不再静默写废键。运行参数键与资源预算键一律不写入
 * 本文件：命中即报错并提示带 model= 写入 config/model/<模型>/params.json
 * （见 config/model_config.h；预算大值的 stoll + double 口径也随键迁到那边）。
 * 类型口径：port、外部数值键与 v1 键存为 JSON number；models_dir 与外部
 * 字符串键存为 UTF-8 字符串。底稿读取时把既有 models 键归一为 models_dir
 * （models_dir 已存在则不动）；其余既有键原样保留。已有文件损坏时以空对象为底
 * 重写（修复语义）。
 *
 * @param error 失败时写入人读原因（成功时清空）
 * @return true 成功
 */
bool write_config_pairs(const std::filesystem::path& exe_dir,
                        const std::vector<std::pair<std::string, std::string>>& kvs,
                        std::string& error);

} // namespace lingshu
