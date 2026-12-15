/**
 * @file run_plan.cpp
 * @brief --run 启动计划与纯函数件实现（T7）
 *
 * 全部输出/失败原因走返回字符串，不打印、不走 MES（C4：退出路径与交互输出
 * 一律由 role_run.cpp 用 std::cout/std::cerr 落地）。本 TU 只做值计算与
 * 只读文件系统访问，端口探测是唯一的 socket 副作用（单次 bind/close）。
 */

#include "commands/run_plan.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "commands/model_inventory.h"
#include "commands/model_resolve.h"
#include "config/path_text.h"
#include "parser/json/json_value.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace lingshu {
namespace {

/// 严格整数解析（空串/非数字/带尾随字符均失败）
bool parse_int(const std::string& text, long long& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || end == nullptr || *end != '\0') return false;
    out = value;
    return true;
}

/// 取参数值（缺键或空串给 fallback）
std::string param_or(const std::map<std::string, std::string>& params,
                     const std::string& key, const std::string& fallback) {
    auto it = params.find(key);
    return it == params.end() || it->second.empty() ? fallback : it->second;
}

/// 数值型键 -> 单个 argv 值（越界/非数字返回 false，调用方跳过该键）
bool numeric_in_range(const std::map<std::string, std::string>& params,
                      const std::string& key, long long low, long long high,
                      long long& out) {
    const std::string text = param_or(params, key, "");
    if (text.empty()) return false;
    long long value = 0;
    if (!parse_int(text, value)) return false;
    if (value < low || value > high) return false;
    out = value;
    return true;
}

/// 0/1 布尔键判定：只有 "1" 才算开启，"0"/空/非法一律关闭
bool flag_on(const std::map<std::string, std::string>& params, const std::string& key) {
    return param_or(params, key, "0") == "1";
}

/// KV 缓存量化类型白名单（与 llama.cpp 支持的 cache type 对齐）
bool is_valid_cache_type(const std::string& text) {
    static const char* kAllowed[] = {"f16", "bf16", "f32", "q8_0", "q4_0", "q4_1", "q5_0", "q5_1"};
    for (const char* item : kAllowed) {
        if (text == item) return true;
    }
    return false;
}

/// 去掉首尾空白（含 \r，Windows 换行残留）
std::string trim(const std::string& text) {
    std::string::size_type begin = 0;
    std::string::size_type end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) --end;
    return text.substr(begin, end - begin);
}

/// ASCII 小写化（只处理 A-Z，避免 locale 参与）
std::string ascii_lower(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

void add_arg(std::vector<std::string>& argv, const std::string& flag,
             const std::string& value) {
    argv.push_back(flag);
    argv.push_back(value);
}

}  // namespace

bool explicit_context_tokens(const std::map<std::string, std::string>& params,
                             long long& out) {
    // 与 --ctx-size 下发区间逐字对齐：闸门估算与实际 argv 同值同源（C2）
    return numeric_in_range(params, "context_length", 1, 1048576, out);
}

std::vector<std::string> build_server_extra_args(
    const std::map<std::string, std::string>& params, int context_budget_tokens) {
    std::vector<std::string> argv;
    argv.reserve(16);

    // 顺序固定为 ctx -> gpu_layers -> threads -> batch -> mlock -> kv offload
    // -> flash attn -> kv cache type（与 runtime_param_defaults 的键面顺序一致，
    // 便于测试按位置断言）
    long long value = 0;

    if (explicit_context_tokens(params, value)) {
        // T4 上下文预算：只做上限钳制、不拒绝（与 KV 预算的硬拒绝互为正交）。
        // 钳制必须发生在 add_arg 之前且不新增 argv 项，保证 --ctx-size 仍在首个
        // 位置、整体顺序与无预算时逐项一致。预算 0 表示不设限，等价于既有行为。
        if (context_budget_tokens > 0 && value > context_budget_tokens) {
            value = context_budget_tokens;
        }
        add_arg(argv, "--ctx-size", std::to_string(value));
    }

    // gpu_layers：-1 表示全部卸载，llama.cpp 侧用远超总层数的整数表达
    if (numeric_in_range(params, "gpu_layers", -1, 1024, value)) {
        add_arg(argv, "--n-gpu-layers", std::to_string(value < 0 ? 999LL : value));
    }

    if (numeric_in_range(params, "thread_count", 1, 1024, value)) {
        add_arg(argv, "--threads", std::to_string(value));
    }

    if (numeric_in_range(params, "n_batch", 1, 65536, value)) {
        add_arg(argv, "--batch-size", std::to_string(value));
    }

    if (flag_on(params, "mlock")) {
        argv.push_back("--mlock");
    }

    // 主线 llama-server 默认把 KV 缓存放 GPU；offload_kv_to_gpu=0 时才需要
    // 显式关闭（--no-kv-offload）。
    if (param_or(params, "offload_kv_to_gpu", "1") == "0") {
        argv.push_back("--no-kv-offload");
    }

    if (flag_on(params, "flash_attn")) {
        argv.push_back("--flash-attn");
    }

    const std::string cache_type = param_or(params, "kv_cache_type", "f16");
    if (is_valid_cache_type(cache_type)) {
        add_arg(argv, "--cache-type-k", cache_type);
        add_arg(argv, "--cache-type-v", cache_type);
    }

    return argv;
}

UserLineKind classify_user_line(const std::string& line) {
    const std::string trimmed = trim(line);
    if (trimmed.empty()) {
        return UserLineKind::ignore;
    }
    const std::string lowered = ascii_lower(trimmed);
    if (lowered == "exit" || lowered == "quit" || lowered == "/bye") {
        return UserLineKind::quit;
    }
    return UserLineKind::prompt;
}

StreamDelta extract_stream_delta(const std::string& event_json) {
    StreamDelta delta;
    const std::string trimmed = trim(event_json);
    if (trimmed.empty()) return delta;
    // SSE 注释/心跳与终止哨兵不是 JSON 对象，直接按空增量处理
    if (trimmed == "[DONE]" || trimmed[0] != '{') return delta;

    try {
        const parser::json::json_value root = parser::json::json_value::parse(trimmed);
        if (!root.is_object()) return delta;
        const parser::json::json_value& choices = root["choices"];
        if (!choices.is_array() || choices.size() == 0) return delta;
        const parser::json::json_value& first = choices[0];
        if (!first.is_object()) return delta;

        const parser::json::json_value& delta_obj = first["delta"];
        if (delta_obj.is_object()) {
            const parser::json::json_value& content = delta_obj["content"];
            if (content.is_string()) {
                delta.content = content.as_string();
            }
            const parser::json::json_value& reasoning = delta_obj["reasoning_content"];
            if (reasoning.is_string()) {
                delta.reasoning_content = reasoning.as_string();
            }
        }
        // finish_reason 非空（字符串）表示本轮生成结束；null/缺失表示仍在流式输出
        const parser::json::json_value& finish = first["finish_reason"];
        if (finish.is_string() && !finish.as_string().empty()) {
            delta.stop = true;
        }
    } catch (const std::exception&) {
        // 半截事件/非法 JSON：返回空增量，绝不让异常逃出（C4 退出路径）
        return StreamDelta{};
    } catch (...) {
        return StreamDelta{};
    }
    return delta;
}

bool ensure_socket_layer() {
#ifdef _WIN32
    static const bool ready = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ready;
#else
    return true;
#endif
}

bool is_port_bindable(int port) {
    if (port < 1 || port > 65535) return false;
    if (port == kReservedLlamaPort) return false;  // C6：保留端口不动
    if (!ensure_socket_layer()) return false;

#ifdef _WIN32
    const SOCKET fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET) return false;
#else
    const int fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return false;
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<unsigned short>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    bool ok = false;
#ifdef _WIN32
    ok = ::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
    ::closesocket(fd);
#else
    ok = ::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0;
    ::close(fd);
#endif
    return ok;
}

int pick_llama_port(int preferred) {
    // 显式给了端口：只做范围与保留端口校验，不 bind 试探（避免抢占）
    if (preferred != 0) {
        if (preferred < 1 || preferred > 65535) return 0;
        if (preferred == kReservedLlamaPort) return 0;  // C6：8765 一律拒绝
        return preferred;
    }
    // 未给：从 8081 起逐段探测，跳过 8765
    for (int port = kFirstAutoLlamaPort; port <= 65535; ++port) {
        if (port == kReservedLlamaPort) continue;
        if (is_port_bindable(port)) return port;
    }
    return 0;
}

fs::path resolve_run_model_dir(const std::string& model_name,
                               const std::string& models_dir_utf8) {
    // 口径唯一实现见 commands/model_resolve.cpp（T8 归一：--run、/api/resource/query、
    // 业务命令三处共用同一函数，逐分支等价）。本函数只是保留历史名字的转发壳。
    return resolve_model_dir(models_dir_utf8, model_name);
}

std::string find_weight_gguf(const fs::path& model_dir, bool* only_mmproj) {
    if (only_mmproj != nullptr) *only_mmproj = false;
    std::error_code ec;
    if (!fs::is_directory(model_dir, ec) || ec) return std::string();

    std::vector<std::string> candidates;
    for (const auto& item : fs::directory_iterator(model_dir, ec)) {
        if (ec) break;
        std::error_code file_ec;
        if (!item.is_regular_file(file_ec) || file_ec) continue;
        const std::string name = to_utf8(item.path().filename());
        if (!is_model_file_name(name)) continue;
        candidates.push_back(to_utf8(item.path()));
    }
    if (candidates.empty()) return std::string();

    std::sort(candidates.begin(), candidates.end());
    // 优先非 mmproj*（多模态投影文件不是权重本体）
    for (const std::string& path : candidates) {
        const std::string name = to_utf8(path_from_utf8(path).filename());
        if (ascii_lower(name).rfind("mmproj", 0) != 0) return path;
    }
    // 只有 mmproj：绝不把视觉投影文件当主权重返回（T7 质量轮遗留项）。
    // 由上层给出明确原因（缺主权重 .gguf），退出码同「没有权重文件」。
    if (only_mmproj != nullptr) *only_mmproj = true;
    return std::string();
}

RunLaunchPlan build_run_launch_plan(const std::string& model_name,
                                    const std::string& models_dir_utf8,
                                    const std::map<std::string, std::string>& params,
                                    int preferred_port, int& exit_code, std::string& error,
                                    int context_budget_tokens) {
    RunLaunchPlan plan;
    error.clear();
    exit_code = 0;
    plan.model = model_name;

    plan.model_dir = resolve_run_model_dir(model_name, models_dir_utf8);
    std::error_code ec;
    if (plan.model_dir.empty() || !fs::is_directory(plan.model_dir, ec) || ec) {
        error = "模型未找到：" + model_name + "（模型目录：" + models_dir_utf8 + "）";
        exit_code = 1;
        return plan;
    }

    bool only_mmproj = false;
    plan.gguf_path = find_weight_gguf(plan.model_dir, &only_mmproj);
    if (plan.gguf_path.empty()) {
        if (only_mmproj) {
            // 只有 mmproj-*.gguf：视觉投影不是主权重，拉起必然失败，明确报原因。
            error = "该模型目录只找到视觉投影文件（mmproj），缺少主权重 .gguf：" +
                    to_utf8(plan.model_dir);
        } else {
            error = "模型目录内没有 .gguf 权重文件：" + to_utf8(plan.model_dir);
        }
        exit_code = 1;
        return plan;
    }

    plan.llama_port = pick_llama_port(preferred_port);
    if (plan.llama_port == 0) {
        if (preferred_port == kReservedLlamaPort) {
            error = "端口 8765 为保留端口（用户自有 llama 实例），禁止 --run 使用";
            exit_code = 2;  // 参数类错误
        } else if (preferred_port != 0) {
            error = "端口非法：" + std::to_string(preferred_port) + "（合法范围 1-65535）";
            exit_code = 2;
        } else {
            error = "无法分配本地空闲端口（" + std::to_string(kFirstAutoLlamaPort) + " 起探测全被占用）";
            exit_code = 3;
        }
        return plan;
    }

    plan.extra_args = build_server_extra_args(params, context_budget_tokens);
    return plan;
}

}  // namespace lingshu
