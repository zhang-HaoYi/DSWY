# AI Client 模块

统一的 LLM（大语言模型）客户端接口，支持多种 AI 服务提供商。

## 模块概述

本模块提供了一套统一的 API 接口，用于与不同的 LLM 服务提供商进行交互。通过工厂模式隐藏各后端 API 差异，支持：

- **对话补全**（Chat Completion）
- **流式输出**（Streaming）
- **多模态内容**（文本、图片）
- **工具调用**（Function Calling）
- **文本向量化**（Embedding，部分后端支持）
- **语音合成**（TTS，MiMo 特有）
- **深度思考**（Thinking，MiMo 特有）
- **联网搜索**（Web Search，MiMo 特有）
- **配置文件 + 环境变量**（优先级：环境变量 > 配置文件 > 默认值）

## 支持的 AI 服务提供商

| 提供商 | 后端类型 | 对话补全 | 流式输出 | 工具调用 | 向量化 | 多模态 | TTS | 深度思考 |
|--------|----------|----------|----------|----------|--------|--------|-----|----------|
| OpenAI | `llm_backend_type::_OPENAI` | ✅ | ✅ | ✅ | ✅ | ✅ | ❌ | ❌ |
| Anthropic | `llm_backend_type::_ANTHROPIC` | ✅ | ✅ | ✅ | ❌ | ✅ | ❌ | ❌ |
| Ollama | `llm_backend_type::_OLLAMA` | ✅ | ✅ | ❌ | ❌ | ❌ | ❌ | ❌ |
| MiMo | `llm_backend_type::_MIMO` | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |

## 文件结构

```
client/
├── client.h            # 统一入口头文件
├── client_base.h       # 客户端抽象基类
├── factory.h           # 工厂类、统一配置、配置管理器
├── types.h             # 核心类型定义
├── openai_backend.h    # OpenAI 后端实现
├── anthropic_backend.h # Anthropic 后端实现
├── ollama_backend.h    # Ollama 后端实现
└── mimo_backend.h      # MiMo 后端实现（小米 AI）

res/
└── llm_config.json     # 独立的 LLM 配置文件（不与 config.json 冲突）
```

## 配置文件

LLM 模块使用独立的配置文件 `res/llm_config.json`，避免与其他模块配置冲突。

```json
{
    "default_backend": "openai",
    "default_model": "gpt-4o",
    "backends": {
        "openai": {
            "api_key": "",
            "base_url": "https://api.openai.com",
            "org_id": "",
            "timeout": 60
        },
        "anthropic": {
            "api_key": "",
            "base_url": "https://api.anthropic.com",
            "api_version": "2023-06-01",
            "timeout": 60
        },
        "ollama": {
            "host": "localhost",
            "port": 11434,
            "timeout": 30
        },
        "mimo": {
            "api_key": "",
            "base_url": "https://api.xiaomimimo.com",
            "default_model": "mimo-v2.5-pro",
            "timeout": 60
        }
    }
}
```

## 环境变量

环境变量优先级高于配置文件，用于覆盖敏感信息或临时切换后端。

| 环境变量 | 说明 | 示例 |
|----------|------|------|
| `LLM_DEFAULT_BACKEND` | 默认后端 | `openai` / `anthropic` / `ollama` / `mimo` |
| `LLM_DEFAULT_MODEL` | 默认模型 | `gpt-4o` |
| `LLM_API_KEY` | 通用 API 密钥 | `sk-xxx` |
| `LLM_BASE_URL` | 通用端点 | `https://api.openai.com` |
| `LLM_TIMEOUT` | 通用超时(秒) | `60` |
| `LLM_OPENAI_API_KEY` | OpenAI API 密钥 | `sk-xxx` |
| `LLM_OPENAI_BASE_URL` | OpenAI 自定义端点 | `https://my-proxy.com` |
| `LLM_OPENAI_ORG_ID` | OpenAI 组织 ID | `org-xxx` |
| `LLM_ANTHROPIC_API_KEY` | Anthropic API 密钥 | `sk-ant-xxx` |
| `LLM_ANTHROPIC_BASE_URL` | Anthropic 自定义端点 | `https://my-proxy.com` |
| `LLM_ANTHROPIC_API_VERSION` | Anthropic API 版本 | `2023-06-01` |
| `LLM_OLLAMA_HOST` | Ollama 主机 | `localhost` |
| `LLM_OLLAMA_PORT` | Ollama 端口 | `11434` |
| `LLM_MIMO_API_KEY` | MiMo API 密钥 | `your-mimo-api-key` |
| `LLM_MIMO_BASE_URL` | MiMo 自定义端点 | `https://api.xiaomimimo.com` |
| `LLM_MIMO_DEFAULT_MODEL` | MiMo 默认模型 | `mimo-v2.5-pro` |

## 快速开始

### 1. 引入头文件

```cpp
#include <AI/client/client.h>
```

### 2. 从配置文件创建客户端（推荐）

```cpp
using namespace AI::llm;

// 使用默认后端（从 llm_config.json 读取 default_backend）
auto client = create_llm_client_from_config();

// 指定后端
auto ollama = create_llm_client_from_config("ollama");

// 指定后端和模型
auto claude = create_llm_client_from_config("anthropic", "claude-3-5-sonnet-20241022");
```

### 3. 手动配置创建客户端

```cpp
// 创建 OpenAI 客户端
llm_config config;
config.type = llm_backend_type::_OPENAI;
config.api_key = "your-openai-api-key";
// config.base_url = "https://api.openai.com";  // 可选
// config.org_id = "your-org-id";               // 可选

auto client = create_llm_client(config);
```

### 4. 使用配置管理器

```cpp
auto& mgr = llm_config_manager::get_instance();
mgr.load();

// 列出所有已配置的后端
auto backends = mgr.list_backends();
for (const auto& name : backends) {
    std::cout << "已配置后端: " << name << std::endl;
}

// 获取指定后端配置
auto config = mgr.get_config("openai");
auto client = create_llm_client(config);
```

### 5. 基础对话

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

### 6. 流式输出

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

### 7. 多模态内容（Vision）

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

### 8. 工具调用（Function Calling）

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

### 9. 文本向量化

```cpp
// 注意：Anthropic 不支持 Embedding API
std::vector<std::string> texts = {"你好世界", "Hello World"};
auto embeddings = client->embedding("text-embedding-3-small", texts);

for (size_t i = 0; i < embeddings.size(); ++i) {
    std::cout << "文本 " << i << " 向量维度: " << embeddings[i].size() << std::endl;
}
```

### 10. 创建 Ollama 客户端（含特有方法）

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

### 11. 创建 MiMo 客户端（含特有方法）

```cpp
// 创建 MiMo 客户端
llm_config config;
config.type = llm_backend_type::_MIMO;
config.api_key = "your-mimo-api-key";
config.default_model = "mimo-v2.5-pro";

auto client = create_llm_client(config);

// 基础对话
llm_options options;
options.model = "mimo-v2.5-pro";
auto response = client->chat(messages, options);
```

### 12. MiMo 深度思考（Thinking）

```cpp
// 使用深度思考模式
auto mimo = std::dynamic_pointer_cast<mimo_client>(client);

llm_options options;
options.model = "mimo-v2.5-pro";

// 启用深度思考
auto response = mimo->chat_with_thinking(messages, options, mimo::thinking_type::enabled);

// 流式深度思考
mimo->chat_stream_with_thinking(messages, [](const llm_stream_chunk& chunk) {
    if (!chunk.delta_reasoning_content.empty()) {
        std::cout << "[思考] " << chunk.delta_reasoning_content << std::flush;
    }
    if (!chunk.delta_content.empty()) {
        std::cout << "[回答] " << chunk.delta_content << std::flush;
    }
    return true;
}, options);
```

### 13. MiMo TTS 语音合成

```cpp
auto mimo = std::dynamic_pointer_cast<mimo_client>(client);

// 基础 TTS
mimo::audio_config audio_cfg;
audio_cfg.format = mimo::audio_format::wav;
audio_cfg.voice = "冰糖";  // 预置音色

auto response = mimo->tts("你好，我是小米 AI 助手。", "mimo-v2.5-tts", audio_cfg);

// 获取音频数据（Base64 编码）
if (!response.audio.data.empty()) {
    // 保存为 WAV 文件
    std::vector<uint8_t> audio_data = base64_decode(response.audio.data);
    std::ofstream file("output.wav", std::ios::binary);
    file.write(reinterpret_cast<char*>(audio_data.data()), audio_data.size());
}

// 流式 TTS
mimo->tts_stream("这是一段流式语音合成测试。", [](const llm_stream_chunk& chunk) {
    if (!chunk.audio_data.empty()) {
        // 处理流式音频数据
        std::cout << "收到音频块: " << chunk.audio_data.size() << " 字节" << std::endl;
    }
    return true;
}, "mimo-v2.5-tts", audio_cfg);

// 语音克隆 TTS（使用音频样本）
std::string sample_base64 = load_audio_sample_as_base64("voice_sample.mp3");
auto clone_response = mimo->tts_voice_clone("这是克隆后的语音。", sample_base64);

// 语音设计 TTS（智能文本优化）
auto design_response = mimo->tts_voice_design("今天天气不错", true);
```

### 14. MiMo 多模态输入

```cpp
auto mimo = std::dynamic_pointer_cast<mimo_client>(client);

llm_options options;
options.model = "mimo-v2.5-pro";

// 图像 URL
auto response = mimo->chat_with_image(messages, "https://example.com/image.png", options);

// 图像 Base64
std::string image_base64 = load_image_as_base64("photo.jpg");
auto response2 = mimo->chat_with_image_base64(messages, image_base64, "image/jpeg", options);
```

### 15. MiMo 完整功能对话

```cpp
auto mimo = std::dynamic_pointer_cast<mimo_client>(client);

llm_options options;
options.model = "mimo-v2.5-pro";
options.temperature = 0.7;

mimo_options mimo_opts;
mimo_opts.thinking = mimo::thinking_type::enabled;
mimo_opts.max_completion_tokens = 8192;

// 完整功能对话
auto response = mimo->chat_mimo(messages, options, mimo_opts);

// 访问推理内容
if (!response.reasoning_content.empty()) {
    std::cout << "推理过程: " << response.reasoning_content << std::endl;
}

// 访问联网搜索结果
for (const auto& ann : response.annotations) {
    std::cout << "引用: " << ann.title << " - " << ann.url << std::endl;
}

// 访问详细用量
std::cout << "推理 Token: " << response.usage_details.reasoning_tokens << std::endl;
std::cout << "缓存 Token: " << response.usage_details.cached_tokens << std::endl;
```

### 16. MiMo 可用模型

| 模型 | 说明 | 特性 |
|------|------|------|
| `mimo-v2.5-pro` | 最新旗舰模型 | 深度思考、多模态、工具调用 |
| `mimo-v2.5` | 高性能模型 | 深度思考、多模态 |
| `mimo-v2-flash` | 快速响应模型 | 深度思考（默认关闭） |
| `mimo-v2-omni` | 全能模型 | 深度思考、多模态、音频输入 |
| `mimo-v2.5-tts` | 语音合成模型 | TTS |
| `mimo-v2.5-tts-voicedesign` | 语音设计模型 | TTS + 智能文本优化 |
| `mimo-v2.5-tts-voiceclone` | 语音克隆模型 | TTS + 音色克隆 |

### 17. MiMo 预置音色

```cpp
// v2.5 TTS 可用音色
auto voices = mimo_voices::v25_voices();
// 返回: {"mimo_default", "冰糖", "茉莉", "苏打", "白桦", "Mia", "Chloe", "Milo", "Dean"}

// v2 TTS 可用音色
auto v2_voices = mimo_voices::v2_voices();
// 返回: {"mimo_default", "default_en", "default_zh"}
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

### llm_config

统一配置结构：

```cpp
struct llm_config {
    llm_backend_type type;       // 后端类型
    std::string api_key;         // API 密钥
    std::string base_url;        // 自定义端点
    int timeout;                 // 超时(秒)
    std::string org_id;          // OpenAI 组织 ID
    std::string api_version;     // Anthropic API 版本
    std::string host;            // Ollama 主机
    int port;                    // Ollama 端口
    std::string default_model;   // 默认模型

    // 从 JSON 反序列化
    static llm_config from_json(const json& j);

    // 从配置文件加载（环境变量覆盖）
    static llm_config load(const std::string& backend = "");

    // 序列化为 JSON
    json to_json() const;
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

1. **配置文件安全**：`llm_config.json` 中的 `api_key` 字段请勿提交到版本控制，建议使用环境变量覆盖
2. **Anthropic 限制**：Anthropic 不支持 Embedding API，调用将抛出异常
3. **Ollama 限制**：Ollama 不支持 Embedding API 和 Function Calling
4. **System 消息处理**：Anthropic API 将 system 消息单独处理，模块已自动适配
5. **流式输出**：回调函数返回 `false` 可中断流式输出
6. **Ollama 特有方法**：`list()`、`pull()`、`generate()` 等方法需要将 `llm_client` 向下转型为 `ollama_client`
7. **配置文件路径**：默认为 `res/llm_config.json`，可通过 `llm_config::get_config_path()` 修改
8. **MiMo 特有功能**：
   - TTS 功能需要使用 TTS 专用模型（`mimo-v2.5-tts` 等）
   - 深度思考功能需要使用思考模型（`mimo-v2.5-pro` 等）
   - 语音克隆需要提供音频样本的 Base64 编码
   - MiMo 特有方法需要将 `llm_client` 向下转型为 `mimo_client`
9. **MiMo 认证方式**：MiMo 使用 `api-key` 请求头而非 `Authorization: Bearer`

## HTTPS 支持

本模块通过 cpp-httplib 和 OpenSSL 支持 HTTPS 连接。

### 依赖要求

- `cpp-httplib[openssl]` - 带 OpenSSL 特性的 httplib
- `OpenSSL` - SSL/TLS 库

### vcpkg 安装

```bash
vcpkg install cpp-httplib[openssl]:x64-windows
vcpkg install openssl:x64-windows
```

### CMake 配置

```cmake
find_package(OpenSSL QUIET)
find_package(httplib QUIET)

if(OpenSSL_FOUND)
    target_compile_definitions(your_target PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(your_target PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()

if(httplib_FOUND)
    target_link_libraries(your_target PRIVATE httplib::httplib)
endif()
```

### 实现说明

MiMo 后端默认使用 `httplib::SSLClient` 进行 HTTPS 连接。在包含 `httplib.h` 之前，模块会定义 `CPPHTTPLIB_OPENSSL_SUPPORT` 宏以启用 SSL 支持。

```cpp
// mimo_backend.h 中的实现
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
    auto client = std::make_unique<httplib::SSLClient>(host_port);
    client->enable_server_certificate_verification(false);  // 可选：禁用证书验证
#else
    auto client = std::make_unique<httplib::Client>(scheme_host_port);
#endif
```

### 注意事项

1. 确保 OpenSSL DLL 文件（`libssl-3-x64.dll`、`libcrypto-3-x64.dll`）在运行时可用
2. 生产环境建议启用证书验证
3. 如遇 "plain HTTP request was sent to HTTPS port" 错误，请检查 OpenSSL 是否正确链接
