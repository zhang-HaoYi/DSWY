# AI 客户端框架重构方案 v2

## 目标

1. **API 简化** — 消除 downcast，能力声明 + `extended_call` 统一扩展
2. **全 HTTPS** — 移除 HTTP，统一 `httplib::SSLClient`
3. **全模型覆盖** — 嵌入/TTS/思考链/视觉/音频输入/工具调用/模型管理
4. **多后端并发** — 客户端池：按名路由 + 全部查询 + 竞速
5. **LM Studio 后端** — OpenAI 兼容 + 模型管理
6. **缓存优化** — LRU + TTL + 磁盘持久化 + 跨后端共享
7. **混合模式** — `.h` 声明 + `.cpp` 实现（当前纯头文件）

---

## 目录变更

```
include/AI/client/
├── client.h               ✅ 不变 (include-all)
├── types.h                ⚠️ 增强 (reasoning_content, AUDIO_INPUT, 新 options)
├── client_base.h          ⚠️ 改造 (能力声明 + extended_call + 缓存集成) ─ 纯头
├── factory.h              ⚠️ 简化 (注册式工厂, map-based config)
├── llm_http_client.h      ⭐ 新增 (统一 HTTPS 客户端)
├── llm_sse_parser.h       ⭐ 新增 (统一 SSE 解析器)
├── llm_cache.h            ⭐ 新增 (LRU + TTL + 磁盘持久化)
├── client_pool.h          ⭐ 新增 (多后端并发池)
├── openai_backend.h       ⚠️ 改造 (llm_http_client + 能力声明)
├── anthropic_backend.h    ⚠️ 改造 (llm_http_client + sse_parser)
├── ollama_backend.h       ⚠️ 改造 (llm_http_client + 能力声明)
├── mimo_backend.h         ⚠️ 改造 (llm_http_client + 能力声明) (~951→~300行)
└── lmstudio_backend.h     ⭐ 新增 (继承 openai_client + 管理接口)

src/AI/client/
├── factory.cpp            ⚠️ 从 factory.h 提取
├── llm_http_client.cpp    ⭐ 新增
├── llm_sse_parser.cpp     ⭐ 新增
├── llm_cache.cpp          ⭐ 新增
├── client_pool.cpp        ⭐ 新增
├── openai_backend.cpp     ⚠️ 从 openai_backend.h 提取
├── anthropic_backend.cpp  ⚠️ 从 anthropic_backend.h 提取
├── ollama_backend.cpp     ⚠️ 从 ollama_backend.h 提取
├── mimo_backend.cpp       ⚠️ 从 mimo_backend.h 提取
└── lmstudio_backend.cpp   ⭐ 新增
```

---

## 类型增强 (types.h)

### llm_response — 新增 reasoning_content
```cpp
struct llm_response {
    std::string content;
    std::string reasoning_content;         // 思考链内容
    std::string model;
    std::vector<llm_tool_call> tool_calls;
    int prompt_tokens = 0;
    int completion_tokens = 0;
    int total_tokens = 0;
    std::string finish_reason;
    std::string error;
    bool done = false;
};
```

### llm_content_part — 新增 AUDIO_INPUT
```cpp
enum class llm_content_type { TEXT, IMAGE_URL, IMAGE_BASE64, AUDIO_INPUT };

struct llm_content_part {
    llm_content_type type = llm_content_type::TEXT;
    std::string text;
    std::string image_url;
    std::string image_base64;
    std::string audio_data;       // base64 编码的音频
    std::string audio_format;     // "wav"|"mp3"|"pcm16"
};
```

### llm_options — 新增思考链/模态配置
```cpp
struct llm_options {
    float temperature = 0.7f;
    float top_p = 0.9f;
    int max_tokens = 2048;
    std::vector<std::string> stop_sequences;
    bool stream = false;
    std::string model;
    int reasoning_budget = 0;        // 思考链 token 预算 (0=关闭)
    bool include_reasoning = false;  // 响应中包含思考内容
    std::string response_format;     // "text"|"json_object"|"json_schema"
    std::vector<std::string> modalities; // ["text"] | ["text","audio"]
};
```

### 删除 mimo_response
- `mimo_response` 的全部字段合并到 `llm_response`
- 保留 `using mimo_response = llm_response;` 并标记 `[[deprecated]]`

---

## 能力声明系统 (client_base.h)

```cpp
class llm_client : public std::enable_shared_from_this<llm_client> {
public:
    enum capability : uint64_t {
        CHAT          = 1ULL << 0,
        CHAT_STREAM   = 1ULL << 1,
        EMBEDDING     = 1ULL << 2,
        VISION        = 1ULL << 3,
        AUDIO_INPUT   = 1ULL << 4,
        TTS           = 1ULL << 5,
        THINKING      = 1ULL << 6,
        TOOLS         = 1ULL << 7,
        STRUCTURED_OUTPUT = 1ULL << 8,
        LIST_MODELS   = 1ULL << 9,
        PULL_MODEL    = 1ULL << 10,
        MANAGE_MODEL  = 1ULL << 11,
    };

    virtual uint64_t capabilities() const = 0;
    bool has(capability c) const;

    // 核心接口
    virtual llm_response chat(const std::vector<llm_message>& messages,
                              const llm_options& options = {}) = 0;
    virtual std::unique_ptr<llm_stream> chat_stream(
        const std::vector<llm_message>& messages,
        const llm_options& options = {});
    virtual llm_response embedding(const std::vector<std::string>& inputs,
                                   const std::string& model = "");

    // 缓存集成
    void set_cache(std::shared_ptr<llm_cache> cache);
    std::shared_ptr<llm_cache> get_cache() const;

    // 统一扩展调用 — 消除 downcast
    virtual nlohmann::json extended_call(std::string_view method,
                                         const nlohmann::json& params);
};
```

### 各后端 capability 返回值
| 后端 | capabilities |
|------|-------------|
| openai_client | CHAT\|CHAT_STREAM\|EMBEDDING\|VISION\|TOOLS\|STRUCTURED_OUTPUT |
| anthropic_client | CHAT\|CHAT_STREAM\|VISION\|TOOLS\|THINKING\|STRUCTURED_OUTPUT |
| ollama_client | CHAT\|CHAT_STREAM\|LIST_MODELS\|PULL_MODEL |
| mimo_client | CHAT\|CHAT_STREAM\|EMBEDDING\|VISION\|AUDIO_INPUT\|TTS\|TOOLS\|THINKING |
| lmstudio_client | CHAT\|CHAT_STREAM\|EMBEDDING\|VISION\|LIST_MODELS\|MANAGE_MODEL |

### extended_call 统一API
| method | params | returns | 支持后端 |
|--------|--------|---------|---------|
| `embedding` | `{inputs:[...]}` | `{embeddings:[[...]]}` | OpenAI, MiMo, LM Studio |
| `tts` | `{input, voice, format}` | `{audio_data}` | MiMo |
| `chat_thinking` | `{messages:[...], budget:4096}` | `{content, reasoning}` | Anthropic, MiMo |
| `list_models` | `{}` | `{models:[{id,name}]}` | Ollama, LM Studio |
| `pull_model` | `{name}` | `{status}` | Ollama |
| `load_model` | `{model, gpu_layers}` | `{status}` | LM Studio |
| `unload_model` | `{}` | `{status}` | LM Studio |
| `get_load_status` | `{}` | `{loaded, model}` | LM Studio |
| `set_gpu_layers` | `{layers}` | `{status}` | LM Studio |

---

## 统一 HTTPS 客户端 (llm_http_client)

```cpp
class llm_http_client {
public:
    explicit llm_http_client(const std::string& base_url, int timeout_sec = 60);

    // GET/POST/POST流 — 统一 HTTPS 调用
    llm_response post(const std::string& path, const nlohmann::json& body);
    std::unique_ptr<llm_stream> post_stream(const std::string& path,
                                             const nlohmann::json& body);
    nlohmann::json get(const std::string& path);

    // 重试设置
    void set_retry(int max_retries = 3, int base_delay_ms = 1000);

    // SSL 配置
    void set_ca_cert_path(const std::string& path);
    void set_verify_peer(bool verify);

private:
    httplib::SSLClient m_client;
    int m_max_retries = 3;
    int m_base_delay_ms = 1000;
};
```

关键设计：
- 构造时解析 `https://host:port/path`
- 如果前缀为 `http://` → 抛 `std::runtime_error("HTTPS required")`
- 编译时 `#ifndef CPPHTTPLIB_OPENSSL_SUPPORT` → `#error`
- 指数退避: delay = base_delay * 2^attempt
- 连接池: 按 (host, port) 缓存，同一 url 复用

---

## 统一 SSE 解析器 (llm_sse_parser)

```cpp
// 回调类型
using sse_content_callback = std::function<void(const std::string& content,
                                                  const std::string& reasoning)>;
using sse_done_callback = std::function<void(const std::string& finish_reason)>;
using sse_error_callback = std::function<void(const std::string& error)>;

// 解析一行数据
void parse_sse_line(std::string_view line,
                    sse_content_callback on_content,
                    sse_done_callback on_done,
                    sse_error_callback on_error);

// 自动识别格式
enum class sse_format { OPENAI, ANTHROPIC, OLLAMA, MIMO };
sse_format detect_format(const std::string& first_line);
```

设计要点：
- OpenAI: `data: {"choices":[{"delta":{"content":"..."}}]}`
- Anthropic: `event: content_block_delta` + `data: {"delta":{"text":"..."}}`
- Ollama: `{"response":"..."}` (JSON Lines, 无 data: 前缀)
- MiMo: `data: {"choices":[{"delta":{"content":"...","reasoning_content":"..."}}]}`

---

## 缓存系统 (llm_cache)

```cpp
class llm_cache {
public:
    explicit llm_cache(size_t max_entries = 1024,
                       std::chrono::seconds default_ttl = std::chrono::minutes(30));

    // 缓存键 = SHA256(model + messages_json + options_json)
    static std::string make_key(std::string_view model,
                                const std::vector<llm_message>& messages,
                                const llm_options& options);

    // CRUD
    bool get(const std::string& key, llm_response& out);
    void put(const std::string& key, const llm_response& response,
             std::optional<std::chrono::seconds> ttl = std::nullopt);
    void remove(const std::string& key);
    void clear();
    void invalidate(std::string_view model);

    // 磁盘持久化
    bool load_from_disk(const std::string& path);
    bool save_to_disk(const std::string& path);
    void set_auto_persist(const std::string& path,
                          std::chrono::minutes interval = std::chrono::minutes(5));

    // 统计
    struct stats { size_t hits, misses, evictions, entries; };
    stats get_stats() const;

private:
    struct entry {
        llm_response response;
        std::chrono::steady_clock::time_point created;
        std::chrono::seconds ttl;
        size_t access_count = 0;
    };
    std::mutex m_mutex;
    std::unordered_map<std::string, entry> m_map;
    std::list<std::string> m_lru;
    size_t m_max_entries;
    std::chrono::seconds m_default_ttl;
    // ...
};
```

TTL 策略：
- chat response: 30 分钟
- embedding: 24 小时
- 流式响应不缓存（仅完整响应）

---

## 多后端并发池 (client_pool)

```cpp
class llm_client_pool {
public:
    // 注册/移除后端
    void add_backend(std::string_view name, std::shared_ptr<llm_client> client);
    void remove_backend(std::string_view name);
    std::shared_ptr<llm_client> get_backend(std::string_view name);

    // 按名路由
    llm_response chat(std::string_view backend_name,
                      const std::vector<llm_message>& messages,
                      const llm_options& options = {});

    // 全部查询
    std::vector<std::pair<std::string, llm_response>> chat_all(
        const std::vector<llm_message>& messages,
        const llm_options& options = {});

    // 竞速 — 取最先完整响应
    llm_response chat_race(const std::vector<llm_message>& messages,
                           const llm_options& options = {});

    // 流式 — 按名路由
    std::unique_ptr<llm_stream> chat_stream(
        std::string_view backend_name,
        const std::vector<llm_message>& messages,
        const llm_options& options = {});

    // 批量创建
    static llm_client_pool create_from_configs(
        const std::vector<llm_config>& configs);

    // 共享缓存
    void set_cache(std::shared_ptr<llm_cache> cache);

private:
    std::unordered_map<std::string, std::shared_ptr<llm_client>> m_clients;
    std::shared_ptr<llm_cache> m_cache;
    std::mutex m_mutex;
};
```

竞速实现：
- `std::jthread` 池，`std::promise` + `std::future`
- 第一个完成的 `set_value`，其他线程检查 `future` 状态后退出
- 超时保护：3 秒后所有未完成线程取消

---

## LM Studio 后端

```cpp
class lmstudio_client : public openai_client {
public:
    explicit lmstudio_client(const llm_config& config);

    // 默认: https://localhost:1234/v1
    static llm_config make_default_config();

    uint64_t capabilities() const override;
    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;

private:
    // 特有端点
    nlohmann::json list_models();          // GET /v1/models
    nlohmann::json load_model(const std::string& model, int gpu_layers);
    nlohmann::json unload_model();
    nlohmann::json get_load_status();
    nlohmann::json set_gpu_layers(int layers);
};
```

---

## 实施阶段和顺序

### 阶段 1: 基础设施
- 1a: types.h 增强
- 1b: client_base.h 能力声明 + extended_call + 缓存集成
- 1c: llm_http_client 统一 HTTPS
- 1d: llm_sse_parser 统一 SSE

### 阶段 2: 缓存系统
- 2a: llm_cache LRU + TTL + 磁盘持久化

### 阶段 3: 工厂重构
- 3a: factory.h 注册式工厂 + map-based config

### 阶段 4: 后端逐一改造 (OpenAI → Anthropic → Ollama → MiMo)
- 4a: openai_backend
- 4b: anthropic_backend
- 4c: ollama_backend
- 4d: mimo_backend

### 阶段 5: 新后端
- 5a: lmstudio_backend

### 阶段 6: 并发池
- 6a: client_pool

### 阶段 7: 收尾
- 7a: CMakeLists.txt 混合模式
- 7b: client.h 统一入口
- 7c: 测试编译 + ai_cli 适配

## 向后兼容

| v1 API | v2 对应 | 兼容状态 |
|--------|---------|---------|
| `create_llm_client(config)` | 签名不变 | ✅ |
| `client->chat(...)` | 签名不变 | ✅ |
| `client->chat_stream(...)` | 签名不变 | ✅ |
| `client->embedding(...)` | 签名不变 | ✅ |
| `dynamic_pointer_cast<ollama_client>` | `extended_call("pull_model", ...)` | ❌ 需修改 |
| `mimo_client::tts()` | `extended_call("tts", ...)` | ❌ 需修改 |
| `mimo_client::chat_with_thinking()` | `extended_call("chat_thinking", ...)` | ❌ 需修改 |
| `llm_config.backend_type` (enum) | → `std::string` + map | ⚠️ 源兼容 |
| `mimo_response` | → `llm_response` | `[[deprecated]]` alias |
