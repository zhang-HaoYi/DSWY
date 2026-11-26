/**
 * @file process.hpp
 * @brief 探活启动器的拉起与就绪等待（C1/C3）
 */
#pragma once

#include <cstdint>
#include <string>

namespace gateway {

/**
 * @brief 以 --server --port <port> 拉起自身成为常驻后台（C3：先探活后拉起，无锁）
 *
 * 使用 file::get_executable_path() 定位自身，comm::ProcessPipe 创建进程，
 * 工作目录 = exe 目录；启动成功即 detach，后台独立于本进程运行。
 * @param port 目标端口
 * @param error 失败原因（人读，供启动器 std::cout 输出）
 * @return 是否成功拉起
 */
bool spawn_self_server(uint16_t port, std::string& error);

/**
 * @brief 轮询 GET /health 等待后台就绪
 * @param port 端口
 * @param attempts 最大探测次数
 * @param interval_ms 探测间隔毫秒
 * @param detail 就绪时为就绪描述；失败时为最后失败原因
 * @return 是否在预算内就绪
 */
bool wait_until_ready(uint16_t port, int attempts, int interval_ms, std::string& detail);

} // namespace gateway
