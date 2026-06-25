# 07 — 高级指南

## 自定义后端开发

### 添加新后端的步骤

```
1. 定义配置结构 (config struct)
2. 实现 llm_client 子类（声明能力 + 实现虚方法）
3. 在 factory.cpp 注册
4. 在 client.h 添加 #include
5. 在 CMakeLists.txt 添加源文件
```

### 模板代码

```cpp
// include/AI/client/my_backend.h
#pragma once
#include <AI/client/client_base.h>

namespace AI::llm {

class my_client : public llm_client {
public:
    struct config {
        std::string api_key;
        std::string base_url;
        int timeout = 60;
    };

    explicit my_client(const config& cfg)
        : m_http(cfg.base_url, cfg.timeout)
        , m_config(cfg) {}

    std::string name() const override { return "my_backend"; }

    uint64_t capabilities() const override {
        return CHAT | CHAT_STREAM;
    }

    bool is_available() const override {
        try {
            auto resp = m_http.get("/health");
            return resp.value("status", "") == "ok";
        } catch (...) {
            return false;
        }
    }

    llm_response chat(const std::vector<llm_message>& messages,
                      const llm_options& options) override {
        // 1. 尝试缓存
        auto key = make_cache_key(m_config.base_url, messages, options);
        if (auto cached = try_cache(key)) return *cached;

        // 2. 构建请求 JSON
        nlohmann::json body = {
            {"model", options.model},
            {"messages", serialize_messages(messages)},
            {"temperature", options.temperature},
            {"max_tokens", options.max_tokens}
        };

        // 3. 发送请求
        auto resp_json = m_http.post("/v1/chat", body);

        // 4. 解析响应
        llm_response resp;
        resp.content = resp_json["choices"][0]["message"]["content"];
        resp.model = resp_json.value("model", "");
        resp.done = true;

        // 5. 存入缓存
        store_cache(key, resp);
        return resp;
    }

    void chat_stream(const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options) override {
        nlohmann::json body = {
            {"model", options.model},
            {"messages", serialize_messages(messages)},
            {"stream", true}
        };

        llm_sse_parser parser;
        sse_callbacks cbs;
        cbs.on_chunk = [&callback](const llm_stream_chunk& chunk) {
            callback(chunk);
        };
        cbs.on_done = [&callback](const std::string&) {
            llm_stream_chunk done;
            done.done = true;
            callback(done);
        };
        cbs.on_error = [&callback](const std::string& err) {
            llm_stream_chunk err_chunk;
            err_chunk.error = err;
            callback(err_chunk);
        };

        m_http.post_stream("/v1/chat", body,
            [&parser, &cbs](const llm_stream_chunk& chunk) {
                if (!chunk.error.empty()) {
                    cbs.on_error(chunk.error);
                    return false;
                }
                cbs.on_chunk(chunk);
                return !chunk.done;
            });
    }

private:
    llm_http_client m_http;
    config m_config;
};

} // namespace AI::llm
```

### 注册新后端

```cpp
// src/AI/client/factory.cpp — 在现有注册末尾添加

#include <AI/client/my_backend.h>

static void register_my_backend() {
    llm_factory_registry::instance().register_backend("my_backend",
        [](const llm_config& c) -> std::shared_ptr<llm_client> {
            my_client::config mc;
            mc.api_key = c.api_key;
            mc.base_url = c.base_url;
            mc.timeout = c.timeout;
            return std::make_shared<my_client>(mc);
        });
}

static bool _registered_my = (register_my_backend(), true);
```

---

## SSE 流式对接详解

### 四种 SSE 格式的区别

```
┌───────────────────────────────────────────────────────────────┐
│ OpenAI / MiMo 格式                                           │
│ data: {"id":"chatcmpl-xxx","choices":[{"delta":{"content":"A"}}]}│
│ data: {"id":"chatcmpl-xxx","choices":[{"delta":{"content":"B"}}]}│
│ data: [DONE]                                                   │
│                                                                │
│ Anthropic 格式                                                │
│ event: message_start                                          │
│ data: {"type":"message_start","message":{...}}               │
│                                                                │
│ event: content_block_delta                                    │
│ data: {"type":"content_block_delta","delta":{"text":"Hello"}} │
│                                                                │
│ event: message_stop                                           │
│ data: {"type":"message_stop"}                                  │
│                                                                │
│ Ollama 格式 (非标准 SSE)                                       │
│ {"model":"qwen","response":"Hello"}                           │
│ {"model":"qwen","response":" World"}                          │
│ {"done":true}                                                  │
└───────────────────────────────────────────────────────────────┘
```

### 自动格式检测逻辑

```
首行数据到达
  │
  ├── 包含 "choices" → OPENAI 格式
  │     (MiMo 复用 OpenAI 解析器)
  │
  ├── 包含 "type":"content_block_delta" → ANTHROPIC 格式
  │
  ├── 包含 "response" 且无 "choices" → OLLAMA 格式
  │
  └── 以上都不匹配 → UNKNOWN (跳过)
```

### 关键差异处理

| 特性 | OpenAI/MiMo | Anthropic | Ollama |
|------|-------------|-----------|--------|
| 前缀 | `data: ` | `data: ` + `event: ` | 无前缀 (JSON Lines) |
| 流结束 | `data: [DONE]` | `event: message_stop` | `{"done":true}` |
| 增量字段 | `delta.content` | `delta.text` | `response` |
| 角色 | `delta.role` (首块) | `message.role` (message_start) | 无 |
| usage | 最后块 `usage` | 最后块 `usage` | 最后块 `eval_count` |

---

## 缓存策略

### 缓存键生成

```cpp
// SHA-256(model + messages_json + options_json)
std::string key = llm_cache::make_key("gpt-4o", messages, options);

// 生成规则：
// 1. 序列化 messages 为 JSON
// 2. 序列化 options 为 JSON（忽略 stream 和 response_format）
// 3. 拼接 model + messages_json + options_json
// 4. SHA-256 哈希
```

### 缓存失效时机

| 事件 | 处理 |
|------|------|
| 单条目 TTL 到期 | 读取时惰性清理 |
| `cache->clear()` | 清空全部 |
| `cache->invalidate("gpt-4o")` | 按模型名批量失效 |
| LRU 淘汰 | 缓存满时淘汰最久未访问条目 |

### 推荐配置

```cpp
// 高频低延迟场景
auto cache = std::make_shared<llm_cache>(
    2048,                    // 2048 条目
    std::chrono::minutes(10) // 10 分钟 TTL
);

// 离线 / 批处理场景
auto cache = std::make_shared<llm_cache>(
    8192,                    // 8192 条目
    std::chrono::hours(24)   // 24 小时 TTL
);
cache->load_from_disk("cache/batch_responses.json");
cache->set_auto_persist("cache/batch_responses.json", std::chrono::minutes(1));
```

---

## 多后端并发模式

### 模式选择指南

| 场景 | 推荐模式 | 说明 |
|------|----------|------|
| 指定模型的固定调用 | `chat(backend)` | 直接按名路由 |
| 选择最优响应 | `chat_all()` | 并发查询，人工选择 |
| 追求最低延迟 | `chat_race()` | 第一个完成即返回 |
| 对比不同模型 | `chat_all()` | 同一问题并发多后端 |
| 容错切换 | `chat_race(timeout)` | 主后端超时自动切换 |

### 竞速模式详解

```cpp
// 设置 10 秒超时
auto resp = pool.chat_race(messages, opts, std::chrono::seconds(10));

if (resp.error.empty()) {
    // 成功 — 来自最快的后端
    std::cout << "从 " << resp.model << " 收到回复" << std::endl;
} else {
    // 所有后端均超时或失败
    std::cerr << "所有后端超时: " << resp.error << std::endl;
}
```

### 广播 + 流式

```cpp
// 同时从多个后端接收流式输出
pool.chat_all_stream(messages,
    [](std::string_view name, const llm_stream_chunk& chunk) {
        if (chunk.done) {
            std::cout << "\n--- " << name << " 完成 ---" << std::endl;
            return;
        }
        std::cout << "[" << name << "] " << chunk.delta_content;
    }, opts);
```

---

## 配置文件热更新

### 方式 1: 重新加载

```cpp
auto& mgr = llm_config_manager::get_instance();

// 定时或手动触发重新加载
mgr.load();

// 重新获取配置并创建客户端
auto config = mgr.get_config("openai");
auto client = create_llm_client(config);
```

### 方式 2: 监听文件变化

```cpp
// 在应用中启动后台线程监听配置文件变化
std::thread([&mgr]() {
    auto last_write = std::filesystem::last_write_time("res/llm_config.json");
    while (running) {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        auto current = std::filesystem::last_write_time("res/llm_config.json");
        if (current > last_write) {
            mgr.load();
            last_write = current;
            // 通知应用层配置已更新
            on_config_updated();
        }
    }
}).detach();
```

---

## 工具调用 (Function Calling) 完整流程

```cpp
// 1. 定义工具
std::vector<llm_tool> tools;

llm_tool search_tool;
search_tool.function.name = "web_search";
search_tool.function.description = "搜索互联网";
search_tool.function.parameters = {
    {"type", "object"},
    {"properties", {
        {"query", {{"type", "string"}, {"description", "搜索关键词"}}}
    }},
    {"required", {"query"}}
};
tools.push_back(search_tool);

// 2. 发起对话
llm_options opts;
opts.model = "gpt-4o";
opts.tools = tools;
opts.tool_choice = "auto";

std::vector<llm_message> messages = {
    llm_message::user("今天北京的天气怎么样？")
};

auto resp = client->chat(messages, opts);

// 3. 处理工具调用
if (resp.has_tool_calls()) {
    for (const auto& tc : resp.tool_calls) {
        // tc.function.name == "web_search"
        // tc.function.arguments == "{\"query\":\"北京天气\"}"

        // 执行工具
        auto result = execute_web_search(tc.function.arguments);

        // 将工具结果加入对话
        messages.push_back(llm_message::assistant("")); // 占位
        messages.back().tool_calls = resp.tool_calls;
        messages.push_back(llm_message::tool(tc.id, result));
    }

    // 4. 再次调用以获取最终回复
    auto final_resp = client->chat(messages, opts);
    std::cout << final_resp.content << std::endl;
}
```

---

## 深度思考 (Thinking)

### MiMo 后端

```cpp
llm_options opts;
opts.model = "mimo-v2.5-pro";
opts.reasoning_budget = 4096;  // 分配 4096 token 给思考链
opts.include_reasoning = true;  // 在响应中包含思考内容

auto resp = client->chat(messages, opts);

// 推理过程
std::cout << "思考过程: " << resp.reasoning_content << std::endl;
// 最终答案
std::cout << "回答: " << resp.content << std::endl;
```

### 通过 extended_call

```cpp
nlohmann::json params = {
    {"messages", messages},
    {"options", opts},
    {"mimo_options", {
        {"thinking", "enabled"},
        {"max_completion_tokens", 8192}
    }}
};
auto result = client->extended_call("chat_thinking", params);
```
