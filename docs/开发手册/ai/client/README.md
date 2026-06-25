# AI Client 模块 — 开发者手册

> 版本：v2.2.0 | 最后更新：2026-06-20

## 📖 文档导航

| # | 文档 | 内容概要 | 适用读者 |
|---|---|---|---|
| 1 | [架构与设计哲学](./01_architecture_and_design.md) | 四层架构、核心设计模式、数据流向图、构建系统 | 架构师、核心开发者 |
| 2 | [生命周期与状态机](./02_lifecycle_and_state.md) | 客户端创建→请求→响应→缓存的完整生命周期与状态流转 | 所有开发者 |
| 3 | [API 核心字典 — 类型系统](./03_api_core_types.md) | `llm_role`、`llm_message`、`llm_content_part`、`llm_options`、`llm_response`、`llm_stream_chunk`、MiMo 扩展类型 | 所有开发者 |
| 4 | [API 核心字典 — 客户端基类与工厂](./04_api_client_factory.md) | `llm_client`（能力系统/缓存/扩展调用）、`llm_config`、`llm_factory_registry`、`llm_config_manager` | 所有开发者 |
| 5 | [API 核心字典 — 五大后端](./05_api_backends.md) | `openai_client`、`anthropic_client`、`ollama_client`、`mimo_client`、`lmstudio_client` 完整 API | 所有开发者 |
| 6 | [API 核心字典 — 基础设施](./06_api_infrastructure.md) | `llm_http_client`、`llm_sse_parser`、`llm_cache`、`llm_client_pool` | 所有开发者 |
| 7 | [高级指南](./07_advanced_guides.md) | 自定义后端开发、SSE 流式对接、缓存策略、多后端并发、配置文件热更新 | 高级开发者 |
| 8 | [反模式与避坑指南](./08_anti_patterns.md) | 6 大常见严重反模式：不支持的能力调用、配置泄露、SSE 格式错配、缓存雪崩、并发竞态、混淆 base_url | 所有开发者 |
| 9 | [缓存优化 + Token 预估方案](./09_cache_optimization_and_token_estimation.md) | 流式缓存三策略、LRU O(1) 索引、shared_mutex 读写分离、token 启发式预估、上下文自动截断、原子写盘 | 架构师、核心开发者 |

## 🏗️ 快速开始

```cpp
#include <AI/client/client.h>

using namespace AI::llm;

int main() {
    // 1. 从配置文件创建客户端（推荐）
    auto client = create_llm_client_from_config("openai");

    // 2. 构建消息
    std::vector<llm_message> messages;
    messages.push_back(llm_message::system("你是一个有帮助的助手。"));
    messages.push_back(llm_message::user("你好，请介绍一下自己。"));

    // 3. 同步对话
    llm_options options;
    options.model = "gpt-4o";
    options.max_tokens = 1024;
    options.temperature = 0.7;

    llm_response resp = client->chat(messages, options);
    std::cout << "回复: " << resp.content << std::endl;

    // 4. 流式对话
    client->chat_stream(messages, [](const llm_stream_chunk& chunk) {
        if (chunk.done) return false;
        std::cout << chunk.delta_content << std::flush;
        return true;
    }, options);

    return 0;
}
```

## 📁 模块目录结构

```
include/AI/client/
├── client.h              # 统一入口头文件（包含所有子头文件）
├── client_base.h         # 客户端抽象基类（能力系统 + 缓存 + 扩展调用）
├── types.h               # 核心类型定义（消息/选项/响应/流式块/MiMo 扩展）
├── factory.h             # 注册式工厂 + 配置管理器
├── llm_http_client.h     # 统一 HTTPS 客户端（SSL + 重试）
├── llm_sse_parser.h      # 统一 SSE 流式解析器（4 格式自动检测）
├── llm_cache.h           # LRU + TTL 缓存（磁盘持久化 + 自动保存）
├── client_pool.h         # 多后端并发客户端池（按名路由/广播/竞速）
├── openai_backend.h      # OpenAI 后端
├── anthropic_backend.h   # Anthropic 后端
├── ollama_backend.h      # Ollama 后端
├── mimo_backend.h        # MiMo 后端
└── lmstudio_backend.h    # LM Studio 后端

src/AI/client/
├── factory.cpp           # 工厂注册实现
├── llm_http_client.cpp   # HTTPS 客户端实现
├── llm_sse_parser.cpp    # SSE 解析器实现
├── llm_cache.cpp         # 缓存实现
├── client_pool.cpp       # 客户端池实现
├── openai_backend.cpp    # OpenAI 后端实现
├── anthropic_backend.cpp # Anthropic 后端实现
├── ollama_backend.cpp    # Ollama 后端实现
├── mimo_backend.cpp      # MiMo 后端实现
└── lmstudio_backend.cpp  # LM Studio 后端实现
```

## 🔧 构建配置

```cmake
# CMakeLists.txt
find_package(OpenSSL QUIET)
find_package(httplib QUIET)

if(OpenSSL_FOUND)
    target_compile_definitions(mylib_ai_client PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(mylib_ai_client PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()

if(httplib_FOUND)
    target_link_libraries(mylib_ai_client PRIVATE httplib::httplib)
endif()

target_link_libraries(mylib_ai_client PRIVATE nlohmann_json::nlohmann_json)
```

## 🎯 能力矩阵

| 后端 | chat | stream | embedding | vision | audio | tts | tools | thinking | model_mgmt | list |
|------|:----:|:------:|:---------:|:------:|:-----:|:---:|:-----:|:--------:|:----------:|:----:|
| OpenAI | ✅ | ✅ | ✅ | ✅ | ❌ | ❌ | ✅ | ❌ | ❌ | ❌ |
| Anthropic | ✅ | ✅ | ❌ | ✅ | ❌ | ❌ | ✅ | ✅ | ❌ | ❌ |
| Ollama | ✅ | ✅ | ❌ | ❌ | ❌ | ❌ | ❌ | ❌ | ✅ | ✅ |
| MiMo | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ❌ | ❌ |
| LM Studio | ✅ | ✅ | ✅ | ✅ | ❌ | ❌ | ❌ | ❌ | ✅ | ✅ |

## 📋 版本历史

| 版本 | 日期 | 主要变更 |
|---|---|---|
| v2.2.0 | 2026-06-20 | 缓存优化方案（流式缓存/LRU O(1)/shared_mutex）+ token 预估方案 |
| v2.1.0 | 2026-06-16 | 客户端文档体系建立 |
| v2.0.0 | 2026-06-15 | v2 重构：统一 HTTPS/SSE/缓存/工厂注册 |
| v1.0.0 | 2026-06-01 | 初始版本：5 后端 + 能力系统 |
