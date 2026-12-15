/**
 * @file run_plan.h
 * @brief --run 会话的启动计划与纯函数件（T7）
 *
 * 分层口径（方案 §6 T7）：
 *   - 本头只放**值与纯函数**：运行参数键 -> llama-server argv 的映射、用户输入
 *     分类、SSE 增量解析、端口选择、模型目录/权重文件定位。除端口探测与目录
 *     读取外不产生任何副作用，全部可在 CTest 里直接钉住（不拉进程、不读 stdin）。
 *   - 进程拉起 / 闸门记账 / 注册表登记 / 停机收尾全部在 roles/role_run.cpp，
 *     本头不包含 comm::llama 的进程类型，也不包含 resource_gate / run_registry。
 *
 * 端口纪律（C6）：8765 是用户自有实例端口，任何情况下都不 bind、不探测、
 * 不写停止逻辑；pick_llama_port 显式拒绝它（返回 0，由上层报错退出 3）。
 */

#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace lingshu {

/// 保留端口：用户自有 llama 实例（C6，绝对不许占用/探测/杀）
inline constexpr int kReservedLlamaPort = 8765;

/// 自动选端口的起点（避开 8765 与 8080 常见默认端口）
inline constexpr int kFirstAutoLlamaPort = 8081;

/// --run 的启动计划（不持有进程，只承载已解析出的事实）
struct RunLaunchPlan {
    std::string model;                    ///< 用户给出的模型名
    std::filesystem::path model_dir;      ///< 定位到的模型目录（存在时才继续）
    std::string gguf_path;                ///< 权重文件绝对路径（UTF-8）
    int llama_port = 0;                   ///< 将为 llama-server 分配的端口（0 = 失败）
    std::vector<std::string> extra_args;  ///< 透传给 llama-server 的尾部参数
};

/// 用户一行输入的分类结果
enum class UserLineKind {
    prompt,  ///< 普通文本：作为本轮 prompt 提交
    quit,    ///< exit / quit / /bye：退出会话
    ignore,  ///< 空行或纯空白：忽略，继续等输入
};

/**
 * @brief 8 个运行参数键 -> llama-server 尾部 argv（稳定顺序、非法值跳过）
 *
 * 映射（键 -> 开关）与依据：
 *   context_length    -> --ctx-size N          取 (0, 1048576]
 *   gpu_layers        -> --n-gpu-layers N      取 [-1, 1024]；-1（全部卸载）映射为
 *                        999（llama.cpp 社区惯用写法，按实际层数截断）
 *   thread_count      -> --threads N           取 [1, 1024]
 *   n_batch           -> --batch-size N        取 [1, 65536]
 *   mlock             -> --mlock               "1" 加标志，"0" 不加
 *   offload_kv_to_gpu -> --no-kv-offload       "0" 加（主线默认已开启 KV offload，
 *                                              故 "1" 无需显式正开关）
 *   flash_attn        -> --flash-attn          "1" 加标志，"0" 不加（默认关闭）
 *   kv_cache_type     -> --cache-type-k/-v T   白名单 f16/bf16/f32/q8_0/q4_0/
 *                                              q4_1/q5_0/q5_1
 *
 * 不确定性（质量轮复核项）：开关名取自 llama.cpp 主线（`--ctx-size` /
 * `--n-gpu-layers` / `--threads` / `--batch-size` / `--mlock` / `--no-kv-offload`
 * / `--flash-attn` / `--cache-type-k|v`）。本机 `llama-server.exe --help` 因缺
 * 依赖 DLL（ggml/llama 等不在 bin/）无法执行、impl.dll 字符串也搜不到这些 arg
 * 表，故无法实证；取值越界或非数字一律**跳过该键**（不产生半截参数），
 * 校验责任在 --set / 闸门侧。
 *
 * T4 上下文预算（context_budget_tokens > 0）：只对 --ctx-size 做上限钳制，
 * 不新增 argv 项、不改变任何参数的位置与顺序；预算 0（默认）等价于既有行为。
 * 上下文预算不拒绝加载，KV 预算的硬拒绝由资源闸门 evaluate 裁决。
 */
std::vector<std::string> build_server_extra_args(
    const std::map<std::string, std::string>& params, int context_budget_tokens = 0);

/**
 * @brief ctx 取值口径（C2 同源）：取 params 中显式且合法的 context_length
 *
 * 合法区间与 build_server_extra_args 下发 --ctx-size 的区间一致：整数且落在
 * [1, 1048576]，缺键、空串、非数字、越界一律返回 false（out 不写）。
 * build_server_extra_args 据此决定是否下发 --ctx-size，资源闸门
 * predict_requirement 据此取估算 ctx——两侧共用本函数，保证闸门估算与实际
 * 下发的 --ctx-size 同值同源；missing 时闸门回落内置缺省 4096（与 llama-server
 * 缺省一致），绝不走 effective_context_tokens 的 4096 哨兵回落 gguf 上限路径。
 */
bool explicit_context_tokens(const std::map<std::string, std::string>& params,
                             long long& out);

/**
 * @brief 分类一行用户输入（去首尾空白 + 大小写不敏感）
 * @details exit / quit / /bye -> quit；空串与纯空白 -> ignore；其余 -> prompt。
 */
UserLineKind classify_user_line(const std::string& line);

/// 从 SSE data 载荷解析出的增量
struct StreamDelta {
    std::string content;            ///< choices[0].delta.content 增量（缺失/非字符串时为空）
    std::string reasoning_content;  ///< choices[0].delta.reasoning_content（思考文字，默认不显示）
    bool stop = false;              ///< finish_reason 非空表示本轮生成结束
};

/**
 * @brief 从 llama-server /v1/chat/completions 的 SSE data 载荷取增量与结束标志
 *
 * 期望形态 {"choices":[{"delta":{"content":"你","reasoning_content":"..."},
 * "finish_reason":null}]}。content 与 reasoning_content 分开取，避免思考文字混进正文；
 * finish_reason 非空时 stop=true（P99 测试用）。[DONE] 这类非 JSON 载荷、空串、
 * choices 缺失或空数组一律返回空增量，不抛异常：parse 失败返回 null，
 * 类型不符/越界抛错由本函数 try/catch 兜住。
 */
StreamDelta extract_stream_delta(const std::string& event_json);

/**
 * @brief 端口选择
 * @param preferred CLI 给的端口；0 表示未给
 * @return 可用端口；0 表示无法分配（8765 显式拒绝 / 越界 / 自动段全被占用）
 *
 * 语义：preferred 为 1..65535 且不是 8765 时原样返回（不做 bind 试探，避免
 * 抢占用户即将使用的端口）；preferred 为 0 时从 8081 起逐个 bind 试探，只做
 * 一次 bind/close 立即释放，跳过 8765。
 */
int pick_llama_port(int preferred);

/// 端口是否可 bind（127.0.0.1；单次 bind/close，立即释放）；8765 直接返回 false
bool is_port_bindable(int port);

/// 进程内初始化一次 Winsock（CC3：流式 socket 与 bind 探测都需要）
bool ensure_socket_layer();

/**
 * @brief 与后端同一口径定位已安装模型目录（只读文件系统）
 *
 * 实现唯一落在 commands/model_resolve.cpp 的 resolve_model_dir()（T8 归一），
 * 本函数只是保留历史名字的转发壳，与下列两处逐分支等价：
 *   - examples/灵枢/src/resource/resource_api.cpp 的 resolve_model_dir
 *   - examples/灵枢/src/commands/command_router.cpp 的 resolve_installed_model_dir
 * 语义：直连命中即用；裸名（不含 '/'）再用两层清单按复合名/裸名兜底；
 * 都不中返回候选路径（由调用方判存在性并报「模型未找到」）。
 */
std::filesystem::path resolve_run_model_dir(const std::string& model_name,
                                            const std::string& models_dir_utf8);

/**
 * @brief 在模型目录里挑权重 gguf（返回 UTF-8 绝对路径；没有则空串）
 *
 * 多个候选时按文件名排序后优先非 `mmproj*`（多模态投影文件不是权重本体）。
 * @param only_mmproj 可选出参：为 true 表示「目录里只有 mmproj-*.gguf、没有主权重」，
 *        此时返回空串，调用方应给出明确原因而不是把视觉投影文件当权重拉起。
 */
std::string find_weight_gguf(const std::filesystem::path& model_dir,
                             bool* only_mmproj = nullptr);

/**
 * @brief 组装启动计划（定位目录 + 挑 gguf + 选端口 + 参数映射）
 * @param exit_code 失败时的退出码（0 = 成功；1 = 模型/gguf 未找到；3 = 端口分配失败）
 * @param error 失败时的人读原因（中文）
 * @details 只读文件系统与一次 bind 探测，不产生持久副作用。
 */
RunLaunchPlan build_run_launch_plan(const std::string& model_name,
                                    const std::string& models_dir_utf8,
                                    const std::map<std::string, std::string>& params,
                                    int preferred_port, int& exit_code, std::string& error,
                                    int context_budget_tokens = 0);

}  // namespace lingshu
