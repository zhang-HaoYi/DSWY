# AI Client 模块

统一的 LLM（大语言模型）客户端接口，支持多种 AI 服务提供商。

## 模块概述

本模块提供了一套统一的 API 接口，用于与不同的 LLM 服务提供商进行交互。通过工厂模式隐藏各后端 API 差异，支持：

- **对话补全**（Chat Completion）
- **流式输出**（Streaming）
- **多模态内容**（文本、图片）
- **工具调用**（Function Calling）
- **文本向量化**（Embedding，部分后端支持）

## 支持的 AI 服务提供商

| 提供商 | 后端类型 | 对话补全 | 流式输出 | 工具调用 | 向量化 | 多模态 |
|--------|----------|----------|----------|----------|--------|--------|
| OpenAI | `llm_backend_type::_OPENAI` | ✅ | ✅ | ✅ | ✅ | ✅ |
| Anthropic | `llm_backend_type::_ANTHROPIC` | ✅ | ✅ | ✅ | ❌ | ✅ |
| Ollama | `llm_backend_type::_OLLAMA` | ✅ | ✅ | ❌ | ❌ | ❌ |

## 文件结构

```
client/
├── client.h            # 统一入口头文件
├── client_base.h       # 客户端抽象基类
├── factory.h           # 工厂类与统一配置
├── types.h             # 核心类型定义
├── openai_backend.h    # OpenAI 后端实现
├── anthropic_backend.h # Anthropic 后端实现
└── ollama_backend.h    # Ollama 后端实现
```

## 快速开始

### 1. 引入头文件

```cpp
#include <AI/client/client.h>
```

### 2. 创建客户端

```cpp
using namespace AI::llm;

// 创建 OpenAI 客户端
llm_config config;
config.type = llm_backend_type::_OPENAI;
config.api_key = "your-openai-api-key";
// config.base_url = "https://api.openai.com";  // 可选，默认值
// config.org_id = "your-org-id";               // 可选

auto client = create_llm_client(config);
```

### 3. 基础对话

```cpp
// 构建消息
std::vector<llm_message> messages;
messages.push_back(llm_message::system("你是一个有帮助的助手。"));
messages.push_back(llm_message::user("你好，请介绍一下自己。"));

// 设置选项
llm_options options;
options.model = "gpt-4o";
options.max_tokens = 1024;
options.temperature = 0.7;

// 发送请求
llm_response response = client->chat(messages, options);

// 处理响应
std::cout << "回复: " << response.content << std::endl;
std::cout << "Token 用量: " << response.total_tokens << std::endl;
```

### 4. 流式输出

```cpp
client->chat_stream(messages, [](const llm_stream_chunk& chunk) {
    if (chunk.done) {
        std::cout << "\n[完成]" << std::endl;
        return false;
    }
    std::cout << chunk.delta_content << std::flush;
    return true;  // 返回 true 继续，false 中断
}, options);
```

### 5. 多模态内容（Vision）

```cpp
std::vector<llm_message> messages;
messages.push_back(llm_message::user("这张图片里有什么？"));

// 添加图片内容
llm_message msg(llm_role::user, "");
msg.parts.push_back(llm_content_part::make_image_url("https://example.com/image.png"));
msg.parts.push_back(llm_content_part::make_text("请描述这张图片"));
messages.push_back(msg);

llm_options options;
options.model = "gpt-4o";

auto response = client->chat(messages, options);
```

### 6. 工具调用（Function Calling）

```cpp
// 定义工具
llm_tool tool;
tool.type = "function";
tool.function.name = "get_weather";
tool.function.description = "获取指定城市的天气信息";
tool.function.parameters = R"({
    "type": "object",
    "properties": {
        "city": {
            "type": "string",
            "description": "城市名称"
        }
    },
    "required": ["city"]
})"_json;

llm_options options;
options.model = "gpt-4o";
options.tools.push_back(tool);
options.tool_choice = "auto";

std::vector<llm_message> messages;
messages.push_back(llm_message::user("北京今天天气怎么样？"));

auto response = client->chat(messages, options);

// 检查是否需要调用工具
if (response.has_tool_calls()) {
    for (const auto& call : response.tool_calls) {
        std::cout << "工具: " << call.function.name << std::endl;
        std::cout << "参数: " << call.function.arguments << std::endl;
    }
}
```

### 7. 文本向量化

```cpp
// 注意：Anthropic 不支持 Embedding API
std::vector<std::string> texts = {"你好世界", "Hello World"};
auto embeddings = client->embedding("text-embedding-3-small", texts);

for (size_t i = 0; i < embeddings.size(); ++i) {
    std::cout << "文本 " << i << " 向量维度: " << embeddings[i].size() << std::endl;
}
```

### 8. 创建 Anthropic 客户端

```cpp
llm_config config;
config.type = llm_backend_type::_ANTHROPIC;
config.api_key = "your-anthropic-api-key";
// config.api_version = "2023-06-01";  // 可选，默认值

auto client = create_llm_client(config);

llm_options options;
options.model = "claude-3-5-sonnet-20241022";
options.max_tokens = 1024;

auto response = client->chat(messages, options);
```

### 9. 创建 Ollama 客户端

```cpp
llm_config config;
config.type = llm_backend_type::_OLLAMA;
config.host = "localhost";   // 可选，默认值
config.port = 11434;         // 可选，默认值

auto client = create_llm_client(config);

llm_options options;
options.model = "llama3";
options.temperature = 0.7;

auto response = client->chat(messages, options);
std::cout << response.content << std::endl;

// 使用 Ollama 特有方法（需要向下转型）
auto ollama = std::dynamic_pointer_cast<ollama_client>(client);

// 列出可用模型
auto models = ollama->list();
for (const auto& m : models) {
    std::cout << m.name << " (" << m.size << " bytes)" << std::endl;
}

// 拉取模型
ollama->pull("llama3");

// 原始 generate API
auto resp = ollama->generate("llama3", "讲一个笑话");
std::cout << resp.content << std::endl;
```

## 核心类型说明

### llm_message

消息结构，支持系统、用户、助手和工具角色：

```cpp
struct llm_message {
    llm_role role;                           // 角色
    std::string content;                     // 文本内容
    std::vector<llm_content_part> parts;     // 多模态内容块
    std::string tool_call_id;                // 工具调用 ID

    // 静态工厂方法
    static llm_message system(const std::string& text);
    static llm_message user(const std::string& text);
    static llm_message assistant(const std::string& text);
    static llm_message tool(const std::string& call_id, const std::string& result);
};
```

### llm_options

请求选项配置：

| 字段 | 类型 | 说明 |
|------|------|------|
| `model` | `string` | 模型名称 |
| `temperature` | `float` | 温度参数（0-2） |
| `max_tokens` | `int` | 最大输出 Token 数 |
| `top_p` | `float` | Top-p 采样 |
| `top_k` | `int` | Top-k 采样（Anthropic） |
| `stop` | `vector<string>` | 停止词序列 |
| `stream` | `bool` | 是否流式输出 |
| `tools` | `vector<llm_tool>` | 工具定义列表 |
| `tool_choice` | `string` | 工具调用策略 |
| `frequency_penalty` | `float` | 频率惩罚（OpenAI） |
| `presence_penalty` | `float` | 存在惩罚（OpenAI） |
| `response_format` | `string` | 响应格式 |

### llm_response

统一响应结构：

```cpp
struct llm_response {
    std::string id;                    // 响应 ID
    std::string model;                 // 使用的模型
    std::string content;               // 回复内容
    std::vector<llm_tool_call> tool_calls;  // 工具调用列表
    std::string finish_reason;         // 结束原因
    int prompt_tokens;                 // 输入 Token 数
    int completion_tokens;             // 输出 Token 数
    int total_tokens;                  // 总 Token 数
};
```

## 依赖关系

```
┌─────────────────────────────────────────────────────────┐
│                      client.h                           │
│                    (统一入口)                            │
└─────────────────────────────────────────────────────────┘
                           │
           ┌───────────────┼───────────────┐
           │               │               │
           ▼               ▼               ▼
    ┌──────────┐    ┌──────────┐    ┌────────────┐
    │ factory  │    │ types.h  │    │client_base │
    └──────────┘    └──────────┘    └────────────┘
           │                               │
           │          ┌────────────────────┤
           ▼          ▼                    ▼
    ┌──────────────┐ ┌────────────────┐ ┌────────────────┐
    │openai_backend│ │anthropic_backend│ │ ollama_backend │
    └──────────────┘ └────────────────┘ └────────────────┘
```

### 外部依赖

| 库 | 用途 | 头文件 |
|---|------|--------|
| `nlohmann/json` | JSON 解析与构建 | `<nlohmann/json.hpp>` |
| `cpp-httplib` | HTTP 客户端 | `<httplib.h>` |

## 错误处理

模块使用异常进行错误处理：

```cpp
try {
    auto response = client->chat(messages, options);
} catch (const std::runtime_error& e) {
    std::cerr << "请求失败: " << e.what() << std::endl;
}
```

常见异常情况：
- API Key 为空
- 网络连接失败
- HTTP 状态码非 200
- JSON 解析失败
- 不支持的操作（如 Anthropic Embedding）

## 注意事项

1. **API Key 安全**：请勿将 API Key 硬编码到代码中，建议使用环境变量或配置文件
2. **Anthropic 限制**：Anthropic 不支持 Embedding API，调用将抛出异常
3. **Ollama 限制**：Ollama 不支持 Embedding API 和 Function Calling
4. **System 消息处理**：Anthropic API 将 system 消息单独处理，模块已自动适配
5. **流式输出**：回调函数返回 `false` 可中断流式输出
6. **Ollama 特有方法**：`list()`、`pull()`、`generate()` 等方法需要将 `llm_client` 向下转型为 `ollama_client`
