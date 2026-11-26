/**
 * @file static_web.hpp
 * @brief T3 静态托管：网页根启动期检查（C7 告警不中断）+ 静态文件服务 + 404/403 页
 *
 * 网页体系契约（交付对象：HTML 专业人员，源树 res/web 经 POST_BUILD 复制为 exe 旁 web/）：
 *   - index.html        唯一壳：唯一拥有 <head> 的页面，<main id="app"> 为视图容器；
 *   - views/*.html      视图片段：纯 <main> 内容，无 head，由 js 注入 #app；
 *   - partials/ css/ js/ 网关本体公共片段/样式/脚本；
 *   - plugins/          插件自维护区，网关只读。
 * 静态路由仅开放 GET / 与 /views/ /partials/ /css/ /js/ /plugins/ 前缀，其余 404；
 * 路径穿越（../、%2e%2e、%5c、盘符、UNC）解码后一律 403，不读文件不落盘。
 */
#pragma once

#include <string>

#include "network/core/http_request.hpp"
#include "network/core/http_response.hpp"

namespace gateway {

/**
 * @brief 启动期网页根检查（约束 C7：只告警不中断）
 *
 * 检查 web_root 目录、web_root/index.html（主 html）、web_root/views 片段目录；
 * 缺失时经 LOG_WARN 打印 |WAR| 告警（明示「网页不可用，服务其余功能正常」），
 * 进程照常启动。调用点：server.cpp run_server 运行期日志区（非退出路径，C2 安全）。
 */
void check_web_root(const std::string& web_root);

/**
 * @brief 静态文件服务（GET/HEAD）
 * @param web_root 网页根（gateway_config::web_root，可被 gateway.json 覆盖）
 * @param req      原始请求（url_ 为未解码的原始请求行目标）
 * @return 200 文件内容 / 403 路径非法或越界 / 404 缺失 / 405 方法不允许
 *
 * HEAD 说明：本库 http_server::send_response 恒按 resp.body 计算并回写 Content-Length
 * 且不剥离响应体，故 HEAD 与 GET 返回相同的头与 Content-Length（头信息正确，
 * curl -I 可用）；库未对 HEAD 做专门剥离，已在代码注释注明。
 */
network::http::response serve_static(const std::string& web_root,
                                     const network::http::request& req);

/**
 * @brief 静态路由兜底 404 页（HTML）
 *
 * 注册在全部静态前缀之后（register_routes 最后一条），保证未命中路径统一返回
 * 明确的 404 HTML 页；T4/T5 的 API 路由须注册在它之前，静态托管不得绕过受保护 API。
 */
network::http::response static_not_found(const network::http::request& req);

} // namespace gateway
