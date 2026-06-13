#pragma once

// LLM Client 模块统一入口
// 仿照 network 模块的 header-only 构造模式
// 通过工厂隐藏 OpenAI / Anthropic / MiMo 后端 API 差异

#include "types.h"
#include "client_base.h"
#include "openai_backend.h"
#include "anthropic_backend.h"
#include "ollama_backend.h"
#include "mimo_backend.h"
#include "factory.h"
