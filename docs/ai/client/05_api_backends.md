# 05 — API 核心字典：五大后端

> `openai_backend.h` / `anthropic_backend.h` / `ollama_backend.h` / `mimo_backend.h` / `lmstudio_backend.h`

## 通用约定

所有后端遵循相同的基类接口（`llm_client`）。不同后端的 API 差异体现在：

1. **能力位掩码** — 每个后端声明自己支持哪些操作
2. **HTTP 路径** — 不同的 API 端点
3. **请求/响应格式** — 各后端有自己的 JSON 格式
4. **扩展调用** — 通过 `extended_call()` 调用后端特有功能

---

## 1. OpenAI 后端 (`openai_client`)

```cpp
class openai_client : public llm_client {
public:
    struct config {
        std::string api_key;
        std::string base_url = "https://api.openai.com";
        int timeout = 60;
        std::string org_id;
        std::string api_version;
    };

    explicit openai_client(const config& cfg);

    // —— 基类接口 ——
    std::string name() const override;          // "openai"
    uint64_t capabilities() const override;
    bool is_available() const override;
    llm_response chat(...) override;
    void chat_stream(...) override;
    std::vector<std::vector<float>> embedding(...) override;

    // —— 便捷静态方法 ——
    static config make_config(const std::string& api_key);
    static config make_config(const std::string& api_key, const std::string& base_url);
    static std::shared_ptr<openai_client> make(const std::string& api_key);
    static std::shared_ptr<openai_client> make(const std::string& api_key, const std::string& base_url);
};
```

### 能力

| 能力 | 支持 |
|------|:----:|
| `CHAT` | ✅ |
| `CHAT_STREAM` | ✅ |
| `EMBEDDING` | ✅ |
| `VISION` | ✅ |
| `TOOLS` | ✅ |
| `STRUCTURED_OUTPUT` | ✅ |
| `THINKING` / `AUDIO_INPUT` / `TTS` / `LIST_MODELS` | ❌ |

### API 端点

| 操作 | 方法 | 路径 |
|------|------|------|
| 对话 | POST | `/v1/chat/completions` |
| 流式对话 | POST | `/v1/chat/completions` (stream=true) |
| 向量嵌入 | POST | `/v1/embeddings` |

### 可重写的保护方法

子类可通过重写以下方法自定义行为：

| 方法 | 说明 |
|------|------|
| `build_chat_body(messages, options)` | 构建对话请求体 |
| `build_messages_json(messages)` | 消息序列化 |
| `build_content_parts(parts)` | 多模态内容序列化 |
| `parse_chat_response(json)` | 解析同步响应 |
| `parse_stream_chunk(json)` | 解析流式块 |

### 使用示例

```cpp
// 快速创建
auto client = openai_client::make("sk-xxx");

// 指定 base_url（兼容 API 代理）
auto client = openai_client::make("sk-xxx", "https://proxy.example.com/v1");

// 对话
llm_options opts;
opts.model = "gpt-4o";
auto resp = client->chat({llm_message::user("Hello")}, opts);

// 向量嵌入
auto embeddings = client->embedding("text-embedding-3-small", {"Hello", "World"});
```

---

## 2. Anthropic 后端 (`anthropic_client`)

```cpp
class anthropic_client : public llm_client {
public:
    struct config {
        std::string api_key;
        std::string base_url = "https://api.anthropic.com";
        int timeout = 60;
        std::string api_version = "2023-06-01";
    };

    explicit anthropic_client(const config& cfg);

    std::string name() const override;          // "anthropic"
    uint64_t capabilities() const override;
    bool is_available() const override;
    llm_response chat(...) override;
    void chat_stream(...) override;
};
```

### 能力

| 能力 | 支持 |
|------|:----:|
| `CHAT` | ✅ |
| `CHAT_STREAM` | ✅ |
| `VISION` | ✅ |
| `TOOLS` | ✅ |
| `THINKING` | ✅ |
| `EMBEDDING` / `AUDIO_INPUT` / `TTS` / `LIST_MODELS` | ❌ |

### API 端点

| 操作 | 方法 | 路径 |
|------|------|------|
| 对话 | POST | `/v1/messages` |
| 流式对话 | POST | `/v1/messages` (stream=true) |

### 特殊请求头

```
x-api-key: <api_key>
anthropic-version: <api_version>
```

### 使用示例

```cpp
auto client = make_shared<anthropic_client>(anthropic_client::config{
    .api_key = "sk-ant-xxx",
    .base_url = "https://api.anthropic.com"
});

llm_options opts;
opts.model = "claude-sonnet-4-20250514";
opts.max_tokens = 1024;
auto resp = client->chat({llm_message::user("你好")}, opts);
```

---

## 3. Ollama 后端 (`ollama_client`)

```cpp
class ollama_client : public llm_client {
public:
    struct config {
        std::string host = "localhost";
        int port = 11434;
        int timeout = 30;
    };

    explicit ollama_client(const config& cfg);

    std::string name() const override;          // "ollama"
    uint64_t capabilities() const override;
    bool is_available() const override;
    llm_response chat(...) override;
    void chat_stream(...) override;
};
```

### 能力

| 能力 | 支持 |
|------|:----:|
| `CHAT` | ✅ |
| `CHAT_STREAM` | ✅ |
| `LIST_MODELS` | ✅ |
| `PULL_MODEL` | ✅ |
| `MANAGE_MODEL` | ✅ |
| `EMBEDDING` / `VISION` / `TOOLS` / `THINKING` / `TTS` | ❌ |

### API 端点

| 操作 | 方法 | 路径 |
|------|------|------|
| 对话 | POST | `/api/chat` |
| 流式对话 | POST | `/api/chat` (stream=true, 逐行 JSON) |
| 列出模型 | GET | `/api/tags` |
| 拉取模型 | POST | `/api/pull` |

### 特殊行为

- **流式输出格式不同**: Ollama 使用逐行 JSON（非 SSE `data:` 前缀），每行一个完整 JSON 对象
- **无 API 密钥**: 本地运行，无需认证
- **无向量嵌入**: Ollama 的 embedding 走 `/api/embeddings` 端点，当前未实现

### 使用示例

```cpp
auto client = make_shared<ollama_client>(ollama_client::config{
    .host = "localhost",
    .port = 11434
});

// 列出已安装模型
auto models = client->extended_call("list_models", {});

// 对话
llm_options opts;
opts.model = "qwen2.5:7b";
auto resp = client->chat({llm_message::user("Hello")}, opts);
```

---

## 4. MiMo 后端 (`mimo_client`)

```cpp
class mimo_client : public llm_client {
public:
    struct config {
        std::string api_key;
        std::string base_url = "https://api.xiaomimimo.com";
        int timeout = 60;
        std::string default_model = "mimo-v2.5-pro";
    };

    explicit mimo_client(const config& cfg);

    std::string name() const override;          // "mimo"
    uint64_t capabilities() const override;
    bool is_available() const override;
    llm_response chat(...) override;
    void chat_stream(...) override;
    std::vector<std::vector<float>> embedding(...) override;
};
```

### 能力（最丰富）

| 能力 | 支持 |
|------|:----:|
| `CHAT` | ✅ |
| `CHAT_STREAM` | ✅ |
| `EMBEDDING` | ✅ |
| `VISION` | ✅ |
| `AUDIO_INPUT` | ✅ |
| `TTS` | ✅ |
| `TOOLS` | ✅ |
| `THINKING` | ✅ |
| `STRUCTURED_OUTPUT` | ✅ |
| `LIST_MODELS` / `PULL_MODEL` / `MANAGE_MODEL` | ❌ |

### API 端点

| 操作 | 方法 | 路径 |
|------|------|------|
| 对话 | POST | `/v1/chat/completions` |
| 流式对话 | POST | `/v1/chat/completions` (stream=true) |
| 向量嵌入 | POST | `/v1/embeddings` |

### 扩展调用 (`extended_call`)

#### TTS — 文本转语音

```cpp
nlohmann::json params = {
    {"text", "你好，世界！"},
    {"model", "mimo-v2.5-tts"},
    {"voice", "default"},
    {"audio_config", {
        {"format", "wav"},       // wav | mp3 | pcm | pcm16
        {"voice", "default"}
    }}
};
auto result = client->extended_call("tts", params);
std::string audio_base64 = result["audio"].get<std::string>();
```

#### 深度思考 (chat_thinking)

```cpp
nlohmann::json params = {
    {"messages", messages_json},
    {"options", options_json},
    {"mimo_options", {
        {"thinking", "enabled"},
        {"max_completion_tokens", 4096}
    }}
};
auto result = client->extended_call("chat_thinking", params);
std::string content = result["content"].get<std::string>();
std::string reasoning = result["reasoning_content"].get<std::string>();
```

### 使用示例

```cpp
auto client = make_shared<mimo_client>(mimo_client::config{
    .api_key = "your-mimo-key",
    .default_model = "mimo-v2.5-pro"
});

// 标准对话
llm_options opts;
auto resp = client->chat({llm_message::user("解释量子计算")}, opts);

// 深度思考
opts.reasoning_budget = 4096;
opts.include_reasoning = true;
auto resp = client->chat({llm_message::user("证明勾股定理")}, opts);
```

---

## 5. LM Studio 后端 (`lmstudio_client`)

```cpp
class lmstudio_client : public openai_client {
public:
    struct lm_config {
        std::string base_url = "https://localhost:1234/v1";
        int timeout = 30;
    };

    explicit lmstudio_client(const lm_config& cfg = {});

    std::string name() const override;          // "lmstudio"
    uint64_t capabilities() const override;
    bool is_available() const override;

    // —— 便捷静态方法 ——
    static lm_config make_default_config();
    static std::shared_ptr<lmstudio_client> create();
    static std::shared_ptr<lmstudio_client> create(const std::string& base_url);
};
```

### 能力

| 能力 | 支持 |
|------|:----:|
| `CHAT` | ✅ |
| `CHAT_STREAM` | ✅ |
| `EMBEDDING` | ✅ |
| `LIST_MODELS` | ✅ |
| `MANAGE_MODEL` | ✅ |
| `VISION` | ✅ (继承 OpenAI) |
| `TOOLS` | ✅ (继承 OpenAI) |
| `AUDIO_INPUT` / `TTS` / `THINKING` | ❌ |

> **继承关系**: `lmstudio_client` 继承自 `openai_client`，复用所有 OpenAI 的对话、流式、多模态能力。LM Studio 本身使用 OpenAI 兼容 API。

### 扩展调用 (`extended_call`)

| 方法 | 参数 | 说明 |
|------|------|------|
| `"list_models"` | `{}` | 列出本地可用模型 |
| `"load_model"` | `{model, gpu_layers?}` | 加载模型到内存 |
| `"unload_model"` | `{model}` | 从内存卸载模型 |
| `"get_load_status"` | `{}` | 查询当前加载状态 |
| `"set_gpu_layers"` | `{layers}` | 设置 GPU offload 层数 |

### 使用示例

```cpp
// 快速创建（自动连接 localhost:1234）
auto client = lmstudio_client::create();

// 列出本地模型
auto models = client->extended_call("list_models", {});

// 加载模型
client->extended_call("load_model", {
    {"model", "qwen2.5-7b-instruct"},
    {"gpu_layers", 32}
});

// 对话（与 OpenAI 完全相同）
llm_options opts;
opts.model = "qwen2.5-7b-instruct";
auto resp = client->chat({llm_message::user("Hello")}, opts);
```

---

## 后端对比总结

| 特性 | OpenAI | Anthropic | Ollama | MiMo | LM Studio |
|------|--------|-----------|--------|------|-----------|
| `name()` | `"openai"` | `"anthropic"` | `"ollama"` | `"mimo"` | `"lmstudio"` |
| 需要 API Key | ✅ | ✅ | ❌ | ✅ | ❌ |
| HTTPS | ✅ | ✅ | ❌ | ✅ | ❌ (本地) |
| 流式格式 | SSE `data:` | SSE `data:` | 逐行 JSON | SSE `data:` | SSE `data:` |
| 多模态 | ✅ URL | ✅ base64 | ❌ | ✅ base64 | ✅ URL |
| 工具调用 | ✅ | ✅ | ❌ | ✅ | ✅ |
| 深度思考 | ❌ | ✅ | ❌ | ✅ | ❌ |
| TTS | ❌ | ❌ | ❌ | ✅ | ❌ |
| 模型管理 | ❌ | ❌ | ✅ | ❌ | ✅ |
| 默认 base_url | `api.openai.com` | `api.anthropic.com` | `localhost:11434` | `api.xiaomimimo.com` | `localhost:1234/v1` |
