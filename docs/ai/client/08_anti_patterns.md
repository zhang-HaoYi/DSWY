# 08 — 反模式与避坑指南

## 反模式 1: 不检查能力就调用

### ❌ 错误做法

```cpp
auto client = create_llm_client_from_config("ollama");
// ollama 不支持 embedding，但代码未检查
auto embeddings = client->embedding("model", {"hello"});
// → 返回空 vector，静默失败
```

### ✅ 正确做法

```cpp
auto client = create_llm_client_from_config("ollama");
if (client->has(llm_client::EMBEDDING)) {
    auto embeddings = client->embedding("model", {"hello"});
} else {
    std::cerr << "Ollama 不支持 embedding，请使用 OpenAI/MiMo" << std::endl;
}
```

### 原则

**所有扩展能力（`embedding`、`extended_call`）在调用前必须用 `has()` 检查。**

---

## 反模式 2: 配置文件泄露

### ❌ 错误做法

```json
{
    "backends": {
        "openai": {
            "api_key": "sk-proj-xxxxxxxxxxxxxxxx"
        }
    }
}
```

将 API 密钥提交到版本控制。

### ✅ 正确做法

```json
{
    "backends": {
        "openai": {
            "api_key": "",
            "base_url": "https://api.openai.com",
            "timeout": 60
        }
    }
}
```

通过环境变量注入：

```bash
export LLM_OPENAI_API_KEY="sk-proj-xxxxxxxxxxxxxxxx"
```

或使用 `.gitignore` 排除配置文件：

```gitignore
# 配置文件包含敏感信息
res/llm_config.json
```

### 原则

**永远不要将 API 密钥提交到代码仓库。使用环境变量或单独的密钥管理文件。**

---

## 反模式 3: SSE 格式错配

### ❌ 错误做法

```cpp
// 手动解析 Ollama 的流式输出，假设它是 SSE 格式
std::string line;
while (std::getline(stream, line)) {
    if (line.substr(0, 6) == "data: ") {  // Ollama 没有 "data: " 前缀！
        auto j = nlohmann::json::parse(line.substr(6));
        // 永远不会执行到这里
    }
}
```

### ✅ 正确做法

```cpp
// 使用 llm_sse_parser 自动处理
llm_sse_parser parser;
sse_callbacks cbs;
cbs.on_chunk = [](const llm_stream_chunk& chunk) {
    std::cout << chunk.delta_content << std::flush;
};

// parser 会自动检测 Ollama 格式并正确解析
client->chat_stream(messages, [&parser, &cbs](const llm_stream_chunk& chunk) {
    // 已经是统一格式，直接使用
    return !chunk.done;
}, opts);
```

### 原则

**使用 `llm_sse_parser` 而非手动解析 SSE 数据。它自动处理四种格式的差异。**

---

## 反模式 4: 缓存雪崩

### ❌ 错误做法

```cpp
// 大量相同请求同时到达，缓存全部 miss
// 所有请求同时发送到后端 → 后端过载
for (auto& query : queries) {
    auto resp = client->chat({llm_message::user(query)}, opts);
    // 每个都是 cache miss，全部发到 API
}
```

### ✅ 正确做法

```cpp
// 方案 1: 使用互斥锁串行化相同缓存键的请求
std::unordered_map<std::string, std::mutex> key_mutexes;

for (auto& query : queries) {
    auto key = llm_cache::make_key(opts.model, {llm_message::user(query)}, opts);

    std::lock_guard lock(key_mutexes[key]);  // 同键串行
    auto resp = client->chat({llm_message::user(query)}, opts);
    // 第一个请求填充缓存，后续命中
}

// 方案 2: 提前预热缓存
for (auto& query : common_queries) {
    client->chat({llm_message::user(query)}, opts);  // 预热
}
// 后续请求直接命中缓存
```

### 原则

**高频相同请求使用缓存键锁串行化，防止缓存穿透到后端。**

---

## 反模式 5: 并发竞态导致重复请求

### ❌ 错误做法

```cpp
// 多线程同时调用 chat_all，无协调
std::vector<std::thread> threads;
for (int i = 0; i < 10; i++) {
    threads.emplace_back([&pool, &messages]() {
        auto results = pool.chat_all(messages, opts);
        // 10 个线程 × 3 个后端 = 30 个并发请求
        // 可能触发 API 限流
    });
}
```

### ✅ 正确做法

```cpp
// 方案 1: 使用 chat_race 而非 chat_all
std::vector<std::thread> threads;
for (int i = 0; i < 10; i++) {
    threads.emplace_back([&pool, &messages]() {
        auto resp = pool.chat_race(messages, opts, std::chrono::seconds(10));
        // 只有最快的一个后端响应
    });
}

// 方案 2: 请求队列 + 单消费者
concurrent_queue<std::string> request_queue;
// 生产者线程放入请求，消费者线程串行处理
```

### 原则

**高并发场景使用 `chat_race` 替代 `chat_all`，或通过队列控制并发度。**

---

## 反模式 6: 混淆 base_url 与完整 URL

### ❌ 错误做法

```cpp
// 在创建客户端时传入了完整路径
openai_client::config cfg;
cfg.base_url = "https://api.openai.com/v1/chat/completions"; // 错误！
// → 实际请求 URL 变成 https://api.openai.com/v1/chat/completions/v1/chat/completions
```

### ✅ 正确做法

```cpp
// base_url 只到根路径，由各后端自己追加端点
openai_client::config cfg;
cfg.base_url = "https://api.openai.com";        // 正确
// → 客户端自动拼接为 https://api.openai.com/v1/chat/completions
```

### 各后端 base_url 参考

| 后端 | base_url | 实际请求路径 |
|------|----------|-------------|
| OpenAI | `https://api.openai.com` | `/v1/chat/completions` |
| Anthropic | `https://api.anthropic.com` | `/v1/messages` |
| Ollama | `http://localhost:11434` | `/api/chat` |
| MiMo | `https://api.xiaomimimo.com` | `/v1/chat/completions` |
| LM Studio | `http://localhost:1234/v1` | `/chat/completions` |

### 原则

**`base_url` 只到根路径。各后端实现自动追加具体的 API 端点。**

---

## 反模式 7: 流式回调中阻塞

### ❌ 错误做法

```cpp
client->chat_stream(messages, [](const llm_stream_chunk& chunk) {
    // 在回调中做耗时操作
    std::this_thread::sleep_for(std::chrono::seconds(1));  // 阻塞！
    save_to_database(chunk.delta_content);  // 同步 IO 阻塞！
    return true;
}, opts);
// 整个流式处理被拖慢，甚至可能触发超时
```

### ✅ 正确做法

```cpp
std::string accumulated;
client->chat_stream(messages, [&](const llm_stream_chunk& chunk) -> bool {
    if (chunk.done) {
        // 流结束后异步保存
        std::thread([acc = std::move(accumulated)]() {
            save_to_database(acc);
        }).detach();
        return false;
    }
    accumulated += chunk.delta_content;
    std::cout << chunk.delta_content << std::flush;
    return true;
}, opts);
```

### 原则

**流式回调中只做轻量操作（追加字符串、打印）。耗时操作（数据库写入、文件 IO）放到流结束后异步执行。**

---

## 反模式总结

| # | 反模式 | 风险等级 | 正确做法 |
|---|--------|---------|---------|
| 1 | 不检查能力就调用 | 高 | 调用前 `has()` 检查 |
| 2 | 配置文件泄露密钥 | 严重 | 环境变量 + .gitignore |
| 3 | 手动解析 SSE 格式 | 中 | 使用 `llm_sse_parser` |
| 4 | 缓存雪崩 | 高 | 缓存键锁串行化 |
| 5 | 并发竞态重复请求 | 高 | `chat_race` + 队列控制 |
| 6 | 混淆 base_url 与完整 URL | 中 | base_url 只到根路径 |
| 7 | 流式回调中阻塞 | 高 | 回调轻量，IO 异步 |
