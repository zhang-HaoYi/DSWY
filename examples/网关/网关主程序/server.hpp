/**
 * @file server.hpp
 * @brief 常驻网关后台角色（--server）
 */
#pragma once

#include "gateway_config.hpp"

namespace gateway {

/**
 * @brief 常驻网关后台：http_server 注册 GET /health，信号优雅关闭
 *
 * - 运行期日志走 MES::print（LOG_*）；
 * - 信号/Ctrl+C → http_server.stop()（等待在途请求）→ 退出期输出只用 std::cout（C2）。
 * @param cfg 已合并 CLI 覆盖的配置
 * @return 进程退出码（0 正常退出，1 启动失败）
 */
int run_server(const gateway_config& cfg);

} // namespace gateway
