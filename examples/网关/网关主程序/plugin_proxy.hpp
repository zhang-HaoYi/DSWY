/**
 * @file plugin_proxy.hpp
 * @brief T5 接管网址反向代理：前缀匹配 → 透传到插件回调（C9）
 *
 * 契约（C9）：
 *   - 方法/请求头/请求体 → 原样转发；
 *   - 状态码/响应头/响应体 → 原样回写；
 *   - 路径重写 = **剥离接管前缀**后与回调 URL 拼接（不做查询串重编码，保留原始 query）。
 *
 * 实现选型：走库的 http_client（network::api::http_client::send 支持任意
 * network::http::request：方法、自定义头、文本/二进制请求体全透传），不自行发明协议栈。
 * 仅当 http_client 抛异常（连接失败/超时/池关闭）时降级为明确错误码（502/504），
 * 绝不崩溃、绝不静默 200。
 */
#pragma once

#include <string>

#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"
#include "plugin_registry.hpp"

namespace gateway {

/**
 * @brief 接管请求转发（C9）
 * @param plugin 命中的插件（提供 callback）
 * @param req    原始请求（url_ 为未解码的原始请求行目标）
 * @return 回调响应（状态码/头/体原样）；失败 → 502/504 明确错误码
 *
 * 异常安全：本函数内部全部 try/catch，任何异常都转成 5xx 响应，不逃逸到库请求线程。
 */
network::http::response proxy_to_plugin(const plugin_manifest& plugin,
                                        const network::http::request& req);

/**
 * @brief 构造「无插件接管」的 502 响应（takeover 配了但 callback 为空）
 */
network::http::response proxy_missing_callback(const plugin_manifest& plugin);

} // namespace gateway
