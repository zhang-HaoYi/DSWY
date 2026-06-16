# 03 — API 核心字典：类型系统

> `types.h` — 消息、选项、响应、流式块、MiMo 扩展类型

## 命名空间

```
AI::llm            — 核心类型
AI::llm::mimo      — MiMo 扩展类型
```

## `llm_role` — 角色枚举

```cpp
enum class llm_role {
    system,      // 系统提示词
    user,        // 用户输入
    assistant,   // 模型回复
    tool,        // 工具调用结果
    developer    // 开发者指令 (Anthropic 风格)
};
```

| 工具函数 | 说明 |
|----------|------|
| `to_string(llm_role)` | 枚举 → 字符串 |
| `role_from_string(string)` | 字符串 → 枚举 |

---

## `llm_content_part` — 多模态内容块

支持文本、图片、音频、工具结果的统一表示。

```cpp
struct llm_content_part {
    enum class type_t { text, image_url, image_base64, audio_input, tool_result };

    type_t type;
    std::string text;
    std::string image_url;
    std::string image_base64;
    std::string audio_data;       // base64 编码的音频
    std::string audio_format;     // "wav"|"mp3"|"pcm16"
    std::string media_type;       // "image/jpeg" 等 MIME
    std::string tool_call_id;     // tool_result 使用
};
```

### 静态工厂方法

| 方法 | 说明 |
|------|------|
| `make_text(text)` | 纯文本内容块 |
| `make_image_url(url)` | URL 图片（OpenAI 风格） |
| `make_image_base64(data, mime)` | Base64 图片（MiMo/Anthropic 风格） |
| `make_audio_input(data, fmt)` | 音频输入（MiMo 专用） |
| `make_tool_result(call_id, result)` | 工具调用结果 |

### 使用示例

```cpp
// 纯文本消息
auto msg = llm_message::user("你好");

// 多模态消息（图片 + 文本）
llm_message vision_msg;
vision_msg.role = llm_role::user;
vision_msg.parts.push_back(llm_content_part::make_image_url("https://example.com/cat.jpg"));
vision_msg.parts.push_back(llm_content_part::make_text("这张图片里有什么？"));

// 音频输入（MiMo）
llm_message audio_msg;
audio_msg.role = llm_role::user;
audio_msg.parts.push_back(llm_content_part::make_audio_input(base64_audio, "wav"));
```

---

## `llm_message` — 对话消息

```cpp
struct llm_message {
    llm_role role;
    std::string content;                          // 纯文本内容
    std::vector<llm_content_part> parts;          // 多模态内容块
    std::string tool_call_id;                     // tool 角色使用
    bool has_multimodal() const;                  // 是否包含多模态 parts
};
```

### 静态工厂方法

| 方法 | 等价于 |
|------|--------|
| `llm_message::system(text)` | `{llm_role::system, text}` |
| `llm_message::user(text)` | `{llm_role::user, text}` |
| `llm_message::assistant(text)` | `{llm_role::assistant, text}` |
| `llm_message::tool(call_id, result)` | tool 角色 + tool_call_id + content |

> **注意**: 若消息包含多模态内容，应使用 `parts` 而非 `content`。后端实现会优先序列化 `parts`。

---

## `llm_tool` / `llm_tool_call` — 工具调用

```cpp
// 工具定义（发送给模型）
struct llm_tool {
    std::string type = "function";       // 当前仅支持 "function"
    struct function_t {
        std::string name;                // 函数名
        std::string description;         // 函数描述
        json parameters;                 // JSON Schema 参数定义
    } function;
};

// 工具调用（模型返回）
struct llm_tool_call {
    std::string id;                      // 调用 ID
    std::string type = "function";
    struct function_t {
        std::string name;                // 要调用的函数名
        std::string arguments;           // JSON 字符串参数
    } function;
};
```

### 使用示例

```cpp
// 定义工具
llm_tool weather_tool;
weather_tool.function.name = "get_weather";
weather_tool.function.description = "获取指定城市的天气";
weather_tool.function.parameters = {
    {"type", "object"},
    {"properties", {
        {"city", {{"type", "string"}, {"description", "城市名"}}}
    }},
    {"required", {"city"}}
};

// 在 options 中传入
llm_options opts;
opts.tools = {weather_tool};
opts.tool_choice = "auto";

auto resp = client->chat(messages, opts);

// 检查是否有工具调用
if (resp.has_tool_calls()) {
    for (const auto& tc : resp.tool_calls) {
        // tc.function.name == "get_weather"
        // tc.function.arguments == "{\"city\":\"北京\"}"
        // 执行函数后，将结果作为 tool 消息发回
        messages.push_back(llm_message::tool(tc.id, result_json));
    }
}
```

---

## `llm_options` — 请求选项

```cpp
struct llm_options {
    std::string model;                    // 模型名称
    float temperature = 1.0f;             // 温度 [0, 2]
    int max_tokens = 4096;                // 最大生成 token 数
    float top_p = 1.0f;                   // 核采样
    std::vector<std::string> stop;        // 停止序列
    bool stream = false;                  // 是否流式输出
    std::vector<llm_tool> tools;          // 工具定义列表
    std::string tool_choice = "auto";     // 工具选择策略
    float frequency_penalty = 0.0f;       // 频率惩罚
    float presence_penalty = 0.0f;        // 存在惩罚
    std::string response_format;          // 响应格式 ("json_object" 等)
    int top_k = 0;                        // Top-K 采样
    int reasoning_budget = 0;             // 思考链 token 预算 (0=关闭)
    bool include_reasoning = false;       // 响应中包含思考内容
    std::vector<std::string> modalities;  // ["text"] 或 ["text","audio"]
};
```

### 后端支持的选项

| 选项 | OpenAI | Anthropic | Ollama | MiMo | LM Studio |
|------|:------:|:---------:|:------:|:----:|:---------:|
| model | ✅ | ✅ | ✅ | ✅ | ✅ |
| temperature | ✅ | ✅ | ✅ | ✅ | ✅ |
| max_tokens | ✅ | ✅ | ✅ | ✅ | ✅ |
| top_p | ✅ | ✅ | ✅ | ✅ | ✅ |
| stop | ✅ | ✅ | ✅ | ✅ | ✅ |
| tools/tool_choice | ✅ | ✅ | ❌ | ✅ | ✅ |
| frequency_penalty | ✅ | ❌ | ✅ | ✅ | ✅ |
| presence_penalty | ✅ | ❌ | ✅ | ✅ | ✅ |
| response_format | ✅ | ❌ | ❌ | ✅ | ✅ |
| top_k | ❌ | ✅ | ✅ | ✅ | ❌ |
| reasoning_budget | ❌ | ✅ | ❌ | ✅ | ❌ |
| include_reasoning | ❌ | ✅ | ❌ | ✅ | ❌ |
| modalities | ✅ | ❌ | ❌ | ✅ | ❌ |

---

## `llm_response` — 同步响应

```cpp
struct llm_response {
    std::string id;                        // 响应 ID
    std::string model;                     // 实际使用的模型
    std::string content;                   // 生成的文本内容
    std::string reasoning_content;         // 思考链内容 (thinking 模式)
    std::vector<llm_tool_call> tool_calls; // 工具调用列表
    std::string finish_reason;             // "stop" | "length" | "tool_calls"
    std::string error;                     // 错误消息 (非空=出错)
    bool done = false;                     // 是否完成
    int prompt_tokens = 0;                 // 输入 token 数
    int completion_tokens = 0;             // 输出 token 数
    int total_tokens = 0;                  // 总 token 数
    bool has_tool_calls() const;           // 是否包含工具调用
};
```

### 错误处理

```cpp
auto resp = client->chat(messages, opts);
if (!resp.error.empty()) {
    // 请求失败
    std::cerr << "Error: " << resp.error << std::endl;
}
```

---

## `llm_stream_chunk` — 流式块

```cpp
struct llm_stream_chunk {
    std::string id;                        // 响应 ID (首块包含)
    std::string model;                     // 模型名称 (首块包含)
    std::string delta_content;             // 增量文本内容
    std::string delta_reasoning_content;   // 增量思考内容
    std::string delta_role;                // 角色 (首块包含)
    std::vector<llm_tool_call> delta_tool_calls; // 工具调用增量
    std::string finish_reason;             // 结束原因 (最后块)
    bool done = false;                     // 流是否结束
    std::string error;                     // 错误消息
    int prompt_tokens = 0;                 // 用法统计 (最后块)
    int completion_tokens = 0;
    int total_tokens = 0;
    std::string audio_data;                // 音频数据 (MiMo TTS)
    std::string audio_id;                  // 音频 ID
    std::string final_text_preview;        // 最终文本预览
};
```

### 流式回调

```cpp
client->chat_stream(messages, [](const llm_stream_chunk& chunk) -> bool {
    if (!chunk.error.empty()) {
        std::cerr << "Stream error: " << chunk.error << std::endl;
        return false;  // 中断流
    }
    if (chunk.done) {
        std::cout << "\n[Done, tokens: " << chunk.total_tokens << "]" << std::endl;
        return false;
    }
    std::cout << chunk.delta_content << std::flush;
    return true;  // 继续接收
}, opts);
```

---

## MiMo 扩展类型 (`AI::llm::mimo`)

### `mimo::audio_format`

```cpp
enum class audio_format { wav, mp3, pcm, pcm16 };
```

### `mimo::thinking_type`

```cpp
enum class thinking_type { enabled, disabled };
```

### `mimo::audio_config`

```cpp
struct audio_config {
    audio_format format = audio_format::wav;
    std::string voice;                          // 音色
    bool optimize_text_preview = false;         // 是否优化文本预览
};
```

### `mimo::web_search_annotation`

```cpp
struct web_search_annotation {
    std::string url;
    std::string title;
    std::string summary;
    std::string site_name;
    std::string logo_url;
    std::string publish_time;
    std::string type;
    static web_search_annotation from_json(const json& j);
};
```

### `mimo::audio_response`

```cpp
struct audio_response {
    std::string id;              // 音频 ID
    std::string data;            // base64 编码音频
    std::string transcript;      // 转写文本
    double expires_at = 0.0;    // 过期时间戳
};
```

### `mimo::usage_details`

```cpp
struct usage_details {
    int prompt_tokens = 0;
    int completion_tokens = 0;
    int total_tokens = 0;
    int reasoning_tokens = 0;
    int cached_tokens = 0;
    int audio_tokens = 0;
    int image_tokens = 0;
    int video_tokens = 0;
    int web_search_tool_usage = 0;
    int web_search_page_usage = 0;
};
```

### `mimo_options`

```cpp
struct mimo_options {
    mimo::thinking_type thinking = mimo::thinking_type::enabled;
    mimo::audio_config audio;
    bool enable_web_search = false;
    int max_completion_tokens = 0;
};
```

---

## 辅助函数

```cpp
// SSE 数据行提取
inline std::string parse_sse_data_line(const std::string& line);
// 输入: "data: {\"choices\":[...]}"  →  输出: "{\"choices\":[...]}"

// JSON 序列化
inline void to_json(json& j, const llm_response& r);
```
