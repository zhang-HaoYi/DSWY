#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


/**
 * @file aria2_rpc_transport.hpp
 * @brief aria2 JSON-RPC 通信层
 * @details 封装 HTTP/JSON-RPC 协议通信，负责请求构建和响应解析
 */

#include "aria2_types.hpp"
#include "../../shared_detail.hpp"
#include <httplib.h>
#include <string>
#include <mutex>

namespace aria2_rpc::detail {

class DSWY_API rpc_transport {
public:
    rpc_transport(const std::string& host, int port);
    ~rpc_transport() = default;

    rpc_transport(const rpc_transport&) = delete;
    rpc_transport& operator=(const rpc_transport&) = delete;

    rpc_response send_request(const std::string& method,
                              const nlohmann::json& params = nlohmann::json::array());

    void set_timeout(int connect_sec, int read_sec, int write_sec);

    static std::pair<std::string, int> parse_url(const std::string& url);

private:
    std::string host_;
    int port_;
    int connect_timeout_ = 10;
    int read_timeout_ = 30;
    int write_timeout_ = 10;
    std::mutex mutex_;
};

} // namespace aria2_rpc::detail
