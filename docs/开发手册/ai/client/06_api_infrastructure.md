# 06 — API 核心字典：基础设施

> `llm_http_client.h` / `llm_sse_parser.h` / `llm_cache.h` / `client_pool.h`

---

## 1. `llm_http_client` — 统一 HTTPS 客户端

> 强制 HTTPS：编译时检查 `CPPHTTPLIB_OPENSSL_SUPPORT`，缺少 OpenSSL 直接编译报错。

```cpp
class llm_http_client {
public:
    explicit llm_http_client(const std::string& base_url, int timeout_sec = 60);
    ~llm_http_client();

    // 禁止拷贝，允许移动
    llm_http_client(const llm_http_client&) = delete;
    llm_http_client(llm_http_client&&) noexcept;

    // —— 核心请求 ——

    nlohmann::json post(const std::string& path, const nlohmann::json& body);

    void post_stream(const std::string& path,
                     const nlohmann::json& body,
                     std::function<bool(const llm_stream_chunk&)> callback);

    nlohmann::json get(const std::string& path);

    // —— 配置 ——

    void set_retry(int max_retries, int base_delay_ms = 1000);
    void set_ca_cert_path(const std::string& path);
    void set_verify_peer(bool verify);

    // —— 自定义请求头（如 Authorization: Bearer xxx）——
    void set_default_header(const std::string& key, const std::string& value);

    // —— 响应头 ——

    std::string get_response_header(const std::string& name) const;
};
```

### 重试策略

指数退避重试，参数可通过 `set_retry()` 自定义：

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `max_retries` | 3 | 最大重试次数 |
| `base_delay_ms` | 1000 | 基础延迟（毫秒） |

重试延迟 = `base_delay_ms * 2^attempt` (0, 1s, 2s, 4s...)

### 认证头

通过 `set_default_header()` 设置全局默认请求头，所有后续请求自动携带：

```cpp
llm_http_client http("https://api.openai.com", 60);
// OpenAI / MiMo / LMStudio
http.set_default_header("Authorization", "Bearer sk-xxxxx");
// Anthropic
http.set_default_header("x-api-key", "sk-ant-xxxxx");
```

**注意**：后端实现类（openai_client / mimo_client / anthropic_client）在构造时会自动调用 `set_default_header()` 设置认证头，无需手动设置。仅在自定义场景下需要直接操作 `llm_http_client`。

### 使用示例

```cpp
// 创建客户端
llm_http_client http("https://api.openai.com", 60);
http.set_retry(3, 1000);

// POST 请求
nlohmann::json body = {
    {"model", "gpt-4o"},
    {"messages", messages_array}
};
nlohmann::json response = http.post("/v1/chat/completions", body);

// 流式请求
http.post_stream("/v1/chat/completions", body,
    [](const llm_stream_chunk& chunk) -> bool {
        std::cout << chunk.delta_content << std::flush;
        return !chunk.done;
    });

// GET 请求
nlohmann::json models = http.get("/v1/models");
```

---

## 2. `llm_sse_parser` — 统一 SSE 解析器

自动识别四种 SSE 格式，输出统一的 `llm_stream_chunk`。

### 格式识别

```cpp
enum class sse_format {
    OPENAI,      // data: {"choices":[{"delta":{"content":"..."}}]}
    ANTHROPIC,   // event: content_block_delta \n data: {...}
    OLLAMA,      // {"response":"..."} (JSON Lines, 无 data: 前缀)
    MIMO,        // data: {"choices":[{"delta":{"content":"...","reasoning_content":"..."}}]}
    UNKNOWN
};
```

### 回调结构

```cpp
struct sse_callbacks {
    std::function<void(const llm_stream_chunk&)> on_chunk;   // 每个数据块
    std::function<void(const std::string&)> on_done;         // 流结束
    std::function<void(const std::string&)> on_error;        // 错误
};
```

### API

```cpp
class llm_sse_parser {
public:
    llm_sse_parser();

    // 检测格式（基于首行数据）
    sse_format detect_format(const std::string& first_data) const;

    // 逐行解析（传入不含 "data: " 前缀的纯内容）
    void parse_line(const std::string& data_line, const sse_callbacks& callbacks);

    // 解析累积 buffer（Ollama 等非 SSE 前缀流）
    void parse_buffer(const std::string& buffer, const sse_callbacks& callbacks);

    // 重置状态（新流开始前调用）
    void reset();

    // —— 静态解析方法（可独立使用）——

    static llm_stream_chunk parse_openai_chunk(const nlohmann::json& j);
    static llm_stream_chunk parse_anthropic_chunk(const std::string& event_type, const nlohmann::json& j);
    static llm_stream_chunk parse_ollama_chunk(const nlohmann::json& j);
};
```

### 使用示例

```cpp
llm_sse_parser parser;
sse_callbacks callbacks;

callbacks.on_chunk = [](const llm_stream_chunk& chunk) {
    std::cout << chunk.delta_content << std::flush;
};

callbacks.on_done = [](const std::string& msg) {
    std::cout << "\n[Done]" << std::endl;
};

callbacks.on_error = [](const std::string& err) {
    std::cerr << "Error: " << err << std::endl;
};

// 逐行解析
std::string line;
while (std::getline(stream, line)) {
    if (line.substr(0, 6) == "data: ") {
        parser.parse_line(line.substr(6), callbacks);
    }
}

// 重置以复用
parser.reset();
```

---

## 3. `llm_cache` — LRU + TTL 缓存

线程安全的 LLM 响应缓存，支持磁盘持久化和自动定时保存。

### 核心特性

| 特性 | 说明 |
|------|------|
| LRU 淘汰 | `list` + `unordered_map` 实现 O(1) 访问/淘汰 |
| TTL 过期 | 每条目独立 TTL，惰性清理（读取时检查） |
| 磁盘持久化 | JSON 序列化，`jthread` 定时保存 |
| 统计 | 命中/未命中/淘汰/过期计数 |
| 缓存键 | SHA-256(model + messages_json + options_json) |

### 默认 TTL

| 操作类型 | 默认 TTL |
|----------|----------|
| chat / chat_stream | 30 分钟 |
| embedding | 24 小时 |

### API

```cpp
class llm_cache : public std::enable_shared_from_this<llm_cache> {
public:
    explicit llm_cache(size_t max_entries = 1024,
                       std::chrono::seconds default_ttl = 30min);

    // —— 缓存键生成 ——

    static std::string make_key(const std::string& model,
                                const std::vector<llm_message>& messages,
                                const llm_options& options);

    static std::string make_key(const std::string& model,
                                const std::vector<std::string>& input);

    // —— CRUD ——

    bool get(const std::string& key, llm_response& out);
    void put(const std::string& key, const llm_response& response,
             std::optional<std::chrono::seconds> ttl = std::nullopt);
    void remove(const std::string& key);
    void clear();
    void invalidate(std::string_view model);    // 按模型名批量失效

    // —— 磁盘持久化 ——

    bool load_from_disk(const std::string& path);
    bool save_to_disk(const std::string& path);
    void set_auto_persist(const std::string& path,
                          std::chrono::minutes interval = 5min);

    // —— 统计 ——

    struct stats {
        size_t hits = 0;
        size_t misses = 0;
        size_t evictions = 0;
        size_t entries = 0;
        size_t expired = 0;
    };

    stats get_stats() const;
    void reset_stats();
};
```

### 使用示例

```cpp
// 创建缓存
auto cache = std::make_shared<llm_cache>(1024, std::chrono::minutes(30));

// 绑定到客户端
client->set_cache(cache);

// 启动自动持久化
cache->set_auto_persist("cache/llm_responses.json", std::chrono::minutes(5));

// 启动时加载
cache->load_from_disk("cache/llm_responses.json");

// 手动操作
auto key = llm_cache::make_key("gpt-4o", messages, options);
llm_response resp;
if (cache->get(key, resp)) {
    // 缓存命中
} else {
    // 缓存未命中，执行请求...
    cache->put(key, new_response);
}

// 按模型失效（模型更新后）
cache->invalidate("gpt-4o");

// 查看统计
auto s = cache->get_stats();
std::cout << "Hits: " << s.hits << ", Misses: " << s.misses << std::endl;
```

---

## 4. `llm_client_pool` — 多后端并发客户端池

同时管理多个 LLM 后端实例，提供路由、广播、竞速三种查询模式。

### 三种查询模式

```
┌───────────────────────────────────────────────────────┐
│  按名路由 (chat)                                       │
│  pool.chat("openai", messages, opts)                  │
│  → 只发给 openai                                      │
│                                                        │
│  全部查询 (chat_all)                                   │
│  pool.chat_all(messages, opts)                        │
│  → 并发发给所有后端                                     │
│  → 收集 vector<pair<name, response>>                  │
│                                                        │
│  竞速 (chat_race)                                     │
│  pool.chat_race(messages, opts, timeout)              │
│  → 并发发给所有后端                                     │
│  → 第一个完成的返回，取消其余                            │
│  → 超时全部失败                                        │
└───────────────────────────────────────────────────────┘
```

### API

```cpp
class llm_client_pool {
public:
    // —— 后端管理 ——

    void add_backend(std::string_view name, std::shared_ptr<llm_client> client);
    void remove_backend(std::string_view name);
    std::shared_ptr<llm_client> get_backend(std::string_view name);
    std::vector<std::string> list_backends() const;
    bool has_backend(std::string_view name) const;

    // —— 按名路由 ——

    llm_response chat(std::string_view backend_name,
                      const std::vector<llm_message>& messages,
                      const llm_options& options = {});

    void chat_stream(std::string_view backend_name,
                     const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options = {});

    // —— 全部查询 ——

    std::vector<std::pair<std::string, llm_response>> chat_all(
        const std::vector<llm_message>& messages,
        const llm_options& options = {});

    using stream_handler = std::function<void(std::string_view backend_name,
                                              const llm_stream_chunk&)>;

    void chat_all_stream(const std::vector<llm_message>& messages,
                         stream_handler handler,
                         const llm_options& options = {});

    // —— 竞速 ——

    llm_response chat_race(const std::vector<llm_message>& messages,
                           const llm_options& options = {},
                           std::chrono::milliseconds timeout = 30s);

    // —— 缓存 ——

    void set_cache(std::shared_ptr<llm_cache> cache);
    std::shared_ptr<llm_cache> get_cache() const;

    // —— 批量创建 ——

    static std::unique_ptr<llm_client_pool> create_from_configs(
        const std::vector<llm_config>& configs);

    static std::unique_ptr<llm_client_pool> create_from_json(
        const std::string& json_path);

    // —— 统计 ——

    size_t backend_count() const;
    llm_cache::stats cache_stats() const;
};
```

### 使用示例

```cpp
// 方式 1: 手动构建
llm_client_pool pool;
pool.add_backend("openai", create_llm_client_from_config("openai"));
pool.add_backend("mimo", create_llm_client_from_config("mimo"));
pool.add_backend("ollama", create_llm_client_from_config("ollama"));

// 设置共享缓存
auto cache = std::make_shared<llm_cache>();
pool.set_cache(cache);

// 按名路由
auto resp = pool.chat("openai", messages, opts);

// 广播
auto results = pool.chat_all(messages, opts);
for (auto& [name, resp] : results) {
    std::cout << name << ": " << resp.content << std::endl;
}

// 竞速
auto fastest = pool.chat_race(messages, opts, std::chrono::seconds(10));

// 方式 2: 从配置文件批量创建
auto pool = llm_client_pool::create_from_json("res/llm_pool.json");
```

### 流式广播

```cpp
pool.chat_all_stream(messages,
    [](std::string_view backend_name, const llm_stream_chunk& chunk) {
        if (chunk.done) {
            std::cout << "\n[" << backend_name << " done]" << std::endl;
            return;
        }
        std::cout << "[" << backend_name << "] " << chunk.delta_content << std::flush;
    }, opts);
```
