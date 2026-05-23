# LLM Client 模块

> Header-only | C++17 | namespace `AI::llm` | 工厂模式隐藏多后端 API 差异

---

## 架构概览

```
用户代码
   │
   ▼
create_llm_client(config)          ← 工厂函数 (factory.h)
   │
   ├─→ openai_client               ← OpenAI 后端 (openai_backend.h)
   │     POST /v1/chat/completions
   │     POST /v1/embeddings
   │
   └─→ anthropic_client            ← Anthropic 后端 (anthropic_backend.h)
         POST /v1/messages
         （system 自动提取，embedding 抛异常）
```

---

## 文件结构

```
client/
├── client.h              # 统一入口（聚合所有子头文件）
├── types.h               # 共享类型定义
├── client_base.h         # 抽象基类 llm_client
├── factory.h             # 工厂函数 + 后端枚举 + 统一配置
├── openai_backend.h      # OpenAI 后端实现
└── anthropic_backend.h   # Anthropic 后端实现
```

---

## 快速上手

```cpp
#include "AI/client/client.h"

using namespace AI::llm;

int main() {
    // 1. 创建客户端
    llm_config config;
    config.type = llm_backend_type::_OPENAI;
    config.api_key = "sk-xxx";
    auto client = create_llm_client(config);

    // 2. 对话补全
    std::vector<llm_message> messages = {
        llm_message::system("你是一个助手"),
        llm_message::user("你好")
    };

    llm_options opts;
    opts.model = "gpt-4o";
    opts.temperature = 0.7f;

    llm_response resp = client->chat(messages, opts);
    std::cout << resp.content << std::endl;

    // 3. 流式对话
    client->chat_stream(messages, [](const llm_stream_chunk& chunk) -> bool {
        if (chunk.done) return false;
        std::cout << chunk.delta_content << std::flush;
        return true;
    }, opts);

    return 0;
}
```

---

## 核心类型

### `llm_role`

```cpp
enum class llm_role { system, user, assistant, tool };
```

### `llm_message`

| 方法 | 说明 |
|------|------|
| `llm_message::system(text)` | 创建 system 消息 |
| `llm_message::user(text)` | 创建 user 消息 |
| `llm_message::assistant(text)` | 创建 assistant 消息 |
| `llm_message::tool(call_id, result)` | 创建 tool 结果消息 |
| `has_multimodal()` | 是否含有多模态内容 |

### `llm_content_part`（Vision / 多模态）

| 工厂方法 | 说明 |
|----------|------|
| `make_text(text)` | 文本内容 |
| `make_image_url(url)` | 图片 URL |
| `make_image_base64(data, mime)` | Base64 图片 |
| `make_tool_result(id, result)` | 工具执行结果 |

### `llm_tool`（Function Calling）

```cpp
llm_tool tool;
tool.function.name = "get_weather";
tool.function.description = "获取天气";
tool.function.parameters = json{
    {"type", "object"},
    {"properties", {
        {"city", {{"type", "string"}, {"description", "城市名"}}}
    }},
    {"required", {"city"}}
};
```

### `llm_options`

| 字段 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `model` | string | — | 模型名称（必填） |
| `temperature` | float | 1.0 | 采样温度 |
| `max_tokens` | int | 4096 | 最大生成 token 数 |
| `top_p` | float | 1.0 | 核采样 |
| `stop` | vector\<string\> | — | 停止序列 |
| `tools` | vector\<llm_tool\> | — | 工具定义列表 |
| `tool_choice` | string | "auto" | 工具选择策略 |
| `frequency_penalty` | float | 0.0 | 频率惩罚 |
| `presence_penalty` | float | 0.0 | 存在惩罚 |
| `response_format` | string | — | "text" 或 "json_object" |
| `top_k` | int | 0 | Anthropic 专用 |

### `llm_response`

| 字段 | 说明 |
|------|------|
| `id` | 请求 ID |
| `model` | 实际使用的模型 |
| `content` | 文本内容 |
| `tool_calls` | 工具调用列表 |
| `finish_reason` | "stop" / "length" / "tool_calls" |
| `prompt_tokens` | 输入 token 数 |
| `completion_tokens` | 输出 token 数 |
| `total_tokens` | 总 token 数 |

### `llm_stream_chunk`

| 字段 | 说明 |
|------|------|
| `delta_content` | 增量文本 |
| `delta_tool_calls` | 增量工具调用 |
| `finish_reason` | 结束原因 |
| `done` | 是否流结束 |

---

## 工厂函数

```cpp
enum class llm_backend_type { _OPENAI, _ANTHROPIC };

struct llm_config {
    llm_backend_type type;
    std::string api_key;
    std::string base_url;        // 可选，各后端有默认值
    int timeout = 60;
    std::string org_id;          // OpenAI 专用
    std::string api_version;     // Anthropic 专用
};

std::unique_ptr<llm_client> create_llm_client(const llm_config& config);
```

**默认 base_url：**
| 后端 | 默认值 |
|------|--------|
| OpenAI | `https://api.openai.com` |
| Anthropic | `https://api.anthropic.com` |

---

## 后端差异处理

| 差异点 | 统一方式 |
|--------|----------|
| System 消息位置 | Anthropic 后端自动从 messages 中提取 `role=system` 转为独立 `system` 字段 |
| 认证 Header | OpenAI: `Authorization: Bearer`；Anthropic: `x-api-key` + `anthropic-version` |
| Vision 图片 | OpenAI: `image_url` content part；Anthropic: `source.type=url/base64` |
| Tool Calls | OpenAI: `tool_calls` 字段；Anthropic: `content[].type=tool_use` |
| Tool Results | OpenAI: `tool` role + `tool_call_id`；Anthropic: `content[].type=tool_result` |
| Streaming SSE | OpenAI: `data:` 前缀 + `[DONE]`；Anthropic: `event:` + `data:` 多事件类型 |
| Embedding | OpenAI: `POST /v1/embeddings`；Anthropic: 抛出 `runtime_error` |
| Token 计数 | OpenAI: `prompt_tokens/completion_tokens`；Anthropic: `input_tokens/output_tokens` |

---

## Tool Calling 示例

```cpp
using namespace AI::llm;

// 定义工具
llm_tool weather_tool;
weather_tool.function.name = "get_weather";
weather_tool.function.description = "获取指定城市的天气";
weather_tool.function.parameters = json{
    {"type", "object"},
    {"properties", {
        {"city", {{"type", "string"}}}
    }},
    {"required", {"city"}}
};

// 构建请求
std::vector<llm_message> messages = {
    llm_message::user("北京今天天气怎么样？")
};

llm_options opts;
opts.model = "gpt-4o";
opts.tools = {weather_tool};

auto client = create_llm_client({llm_backend_type::_OPENAI, "sk-xxx"});
llm_response resp = client->chat(messages, opts);

// 检查工具调用
if (resp.has_tool_calls()) {
    for (const auto& tc : resp.tool_calls) {
        // tc.function.name == "get_weather"
        // tc.function.arguments == "{\"city\":\"北京\"}"
        // 执行本地函数，将结果追加到 messages
        messages.push_back(llm_message::assistant(resp.content));
        messages.push_back(llm_message::tool(tc.id, R"({"temp":"25°C"})"));
        // 再次请求...
    }
}
```

---

## Vision 示例

```cpp
llm_message msg;
msg.role = llm_role::user;
msg.parts = {
    llm_content_part::make_text("这张图片里有什么？"),
    llm_content_part::make_url("https://example.com/photo.jpg")
};

llm_options opts;
opts.model = "gpt-4o";

auto client = create_llm_client({llm_backend_type::_OPENAI, "sk-xxx"});
llm_response resp = client->chat({msg}, opts);
```

---

## 多后端同时使用

```cpp
auto openai = create_llm_client({llm_backend_type::_OPENAI, "sk-xxx"});
auto anthropic = create_llm_client({llm_backend_type::_ANTHROPIC, "sk-ant-xxx"});

std::vector<llm_message> messages = {llm_message::user("你好")};
llm_options opts;
opts.model = "gpt-4o";

// 同一对话，不同后端
auto r1 = openai->chat(messages, opts);
opts.model = "claude-sonnet-4-20250514";
auto r2 = anthropic->chat(messages, opts);
```

---

## 依赖

| 库 | 用途 | 安装 |
|----|------|------|
| httplib | HTTP 客户端 | `vcpkg install cpp-httplib:x64-windows` |
| nlohmann_json | JSON 序列化 | `vcpkg install nlohmann-json:x64-windows` |

---

## 后续扩展方向

- [ ] 注册表模式替代工厂函数（支持运行时注册新后端）
- [ ] 请求重试策略（指数退避）
- [ ] 请求/响应拦截器（日志、限流）
- [ ] Ollama 后端适配
- [ ] DeepSeek 后端适配
