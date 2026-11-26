/**
 * @file health.hpp
 * @brief /health 探活（启动器判定与就绪轮询共用）
 *
 * 约定状态字段：HTTP 200 + JSON 对象 + "status":"ok" + "service":"gateway"。
 */
#pragma once

#include <cstdint>
#include <string>

namespace gateway {

/// 探测结论
enum class probe_result {
    healthy,     ///< 200 + JSON + status=ok + service=gateway
    wrong,       ///< 有响应但不正确（状态码/JSON/约定字段任一不符）
    unreachable  ///< 无响应（连接失败）
};

/// 探测报告（detail 人读，供启动器 std::cout 输出，C2）
struct probe_report {
    probe_result result = probe_result::unreachable;
    std::string detail;
};

/**
 * @brief GET http://127.0.0.1:<port>/health 并按约定校验
 * @param port 端口
 * @param timeout_ms 连接/读取超时（毫秒）
 */
probe_report probe_health(uint16_t port, int timeout_ms = 1000);

} // namespace gateway
