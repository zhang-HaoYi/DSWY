/**
 * @file frontend_protocol.h
 * @brief 前端协议辅助层（方案 0.2 探活/转发 + 0.1 退出码映射的纯函数与 I/O 接缝）
 *
 * 本层只做协议搬运，不含任何业务判断（约束 C1）：探活 GET /health、重入自身
 * --server、POST /api/command 组装与响应解析。纯函数以 inline 提供，单测可
 * 不依赖网络/进程直接钉住端口口径、请求体组装、响应解析与退出码映射。
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 * 退出路径只用 std::cout/std::cerr（约束 C2），本头不引入 MES。
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "parser/json/json_value.h"

namespace lingshu {

/**
 * @brief 探活目标端口口径（方案 0.2：ctl 端口 > config 端口 > 默认 8765）
 *
 * 纯函数，供单测直接钉住前端启动器/转发两路共用的端口选择逻辑，不含任何 I/O。
 * @param ctl_valid ctl 文件是否读到有效端口字段
 * @param ctl_port  ctl 端口（仅 ctl_valid 为真时有效）
 * @param config_port 配置端口（load_config 缺省已给 8765）
 */
inline uint16_t launcher_resolve_port(bool ctl_valid, uint16_t ctl_port, int config_port) {
    if (ctl_valid && ctl_port > 0) {
        return ctl_port;
    }
    if (config_port >= 1 && config_port <= 65535) {
        return static_cast<uint16_t>(config_port);
    }
    return 8765;
}

/// 探活结论（方案 0.2：service=lingshu 握手契约）
enum class health_probe_result {
    healthy,      ///< 200 + status=ok + service=lingshu
    wrong,        ///< 有响应但契约字段不符
    unreachable   ///< 无响应或异常
};

/// 探活报告（detail 为人读原因，供退出路径 std::cout 输出）
struct health_probe_report {
    health_probe_result result = health_probe_result::unreachable;
    std::string detail;
};

/// GET http://127.0.0.1:port/health 并按 service=lingshu 契约校验
health_probe_report probe_health(uint16_t port, int timeout_ms = 800);

/**
 * @brief 以 --server --port N 重入自身并 detach（ProcessPipe，网关 process.cpp 先例）
 * @param port 目标端口
 * @param error 失败人读原因
 * @return 是否成功拉起
 */
bool spawn_self_server(uint16_t port, std::string& error);

/**
 * @brief 轮询 /health 等待后端就绪
 * @param attempts 最大探测次数（前端启动器默认 50）
 * @param interval_ms 探测间隔毫秒（默认 100）
 */
bool wait_until_ready(uint16_t port, int attempts, int interval_ms, std::string& detail);

/// 后端 /api/command 的解析结果（纯数据结构，不含 I/O）
struct command_reply {
    bool valid = false;    ///< 响应体是否为合法 JSON 对象
    int code = 0;          ///< 后端业务码（0 成功，>=1 失败）
    std::string data;      ///< code==0 时 data 字段的 JSON 文本
    std::string error;     ///< code!=0 时 error 字段文本
};

/**
 * @brief 组装 POST /api/command 请求体（纯函数）
 *
 * 输出形如 {"cmd":"list","args":["k=v"]}；args 为空时输出空数组。
 */
inline std::string build_command_payload(const std::string& cmd,
                                         const std::vector<std::string>& args) {
    parser::json::json_value root(parser::json::json_value::object_type{});
    root["cmd"] = parser::json::json_value(cmd);
    parser::json::json_value::array_type arr;
    arr.reserve(args.size());
    for (const std::string& item : args) {
        arr.push_back(parser::json::json_value(item));
    }
    root["args"] = parser::json::json_value(std::move(arr));
    return root.serialize();
}

/**
 * @brief 解析后端响应体为 command_reply（纯函数）
 *
 * 响应契约：{"code":0,"data":...} 或 {"code":N,"error":"msg"}。
 * 非法 JSON、根非对象、缺 code 或 code 非数字一律 valid=false。
 */
inline command_reply parse_command_reply(const std::string& body) {
    command_reply reply;
    try {
        const parser::json::json_value root = parser::json::json_value::parse(body);
        if (root.is_null() || !root.is_object()) {
            return reply;
        }
        const parser::json::json_value& code_v = root["code"];
        if (!code_v.is_number()) {
            return reply;
        }
        reply.valid = true;
        reply.code = code_v.as_int();
        if (reply.code == 0) {
            const parser::json::json_value& data_v = root["data"];
            reply.data = data_v.is_null() ? std::string() : data_v.serialize();
        } else {
            const parser::json::json_value& error_v = root["error"];
            reply.error = error_v.is_string() ? error_v.as_string() : std::string();
        }
    } catch (...) {
        return command_reply();
    }
    return reply;
}

/**
 * @brief 响应 → 退出码映射（纯函数，方案 0.1 退出码约定）
 *
 * - HTTP 非 200 或响应非法（后端不可达/协议错）：3
 * - code==0：0；code>=1：业务码透传；code<0（异常值）：3
 */
inline int command_reply_exit_code(int http_status, const command_reply& reply) {
    if (http_status != 200 || !reply.valid) {
        return 3;
    }
    if (reply.code == 0) {
        return 0;
    }
    if (reply.code > 0) {
        return reply.code;
    }
    return 3;
}

// ===== T5：GET /api/task 的协议搬运与纯函数（约束 C1/C2/C5/C10） =====

namespace detail {

/// 安全取对象字段：非对象或缺键返回静态 null，不抛出
inline const parser::json::json_value& task_field(const parser::json::json_value& obj,
                                                  const char* key) {
    static const parser::json::json_value k_null;
    return obj.is_object() ? obj[key] : k_null;
}

/// 安全取数字字段：非数字回退 fallback（未知总量约定 -1）
inline long long task_int(const parser::json::json_value& obj, const char* key,
                          long long fallback) {
    const parser::json::json_value& value = task_field(obj, key);
    return value.is_number() ? static_cast<long long>(value.as_number()) : fallback;
}

/// 安全取字符串字段：非字符串回退空串
inline std::string task_str(const parser::json::json_value& obj, const char* key) {
    const parser::json::json_value& value = task_field(obj, key);
    return value.is_string() ? value.as_string() : std::string();
}

} // namespace detail

/// 下载进度（llama 与 model 同构；未知总量 -1）
struct task_download_progress {
    std::string phase;
    std::string source;
    long long files_total = -1;
    long long files_done = -1;
    long long bytes_received = -1;
    long long bytes_total = -1;
    long long percent = -1;
    std::string current_file;
    bool present = false;  ///< download 字段是否为对象
};

/// 编译进度（llama 单独的 build 字段；model 下载无此字段）
struct task_build_progress {
    std::string phase;
    long long step = -1;
    long long step_total = -1;
    long long percent = -1;
    std::string last_line;
    std::string gpu_stack;
    bool present = false;
};

/// /api/task 的单条任务视图（只搬协议字段，不按模型名分流业务）
struct task_view {
    std::string task_id;
    std::string kind;
    std::string target;
    std::string state;
    std::string created_at;
    std::string updated_at;
    std::string error;
    std::string result;
    task_download_progress download;
    task_build_progress build;
    std::string raw_json;  ///< 该任务对象原始 JSON 文本，供展示层复用
};

/// /api/task 的运行中模型视图（纯协议搬运，字段与后端 LiveModelView 对齐）
struct live_model_view {
    std::string model;
    std::string state;
    long long port = -1;
    long long pid = -1;
    std::string run_token;
    std::string last_access_at;
    double idle_seconds = -1;
};

/// /api/task 响应解析结果（纯数据结构，不含 I/O）
struct task_reply {
    bool valid = false;    ///< 响应体是否为合法 JSON 对象且 code 为数字
    int code = 0;          ///< 后端业务码（0 成功）
    std::string generated_at;
    std::vector<live_model_view> running_models;
    std::vector<task_view> tasks;
    std::string error;     ///< code!=0 或结构异常时的人读原因
};

/// 解析 running_models 单条对象（纯函数；缺字段/非数字回退占位值，绝不抛出）
inline live_model_view parse_live_model_view(const parser::json::json_value& node) {
    live_model_view view;
    if (!node.is_object()) {
        return view;
    }
    view.model = detail::task_str(node, "model");
    view.state = detail::task_str(node, "state");
    const parser::json::json_value& port = detail::task_field(node, "port");
    if (port.is_number()) {
        view.port = static_cast<long long>(port.as_number());
    }
    const parser::json::json_value& pid = detail::task_field(node, "pid");
    if (pid.is_number()) {
        view.pid = static_cast<long long>(pid.as_number());
    }
    view.run_token = detail::task_str(node, "run_token");
    view.last_access_at = detail::task_str(node, "last_access_at");
    const parser::json::json_value& idle = detail::task_field(node, "idle_seconds");
    if (idle.is_number()) {
        view.idle_seconds = idle.as_number();
    }
    return view;
}

/// 解析 download 子对象（纯函数；非对象一律 present=false 且各字段回退 -1）
inline task_download_progress parse_download_progress(const parser::json::json_value& node) {
    task_download_progress progress;
    if (!node.is_object()) {
        return progress;
    }
    progress.present = true;
    progress.phase = detail::task_str(node, "phase");
    progress.source = detail::task_str(node, "source");
    progress.files_total = detail::task_int(node, "files_total", -1);
    progress.files_done = detail::task_int(node, "files_done", -1);
    progress.bytes_received = detail::task_int(node, "bytes_received", -1);
    progress.bytes_total = detail::task_int(node, "bytes_total", -1);
    progress.percent = detail::task_int(node, "percent", -1);
    progress.current_file = detail::task_str(node, "current_file");
    return progress;
}

/// 解析 build 子对象（纯函数；非对象一律 present=false）
inline task_build_progress parse_build_progress(const parser::json::json_value& node) {
    task_build_progress progress;
    if (!node.is_object()) {
        return progress;
    }
    progress.present = true;
    progress.phase = detail::task_str(node, "phase");
    progress.step = detail::task_int(node, "step", -1);
    progress.step_total = detail::task_int(node, "step_total", -1);
    progress.percent = detail::task_int(node, "percent", -1);
    progress.last_line = detail::task_str(node, "last_line");
    progress.gpu_stack = detail::task_str(node, "gpu_stack");
    return progress;
}

/**
 * @brief 下载百分比（纯函数）
 *
 * 优先用协议给的 percent；无有效 percent 时按字节或文件数折算并钳制 0-100；
 * 总量未知（<=0）或数字非法返回 -1（展示层据此显示占位）。
 */
inline long long download_percent(const task_download_progress& progress) {
    if (progress.percent >= 0 && progress.percent <= 100) {
        return progress.percent;
    }
    if (progress.bytes_total > 0 && progress.bytes_received >= 0) {
        const double raw = static_cast<double>(progress.bytes_received) * 100.0 /
                           static_cast<double>(progress.bytes_total);
        long long value = static_cast<long long>(raw);
        if (value < 0) value = 0;
        if (value > 100) value = 100;
        return value;
    }
    if (progress.files_total > 0 && progress.files_done >= 0) {
        const double raw = static_cast<double>(progress.files_done) * 100.0 /
                           static_cast<double>(progress.files_total);
        long long value = static_cast<long long>(raw);
        if (value < 0) value = 0;
        if (value > 100) value = 100;
        return value;
    }
    return -1;
}

/**
 * @brief 解析 GET /api/task 响应体（纯函数）
 *
 * 契约：{"code":0,"data":{"generated_at":...,"running_models":[...],"tasks":[...]}}。
 * 非法 JSON、根非对象、缺 code 或 code 非数字一律 valid=false；字段缺失/非数字
 * 按 -1 或空串回退，绝不抛出。tasks 元素非对象直接跳过。
 */
inline task_reply parse_task_reply(const std::string& body) {
    task_reply reply;
    try {
        const parser::json::json_value root = parser::json::json_value::parse(body);
        if (!root.is_object()) {
            return reply;
        }
        const parser::json::json_value& code = detail::task_field(root, "code");
        if (!code.is_number()) {
            return reply;
        }
        reply.valid = true;
        reply.code = code.as_int();
        if (reply.code != 0) {
            reply.error = detail::task_str(root, "error");
            return reply;
        }
        const parser::json::json_value& data = detail::task_field(root, "data");
        if (!data.is_object()) {
            reply.error = "任务快照缺少 data 对象";
            return reply;
        }
        reply.generated_at = detail::task_str(data, "generated_at");
        const parser::json::json_value& running_models =
            detail::task_field(data, "running_models");
        if (running_models.is_array()) {
            for (std::size_t i = 0; i < running_models.size(); ++i) {
                if (!running_models[i].is_object()) {
                    continue;
                }
                reply.running_models.push_back(parse_live_model_view(running_models[i]));
            }
        }
        const parser::json::json_value& tasks = detail::task_field(data, "tasks");
        if (tasks.is_array()) {
            for (std::size_t i = 0; i < tasks.size(); ++i) {
                const parser::json::json_value& item = tasks[i];
                if (!item.is_object()) {
                    continue;
                }
                task_view view;
                view.task_id = detail::task_str(item, "task_id");
                view.kind = detail::task_str(item, "kind");
                view.target = detail::task_str(item, "target");
                view.state = detail::task_str(item, "state");
                view.created_at = detail::task_str(item, "created_at");
                view.updated_at = detail::task_str(item, "updated_at");
                view.error = detail::task_str(item, "error");
                view.result = detail::task_str(item, "result");
                view.download = parse_download_progress(detail::task_field(item, "download"));
                view.build = parse_build_progress(detail::task_field(item, "build"));
                try {
                    view.raw_json = item.serialize();
                } catch (...) {
                    view.raw_json.clear();
                }
                reply.tasks.push_back(std::move(view));
            }
        }
    } catch (...) {
        return task_reply();
    }
    return reply;
}

/// 按 task_id 在快照中定位任务（纯函数；未命中返回 nullptr）
inline const task_view* find_task(const task_reply& reply, const std::string& task_id) {
    for (const task_view& view : reply.tasks) {
        if (view.task_id == task_id) {
            return &view;
        }
    }
    return nullptr;
}

/// 轮询动作（终态与异常态由纯函数判定，I/O 侧只按此分派）
enum class task_poll_action {
    keep_polling,  ///< queued/running，继续轮询
    succeeded,     ///< succeeded，汇入结果展示
    failed,        ///< failed/canceled，汇入失败路径
    aborted        ///< 预算耗尽或状态无法识别，停止轮询
};

/**
 * @brief 轮询决策（纯函数）
 *
 * 终态优先：state 命中 succeeded 收口、failed/canceled 失败；非终态时
 * budget_exhausted 为真（40 分钟预算）返回 aborted，queued/running 继续，
 * 未知值 aborted。
 */
inline task_poll_action task_poll_decision(const std::string& state, bool budget_exhausted) {
    if (state == "succeeded") {
        return task_poll_action::succeeded;
    }
    if (state == "failed" || state == "canceled") {
        return task_poll_action::failed;
    }
    if (budget_exhausted) {
        return task_poll_action::aborted;
    }
    if (state == "queued" || state == "running") {
        return task_poll_action::keep_polling;
    }
    return task_poll_action::aborted;
}

/// GET /api/task 的 URL（纯函数，I/O 侧与单测共用同一口径）
inline std::string build_task_url(uint16_t port) {
    return "http://127.0.0.1:" + std::to_string(port) + "/api/task";
}

/// POST /api/command 的 install 响应 data 中取 task_id（纯函数；无则空串）
inline std::string install_task_id(const std::string& command_data) {
    try {
        const parser::json::json_value data = parser::json::json_value::parse(command_data);
        if (!data.is_object()) {
            return std::string();
        }
        return detail::task_str(data, "task_id");
    } catch (...) {
        return std::string();
    }
}

/**
 * @brief 任务查询响应 → 退出码映射（纯函数，沿用方案 0.1 退出码约定）
 *
 * HTTP 非 200 或响应非法：3；code==0：0；code>0：业务码透传；code<0：3。
 */
inline int task_reply_exit_code(int http_status, const task_reply& reply) {
    if (http_status != 200 || !reply.valid) {
        return 3;
    }
    if (reply.code == 0) {
        return 0;
    }
    if (reply.code > 0) {
        return reply.code;
    }
    return 3;
}

/**
 * @brief 查询任务快照（GET /api/task，Bearer 原始令牌，短读超时）
 *
 * 令牌经 req.headers 原样设置（等价 TryAddWithoutValidation）；单次 GET 用短读
 * 超时（默认 5000ms，落在 2-10s 区间），避免 40 分钟预算被单次慢请求吃掉。
 * @param read_timeout_ms 单次读超时；调用方传入时须落在 2000-10000
 * @param http_status 输出 HTTP 状态码；0 表示不可达/异常
 * @param error 失败时的人读原因
 * @return 是否拿到 HTTP 响应（false = 不可达）
 */
bool forward_task(uint16_t port, const std::string& token, task_reply& reply,
                  int& http_status, std::string& error, int read_timeout_ms = 5000);

/**
 * @brief 转发一条业务命令到后端（POST /api/command，Bearer 原始令牌）
 *
 * 令牌经 req.headers 原样设置（等价 .NET TryAddWithoutValidation：不做 URL 编码、
 * 不额外校验），避免含特殊字符的 token 被改写。响应体与 HTTP 状态码一并输出。
 * @param http_status 输出 HTTP 状态码；0 表示不可达/异常
 * @param error 失败时的人读原因
 * @return 是否拿到 HTTP 响应（false = 不可达）
 */
bool forward_command(uint16_t port, const std::string& token, const std::string& cmd,
                     const std::vector<std::string>& args, command_reply& reply,
                     int& http_status, std::string& error);

/**
 * @brief 请求后端停机（POST /admin/shutdown，Bearer 原始令牌；--stop 本地停机用）
 *
 * 后端契约：鉴权通过先回 200 {"code":0,...} 再延迟置退出位。停机属前端本地职责，
 * 不经 /api/command 业务路由（约束 C1 的转发检查面不变）。
 * @param http_status 输出 HTTP 状态码；0 表示不可达/异常
 * @param error 失败时的人读原因
 * @return 是否拿到 HTTP 响应（false = 不可达）
 */
bool request_shutdown(uint16_t port, const std::string& token, int& http_status,
                      std::string& error);

} // namespace lingshu
