# 01 — 架构与设计哲学

## 整体架构

AI Client 模块采用 **四层架构** 设计，从上到下依次为：

```
┌─────────────────────────────────────────────────────────┐
│                    应用层 (Application)                    │
│  ai_cli / chat_mode / UI 模式 / 批量推理 / 性能测试       │
├─────────────────────────────────────────────────────────┤
│                    门面层 (Facade)                        │
│  llm_client_pool        多后端并发池                       │
│  llm_factory_registry   注册式工厂                         │
│  llm_config_manager     配置管理单例                       │
├─────────────────────────────────────────────────────────┤
│                    核心层 (Core)                           │
│  llm_client (抽象基类)  能力系统 + 缓存 + 扩展调用          │
│  ├─ openai_client       ├─ anthropic_client              │
│  ├─ ollama_client       ├─ mimo_client                   │
│  └─ lmstudio_client     (继承 openai_client)             │
├─────────────────────────────────────────────────────────┤
│                    基础设施层 (Infrastructure)              │
│  llm_http_client    统一 HTTPS 客户端 (SSL + 重试)         │
│  llm_sse_parser     统一 SSE 流式解析器 (4格式自动检测)     │
│  llm_cache          线程安全 LRU+TTL 缓存 (磁盘持久化)     │
│  llm_config         JSON 配置 + 环境变量覆盖               │
└─────────────────────────────────────────────────────────┘
```

## 核心设计模式

### 1. 注册式工厂 (Registry Factory)

传统工厂通过枚举 switch 分发，添加新后端需修改工厂代码。注册式工厂允许后端在编译期自行注册创建函数，零侵入扩展：

```
                    llm_factory_registry
                    ┌──────────────────┐
                    │ map<name, fn>    │
                    │  "openai"  ──→ fn_openai   │
                    │  "anthropic" ──→ fn_anthropic │
                    │  "mimo"   ──→ fn_mimo   │
                    │  ...              │
                    └──────┬───────────┘
                           │ create("openai", config)
                           ▼
                    shared_ptr<llm_client>
```

每个后端在 `factory.cpp` 中注册：

```cpp
// factory.cpp
registry.register_backend("openai", [](const llm_config& c) {
    openai_config oc;
    oc.api_key = c.api_key;
    oc.base_url = c.base_url;
    oc.timeout = c.timeout;
    return std::make_shared<openai_client>(oc);
});
```

### 2. 能力位掩码 (Capability Bitmask)

避免运行时 `dynamic_cast` 的类型检查开销，使用编译期确定的位掩码声明能力：

```cpp
enum capability : uint64_t {
    CHAT              = 1ULL << 0,   // 对话补全
    CHAT_STREAM       = 1ULL << 1,   // 流式输出
    EMBEDDING         = 1ULL << 2,   // 向量化
    VISION            = 1ULL << 3,   // 多模态（图片）
    AUDIO_INPUT       = 1ULL << 4,   // 音频输入
    TTS               = 1ULL << 5,   // 文本转语音
    THINKING          = 1ULL << 6,   // 深度思考/推理链
    TOOLS             = 1ULL << 7,   // 工具调用 (Function Calling)
    STRUCTURED_OUTPUT = 1ULL << 8,   // 结构化输出 (JSON Schema)
    LIST_MODELS       = 1ULL << 9,   // 列出可用模型
    PULL_MODEL        = 1ULL << 10,  // 拉取模型
    MANAGE_MODEL      = 1ULL << 11,  // 加载/卸载模型
};

// 使用
if (client->has(llm_client::CHAT)) {
    auto resp = client->chat(messages, options);
}
if (client->has(llm_client::EMBEDDING)) {
    auto vecs = client->embedding(model, inputs);
}
```

### 3. 统一扩展调用 (extended_call)

**消除 downcast 的核心机制。** 传统做法需将基类指针转为具体后端类型才能调用后端特有功能，`extended_call` 通过 JSON 协议统一所有扩展接口：

```
  基类 llm_client::extended_call(method, params) → json
       │
       ├── "tts"            → MiMo TTS 合成
       ├── "chat_thinking"  → MiMo 深度思考
       ├── "list_models"    → LM Studio / Ollama 列出模型
       ├── "pull_model"     → Ollama 拉取模型
       ├── "load_model"     → LM Studio 加载模型
       ├── "unload_model"   → LM Studio 卸载模型
       ├── "get_load_status" → LM Studio 查询加载状态
       └── "set_gpu_layers" → LM Studio 设置 GPU 层数
```

使用示例：

```cpp
auto client = create_llm_client_from_config("mimo");

// TTS 无需 downcast — 直接 extended_call
nlohmann::json tts_params = {
    {"text", "你好，世界！"},
    {"model", "mimo-v2.5-tts"},
    {"voice", "default"}
};
auto audio_result = client->extended_call("tts", tts_params);
std::string audio_data = audio_result["audio"].get<std::string>();

// LM Studio 模型管理
auto lm_client = create_llm_client_from_config("lmstudio");
auto models = lm_client->extended_call("list_models", {});
auto loaded = lm_client->extended_call("load_model", {{"model", "qwen2-7b"}, {"gpu_layers", 32}});
```

### 4. SSE 统一解析 (SSE Parser)

四个后端使用四种不同的 SSE 流格式。`llm_sse_parser` 自动检测格式并解析为统一的 `llm_stream_chunk`：

```
┌──────────────────────────────────────────────────────┐
│  SSE 数据流                                          │
│                                                       │
│  OpenAI:    data: {"choices":[{"delta":{...}}]}       │
│  Anthropic: event: content_block_delta \n data: {...}  │
│  Ollama:    {"model":"...","response":"..."}          │
│  MiMo:      data: {"choices":[{"delta":{             │
│              "content":"...","reasoning_content":"..." │
│  }}]}                                                  │
└──────────────────────┬───────────────────────────────┘
                       │
                       ▼  detect_format() → 自动识别
        ┌──────────────────────────────┐
        │  llm_sse_parser              │
        │  ├─ parse_openai_chunk()     │
        │  ├─ parse_anthropic_chunk()  │
        │  ├─ parse_ollama_chunk()     │
        │  └─ (MiMo 复用 OpenAI 解析)  │
        └──────────────────────────────┘
                       │
                       ▼
            统一 llm_stream_chunk
```

## 数据流向

### 同步请求流

```
应用代码
  │ llm_message[]
  │ llm_options
  ▼
llm_client::chat(messages, options)
  │ 检查缓存 → hit? return cached
  │ 构建请求 JSON
  ▼
llm_http_client::post(path, body)
  │ SSLClient::Post(...)
  │ 解析 JSON 响应
  ▼
llm_response ←── 解析 / 错误处理
  │ 存入缓存
  ▼
应用代码收到 llm_response
```

### 流式请求流

```
应用代码
  │ callback: bool(const llm_stream_chunk&)
  ▼
llm_client::chat_stream(messages, callback, options)
  │ 构建请求 JSON (stream=true)
  ▼
llm_http_client::post_stream(path, body, chunk_callback)
  │ SSLClient::Post(..., data_handler)
  │ 逐行接收 SSE 数据
  ▼
llm_sse_parser::parse_line()
  │ detect_format() → 自动选择解析器
  │ parse_openai_chunk / parse_anthropic_chunk / parse_ollama_chunk
  ▼
llm_stream_chunk → callback(chunk)
  │ done? → callback(chunk with done=true)
  ▼
应用代码处理流式数据
```

## 依赖关系

```
                    llm_client (抽象基类)
                    /    |      \
                   /     |       \
                  ▼      ▼        ▼
    openai_client  anthropic_client  ollama_client
         |              |                 |
         ▼              ▼                 ▼
    llm_http_client (统一 HTTPS)
         |
         ▼
    httplib::SSLClient + OpenSSL

    llm_sse_parser (统一 SSE)  ←── 所有后端的 chat_stream
    llm_cache      (统一缓存)  ←── 所有后端的 chat/embedding
    llm_factory_registry (注册式工厂)  ←── 所有后端在 factory.cpp 注册
```

## 编译系统

```cmake
# AI client 模块（STATIC 库）
add_library(mylib_ai_client STATIC
    src/AI/client/factory.cpp
    src/AI/client/llm_http_client.cpp
    src/AI/client/llm_sse_parser.cpp
    src/AI/client/llm_cache.cpp
    src/AI/client/client_pool.cpp
    src/AI/client/openai_backend.cpp
    src/AI/client/anthropic_backend.cpp
    src/AI/client/ollama_backend.cpp
    src/AI/client/mimo_backend.cpp
    src/AI/client/lmstudio_backend.cpp
)

target_compile_features(mylib_ai_client PRIVATE cxx_std_20)

# 强制依赖: OpenSSL + httplib + nlohmann_json
find_package(OpenSSL REQUIRED)
find_package(httplib REQUIRED)
find_package(nlohmann_json REQUIRED)

target_compile_definitions(mylib_ai_client PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
target_link_libraries(mylib_ai_client PRIVATE
    OpenSSL::SSL OpenSSL::Crypto
    httplib::httplib
    nlohmann_json::nlohmann_json
)
```

> **设计决策**: `mylib_ai_client` 从 INTERFACE 改为 STATIC 库，确保 OpenSSL 链接为硬性要求。编译时若缺少 OpenSSL 则直接报错，而非运行时才暴露缺失。

## 命名空间

```
AI::llm                        — 所有 LLM 客户端类型
AI::llm::mimo                  — MiMo 特有类型 (audio_format, thinking_type, etc.)
```

## 线程安全

- `llm_cache`: `std::mutex` 保护所有读写操作
- `llm_client_pool`: `std::mutex` 保护后端注册表
- `llm_http_client`: `httplib::SSLClient` 内建连接池（单连接模式）
- `llm_sse_parser`: 非线程安全，每个流式连接应使用独立实例
- `llm_client`: 无内部锁，多线程需外部同步或使用独立实例
