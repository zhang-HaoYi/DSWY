/**
 * @file http_api.hpp
 * @brief HTTP API 模块入口
 *
 * 统一包含 HTTP 客户端和服务端的头文件
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include "network/core/http_types.hpp"
#include "network/core/url_parser.hpp"
#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "network/core/http_parser.hpp"
#include "network/core/multipart.hpp"
#include "network/core/redirect_handler.hpp"
#include "network/core/auth_handler.hpp"
#include "network/core/http_exception.hpp"
#include "network/core/http_connection.hpp"
#include "network/api/http_client.hpp"
#include "network/api/http_server.hpp"
#include "../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）