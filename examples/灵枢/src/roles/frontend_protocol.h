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
