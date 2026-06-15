#pragma once

/**
 * client.h — LLM Client 模块统一入口
 *
 * 包含所有客户端类型、基类、后端、缓存、池、工厂等
 * 使用方式:
 *   #include "AI/client/client.h"
 *   auto client = AI::llm::create_llm_client_from_config("openai");
 *   auto resp = client->chat({AI::llm::llm_message::user("hello")});
 */

#include "types.h"
#include "client_base.h"
#include "llm_http_client.h"
#include "llm_sse_parser.h"
#include "llm_cache.h"
#include "client_pool.h"
#include "openai_backend.h"
#include "anthropic_backend.h"
#include "ollama_backend.h"
#include "mimo_backend.h"
#include "lmstudio_backend.h"
#include "factory.h"
