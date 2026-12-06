/**
 * @file resource_api.h
 * @brief /api/resource/* 旁路端点（T6）：资源可满足性查询 + 强制释放持有人
 *
 * 两个端点挂在后端既有 http_server 上：
 * - POST /api/resource/query  查询指定模型的显存/内存需求是否可满足；
 * - POST /api/resource/release 释放指定模型：终止对应 --run 会话进程并清理注册表。
 *
 * 鉴权分两层：Bearer ctl token（与 /api/command 同口径，失败 401）+
 * 每请求 run-token（可走 HTTP 头 X-Run-Token 或 JSON 体 run_token 两条通道，
 * 服务端始终以 RunRegistry 登记项为准）。run-token 是会话持有人的身份凭据，
 * 外部协调器凭它定位任意持有人，不依赖 --run 会话本体（T7 直接接入）。
 *
 * 库 method::get 是「任意方法」通配且 prefix 路由会吞段；本模块用 exact 路由
 * 注册 + handler 内自判 POST 与精确路径，拒绝 GET 与 /api/resource/queryevil。
 *
 * C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。
 */
#pragma once

#include <filesystem>
#include <string>

namespace network::api {
class http_server;
}

namespace lingshu {

/**
 * @brief 把两个旁路端点注册到后端 http_server
 *
 * @param server 目标 server（必须已构造、尚未 start）
 * @param exe_dir exe 所在目录：派生 config.json / models 目录 / run_registry.json
 * @param ctl_token 本进程签发的 ctl token；空串时一切 Bearer 校验失败
 */
void register_resource_routes(network::api::http_server& server,
                              const std::filesystem::path& exe_dir,
                              const std::string& ctl_token);

} // namespace lingshu
