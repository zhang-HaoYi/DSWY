/**
 * @file v1_api.h
 * @brief /lingshu/v1/* OpenAI 兼容端点注册（GET models + 4 POST + 真流式）（T5）
 *
 * 设计口径：
 * - C8：流式只读用 comm::llama::make_stream_socket_transport()，禁用 http_client 读 SSE。
 * - C9：长 SSE handler 由 http_server 的 stream_route 专用线程执行，本模块不自建线程。
 * - C11：v1_auth=true 时只校验 /lingshu/v1/* 的 Bearer ctl token，/api/* 鉴权不变。
 * - C12：不保存跨请求对话 history；请求体原样转发给 llama-server。
 * - C13：附加路由，既有 handler/路由零修改。
 */
#pragma once

#include <filesystem>
#include <string>

#include "config/lingshu_config.h"

namespace network::api { class http_server; }

namespace lingshu {
namespace v1 {

class V1Runtime;

/// 把 v1 端点注册到 server（含普通 JSON 端与 stream_route 流式端）
void register_v1_routes(network::api::http_server& server,
                        const std::filesystem::path& exe_dir,
                        V1Runtime* runtime,
                        const LingshuConfig& cfg,
                        const std::string& ctl_token);

} // namespace v1
} // namespace lingshu
