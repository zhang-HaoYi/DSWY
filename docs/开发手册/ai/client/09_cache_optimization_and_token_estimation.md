# 09 — 缓存优化 + 上下文 Token 预估方案

> **版本**: v1.0.0  
> **日期**: 2026-06-20  
> **状态**: 待实施  
> **前置文档**: [03_架构设计.md](./03_架构设计.md), [05_缓存系统.md](./05_缓存系统.md)

---

## 目录

1. [问题总览](#1-问题总览)
2. [流式缓存策略分析](#2-流式缓存策略分析)
3. [上下文 Token 预估](#3-上下文-token-预估)
4. [已发现问题完整清单](#4-已发现问题完整清单)
5. [改动方案详细设计](#5-改动方案详细设计)
6. [实施计划](#6-实施计划)
7. [预期收益](#7-预期收益)

---

## 1. 问题总览

本次审查覆盖 AI Client 框架的缓存子系统和 token 管理能力，发现 **4 项阻断性问题**、**6 项高优先问题**、**4 项建议优化**，并新增上下文 token 预估需求。

| 分类 | 数量 | 关键项 |
|------|------|--------|
| P0 阻断性 | 4 | `touch_lru` O(n)、mimo embedding 无缓存、stream 绕过缓存、cache_key 含 stream 字段 |
| P1 高优先 | 6 | 两套 key 生成不一致、缺失字段、全局锁、std::hash 碰撞、无上下文保护、非原子写盘 |
| P2 建议优化 | 4 | 持久化遗漏字段、stats 不完整、auto_persist 首次唤醒、无 model_limits 配置 |

---

## 2. 流式缓存策略分析

### 2.1 现状

| 后端 | `chat()` 缓存 | `chat_stream()` 缓存 | `embedding()` 缓存 |
|------|:---:|:---:|:---:|
| openai | ✅ try/store | ❌ 不缓存 | ✅ 24h TTL |
| anthropic | ✅ try/store | ❌ 不缓存 | N/A |
| ollama | ✅ try/store | ❌ 不缓存 | N/A |
| mimo | ✅ try/store | ❌ 不缓存 | ❌ 不缓存（bug） |
| lmstudio | ✅ 继承 openai | ❌ | ✅ 继承 openai |

**核心问题**：`chat_stream()` 完全绕过缓存，每次流式请求都产生网络开销和 token 费用。更严重的是，`client_base.h:161` 的 `make_cache_key()` 包含 `j["stream"] = options.stream;`，导致 `chat()` 与 `chat_stream()` 使用**不同的缓存 key**，即使请求内容完全相同也无法复用。

### 2.2 决策：策略 A — 流式全路径缓存

```
┌──────────────────────────────────────────────────────────────┐
│                   chat_stream() 请求流程                       │
│                                                              │
│  ① 请求前 → try_cache(key)                                   │
│     ├── 命中 → 构造合成 chunk → on_chunk({content, done:true}) │
│     │         → return (零网络请求)                            │
│     └── 未命中 → 继续 ②                                      │
│                                                              │
│  ② 发起 SSE 请求 → 正常流式回调                                │
│     同时拼接: full_content += chunk.delta_content              │
│                                                              │
│  ③ 流结束后 → store_cache(key, assembled_response)            │
│     → 后续 chat() / chat_stream() 均可命中                    │
└──────────────────────────────────────────────────────────────┘
```

**缓存键统一**：删除 `make_cache_key()` 中的 `stream` 字段，chat 与 stream 共享同一 key。

### 2.3 合成 chunk 回调细节

```cpp
// 缓存命中时构造的合成 chunk:
llm_stream_chunk chunk;
chunk.id                  = cached.id;
chunk.model               = cached.model;
chunk.delta_content       = cached.content;      // 完整文本
chunk.delta_reasoning_content = cached.reasoning_content;
chunk.finish_reason       = cached.finish_reason;
chunk.done                = true;
chunk.prompt_tokens       = cached.prompt_tokens;
chunk.completion_tokens   = cached.completion_tokens;
chunk.total_tokens        = cached.total_tokens;
callback(chunk);  // 用户回调收到完整响应
```

---

## 3. 上下文 Token 预估

### 3.1 需求分析

当前 token 统计**仅在 API 响应后**才有（`llm_response.prompt_tokens`），缺少请求前预估。

| 用途 | 场景 | 当前状态 |
|------|------|----------|
| 成本预估 | 调用前告诉用户"大约消耗 X tokens" | ❌ 缺失 |
| 上下文窗口管理 | 防止超出模型限制（如 gpt-4o 128k） | ❌ 缺失 |
| max_tokens 预算分配 | reasoning_budget + max_tokens 不能超限 | ❌ 缺失 |
| prompt 截断决策 | 超限时自动裁剪旧消息 | ❌ 缺失 |

### 3.2 设计：`token_estimator` 工具类

**零依赖、header-only、启发式估算**。

**估算精度**：
- 英文：~4 chars/token（ASCII 字符数 / 4）
- 中文/CJK：~1.5 chars/token（3 字节 UTF-8 编码，每个 CJK 字符约 1.5-2 tokens）
- 混合文本按比例计算
- 消息数组 + JSON 开销额外 +4~10 tokens/条

**精度预期**：±15%（对 API 实际用量的偏差），足以用于预估决策。

### 3.3 `llm_options` 新增字段

```cpp
// llm_options 新增:
int  max_context_window = 0;   // 模型最大上下文 token 数 (0=不限制)
bool auto_truncate = false;    // 超出时自动截断旧消息
int  reserved_output = 4096;   // 为输出预留的 token 数
```

**配置文件扩展**（`llm_config.json`）：

```json
{
    "model_limits": {
        "gpt-4o":        { "context_window": 128000, "max_output": 16384 },
        "gpt-4o-mini":   { "context_window": 128000, "max_output": 16384 },
        "claude-3.5":    { "context_window": 200000, "max_output": 8192 },
        "claude-3-opus": { "context_window": 200000, "max_output": 4096 },
        "deepseek-r1":   { "context_window": 65536,  "max_output": 8192 },
        "qwen-2.5":      { "context_window": 131072, "max_output": 8192 },
        "ollama-local":  { "context_window": 204800, "max_output": 4096 }
    }
}
```

### 3.4 API 设计

```cpp
namespace AI::llm {

struct model_limits {
    std::string name;
    int context_window = 128000;
    int max_output     = 4096;
    int reserved_output = 4096;
};

// 预定义模型限制
namespace models {
    constexpr model_limits GPT_4O        = {"gpt-4o",        128000, 16384, 4096};
    constexpr model_limits GPT_4O_MINI   = {"gpt-4o-mini",   128000, 16384, 4096};
    constexpr model_limits CLAUDE_3_5    = {"claude-3.5",    200000, 8192,  4096};
    constexpr model_limits DEEPSEEK_R1   = {"deepseek-r1",   65536,  8192,  4096};
    constexpr model_limits QWEN_2_5      = {"qwen-2.5",      131072, 8192,  4096};
    constexpr model_limits OLLAMA_DEFAULT = {"ollama-local",  204800, 4096,  2048};
}

class token_estimator {
public:
    // 单段文本 token 估算
    static int estimate_text(const std::string& text);

    // 消息组估算 (含 role prefix + JSON 开销)
    static int estimate_messages(const std::vector<llm_message>& messages);

    // 完整请求预估 (messages + tools + options)
    static int estimate_request(const std::vector<llm_message>& messages,
                                const llm_options& options);

    // 上下文余量检查: 返回剩余可用 token 数
    static int remaining_capacity(const std::vector<llm_message>& messages,
                                  const llm_options& options,
                                  const model_limits& limits);

    // 自动截断: 保留 system + 最近 N 轮对话
    static std::vector<llm_message> auto_truncate(
        const std::vector<llm_message>& messages,
        const model_limits& limits,
        int reserved_for_output = 4096);
};

} // namespace AI::llm
```

### 3.5 自动截断策略

```
输入消息: [system, user1, assistant1, user2, assistant2, ..., userN]

截断逻辑:
  1. 分离 system 消息 (始终保留)
  2. 计算 system tokens
  3. 剩余 budget = context_window - reserved_output - system_tokens
  4. 从最新消息向前遍历，累计 tokens 直至 budget 耗尽
  5. 丢弃最早的消息轮次

输出消息: [system, userK, assistantK, ..., userN]  (K ≥ 1)
```

---

## 4. 已发现问题完整清单

### P0 — 必须修复（4 项）

| # | 问题 | 位置 | 严重度 | 影响 |
|---|------|------|--------|------|
| 1 | `touch_lru()` 使用 `std::find` 扫描 `std::list`，O(n) 复杂度 | `llm_cache.cpp:101` | 🔴 | 1024 条缓存下每次 get/put 都遍历全表，成为性能瓶颈 |
| 2 | `mimo_client::embedding()` 无缓存集成 | `mimo_backend.cpp:86-105` | 🔴 | MiMo embedding 每次都请求网络，24h TTL 缓存完全失效 |
| 3 | `chat_stream()` 完全绕过缓存 | 5 个后端 | 🔴 | 重复流式请求无法复用，浪费 token 费用 |
| 4 | `make_cache_key()` 包含 `stream` 字段 | `client_base.h:161` | 🔴 | chat/stream 使用不同 key，同一请求无法跨模式复用缓存 |

### P1 — 应该修复（6 项）

| # | 问题 | 位置 | 严重度 | 影响 |
|---|------|------|--------|------|
| 5 | `client_base.h::make_cache_key()` 与 `llm_cache::make_key()` 实现不一致 | client_base.h:130 vs llm_cache.cpp:49 | 🟡 | 两套 key 生成逻辑字段覆盖不同，导致缓存键不统一 |
| 6 | `make_cache_key()` 缺失 tools/top_k/frequency_penalty/presence_penalty/tool_choice/response_format | `client_base.h:130-163` | 🟡 | 不同工具配置或采样参数产生相同 key → 错误命中 |
| 7 | 全局 `std::mutex` 粗粒度锁 | `llm_cache.h:107` | 🟡 | 并发 get/put 互相阻塞，多线程场景吞吐受限 |
| 8 | `make_key()` 使用 `std::hash`（64-bit） | `llm_cache.cpp:83` | 🟡 | 大规模缓存下碰撞概率上升，可能导致缓存错误命中 |
| 9 | 无上下文窗口溢出保护 | 全框架 | 🟡 | 用户发送超长 prompt → API 报错，无预检 |
| 10 | `save_to_disk()` 直接写目标文件 | `llm_cache.cpp:280-282` | 🟡 | 写入中途崩溃 → JSON 文件损坏 |

### P2 — 建议优化（4 项）

| # | 问题 | 位置 | 严重度 | 影响 |
|---|------|------|--------|------|
| 11 | `llm_response` 持久化遗漏 error/done 字段 | `llm_cache.cpp:254-272` | 🟢 | 加载缓存后错误状态和完成标志丢失 |
| 12 | stats 结构体缺失 disk_reads/disk_writes/bytes 字段 | `llm_cache.h:84-90` | 🟢 | 持久化性能无法监控 |
| 13 | `set_auto_persist` 首次 sleep_for 不响应 stop_token | `llm_cache.cpp:351` | 🟢 | 关闭时需等待一个完整 interval 才能退出 |
| 14 | 无 `model_limits` 配置机制 | `llm_config.json` | 🟢 | 模型上下文窗口需硬编码，无法按模型配置 |

---

## 5. 改动方案详细设计

### 5.1 文件改动清单

```
修改 (9 个文件):
  include/AI/client/types.h              ← llm_options 新增字段
  include/AI/client/client_base.h        ← 统一 make_cache_key, 移除 stream
  include/AI/client/llm_cache.h          ← LRU 索引 + shared_mutex + stats
  include/AI/client/factory.h            ← llm_config 扩展 model_limits
  src/AI/client/llm_cache.cpp            ← 性能修复 + 持久化更新 + 原子写盘
  src/AI/client/openai_backend.cpp       ← stream 缓存集成
  src/AI/client/anthropic_backend.cpp    ← stream 缓存集成
  src/AI/client/ollama_backend.cpp       ← stream 缓存集成
  src/AI/client/mimo_backend.cpp         ← stream 缓存 + embedding 缓存
  src/AI/client/lmstudio_backend.cpp     ← stream 缓存集成

新增 (1 个文件):
  include/AI/client/token_estimator.h    ← 启发式 token 预估

更新 (2 个文件):
  res/llm_config.json                    ← model_limits 配置
  include/AI/client/README.md            ← 文档同步
```

### 5.2 `types.h` — llm_options 扩展

```cpp
struct llm_options {
    // ... 现有字段不变 ...

    // ── 新增: 上下文窗口管理 ──────────────────
    int  max_context_window = 0;   // 模型最大上下文 token 数 (0=不限制)
    bool auto_truncate = false;    // 超出上下文窗口时自动截断旧消息
    int  reserved_output = 4096;   // 为输出预留的 token 数
};
```

### 5.3 `client_base.h` — 统一 make_cache_key

**改动 1**：删除 `stream` 字段（原 line 161）

```cpp
// 删除: j["stream"] = options.stream;
```

**改动 2**：补全缺失字段，与 `llm_cache::make_key()` 对齐

```cpp
// 新增以下字段到 make_cache_key():
j["top_k"]             = options.top_k;
j["frequency_penalty"] = options.frequency_penalty;
j["presence_penalty"]  = options.presence_penalty;
j["tool_choice"]       = options.tool_choice;
j["response_format"]   = options.response_format;

// tools 定义参与哈希 (不同工具集 → 不同 key)
if (!options.tools.empty()) {
    json tj = json::array();
    for (const auto& tool : options.tools) {
        tj.push_back({
            {"name", tool.function.name},
            {"desc", tool.function.description},
            {"params_schema", tool.function.parameters}
        });
    }
    j["tools"] = tj;
}
```

**改动 3**：删除 `llm_cache.cpp` 中三参数 `make_key(model, messages, options)` 重复实现，保留 `make_key(model, input)` 供 embedding 使用。

### 5.4 `llm_cache.h` — 性能优化

```cpp
class llm_cache {
public:
    // ... 公开接口不变 ...

    // 新增: 获取统计信息
    const stats& statistics() const;

private:
    // ── 改动 1: LRU 迭代器索引 → O(1) touch ──
    std::unordered_map<std::string,
        std::list<std::string>::iterator> m_lru_index;

    // ── 改动 2: shared_mutex 读写分离 ──
    mutable std::shared_mutex m_mutex;  // 替换 std::mutex

    // ── 改动 3: stats 补全 ──
    struct stats {
        size_t hits = 0;
        size_t misses = 0;
        size_t evictions = 0;
        size_t expired = 0;
        size_t entries = 0;
        size_t disk_reads = 0;          // 新增
        size_t disk_writes = 0;         // 新增
        size_t total_saved_bytes = 0;   // 新增
        size_t total_load_bytes = 0;    // 新增
    };
};
```

### 5.5 `llm_cache.cpp` — 核心修复

#### 修复 1：`touch_lru()` O(n) → O(1)

```cpp
// ── 旧实现 (O(n) 扫描 list) ──
void llm_cache::touch_lru(const std::string& key) {
    auto it = std::find(m_lru_list.begin(), m_lru_list.end(), key);  // O(n)!
    if (it != m_lru_list.end())
        m_lru_list.splice(m_lru_list.begin(), m_lru_list, it);
}

// ── 新实现 (O(1) 索引定位) ──
void llm_cache::touch_lru(const std::string& key) {
    auto idx = m_lru_index.find(key);
    if (idx != m_lru_index.end()) {
        m_lru_list.splice(m_lru_list.begin(), m_lru_list, idx->second);
    }
}
```

**索引维护**（所有涉及 list 修改的操作都需要同步维护索引）：

| 操作 | 旧 | 新增 |
|------|---|------|
| `put()` 插入新 key | `m_lru_list.push_front(key)` | `+ m_lru_index[key] = m_lru_list.begin()` |
| `evict_one()` 淘汰 | `m_lru_list.pop_back()` | `+ m_lru_index.erase(*tail)` |
| `remove()` 删除 | `m_lru_list.erase(it)` | `+ m_lru_index.erase(key)` |
| `clean_expired()` 过期 | `m_lru_list.erase(lru_it)` | `+ m_lru_index.erase(it->first)` |
| `clear()` 清空 | `m_lru_list.clear()` | `+ m_lru_index.clear()` |

#### 修复 2：读写锁分离

```cpp
// ── 读操作: 共享锁 (多个 get 可并发) ──
bool llm_cache::get(const std::string& key, llm_response& response) {
    std::shared_lock lock(m_mutex);  // 替换 std::lock_guard
    // ...
}

// ── 写操作: 独占锁 ──
void llm_cache::put(const std::string& key, const llm_response& response, ...) {
    std::unique_lock lock(m_mutex);  // 替换 std::lock_guard
    // ...
}

// 同理: remove(), clear(), invalidate(), clean_expired(), save_to_disk(), load_from_disk()
```

#### 修复 3：原子写盘

```cpp
bool llm_cache::save_to_disk(const std::string& path) {
    // 旧: std::ofstream ofs(path);  // 崩溃时文件损坏
    // 新: 写 .tmp → rename (原子替换)
    std::string tmp_path = path + ".tmp";
    {
        std::ofstream ofs(tmp_path);
        // ... 写入 JSON ...
        ofs.flush();
    }  // 确保关闭文件
    std::filesystem::rename(tmp_path, path);
    return true;
}
```

#### 修复 4：持久化字段补全

```cpp
// save_to_disk — 新增:
rj["error"] = e.response.error;
rj["done"]  = e.response.done;

// load_from_disk — 新增:
e.response.error = rj.value("error", "");
e.response.done  = rj.value("done", false);
```

#### 修复 5：删除重复的 make_key

```cpp
// 删除三参数版本 (由 client_base.h::make_cache_key 统一):
// llm_response llm_cache::make_key(const std::string& model,
//     const std::vector<llm_message>& messages, const llm_options& options) { ... }

// 保留单参数版本 (供 embedding 使用):
std::string llm_cache::make_key(const std::string& model, const std::string& input) { ... }
```

#### 修复 6：stats 统计更新

```cpp
// save_to_disk 写入成功后:
m_stats.disk_writes++;
m_stats.total_saved_bytes += /* 写入字节数 */;

// load_from_disk 读取成功后:
m_stats.disk_reads++;
m_stats.total_load_bytes += /* 读取字节数 */;
```

### 5.6 流式缓存集成（5 个后端）

以 `openai_backend.cpp` 为例，其余 4 个后端同理：

```cpp
void openai_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    // ── ① 请求前检查缓存 ──
    std::string cache_key;
    if (m_cache) {
        cache_key = make_cache_key("openai:" + options.model, messages, options);
        llm_response cached;
        if (m_cache->get(cache_key, cached)) {
            llm_stream_chunk chunk;
            chunk.id                    = cached.id;
            chunk.model                 = cached.model;
            chunk.delta_content         = cached.content;
            chunk.delta_reasoning_content = cached.reasoning_content;
            chunk.finish_reason         = cached.finish_reason;
            chunk.done                  = true;
            chunk.prompt_tokens         = cached.prompt_tokens;
            chunk.completion_tokens     = cached.completion_tokens;
            chunk.total_tokens          = cached.total_tokens;
            callback(chunk);
            return;  // 零网络请求
        }
    }

    // ── ② 未命中 → 正常 SSE ──
    json body = build_chat_body(messages, options);
    body["stream"] = true;

    std::string full_content, full_reasoning, response_id, response_model, finish_reason;
    int prompt_tokens = 0, completion_tokens = 0, total_tokens = 0;

    m_http->post_stream("/v1/chat/completions", body,
        [&](const llm_stream_chunk& chunk) -> bool {
            full_content    += chunk.delta_content;
            full_reasoning  += chunk.delta_reasoning_content;
            if (!chunk.id.empty())              response_id      = chunk.id;
            if (!chunk.model.empty())            response_model   = chunk.model;
            if (!chunk.finish_reason.empty())    finish_reason    = chunk.finish_reason;
            prompt_tokens     = chunk.prompt_tokens;
            completion_tokens = chunk.completion_tokens;
            total_tokens      = chunk.total_tokens;
            return callback(chunk);  // 透传给用户
        });

    // ── ③ 流结束后回填缓存 ──
    if (m_cache && !cache_key.empty() && !full_content.empty()) {
        llm_response assembled;
        assembled.id                    = response_id;
        assembled.model                 = response_model;
        assembled.content               = full_content;
        assembled.reasoning_content     = full_reasoning;
        assembled.finish_reason         = finish_reason;
        assembled.prompt_tokens         = prompt_tokens;
        assembled.completion_tokens     = completion_tokens;
        assembled.total_tokens          = total_tokens;
        m_cache->put(cache_key, assembled);
    }
}
```

**各后端差异点**：

| 后端 | SSE 端点 | 响应体构建 | 特殊处理 |
|------|----------|-----------|----------|
| openai | `/v1/chat/completions` | `build_chat_body()` | — |
| anthropic | `/v1/messages` | 提取 system 到单独参数 | `extended_call("chat_thinking")` |
| ollama | `/api/chat` | `build_chat_body()` | — |
| mimo | `/v1/chat/completions` | 同 openai | `extended_call("chat_thinking")` |
| lmstudio | 继承 openai | — | 无需改动 |

### 5.7 `mimo_backend.cpp` — embedding 缓存集成

```cpp
std::vector<std::vector<float>> mimo_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    // ── 新增: 缓存检查 ──
    std::string cache_key;
    if (m_cache) {
        cache_key = llm_cache::make_key("mimo:" + model, input);
        llm_response cached;
        if (m_cache->get(cache_key, cached)) {
            try {
                auto j = nlohmann::json::parse(cached.content);
                return j.get<std::vector<std::vector<float>>>();
            } catch (...) { /* 反序列化失败, 重新请求 */ }
        }
    }

    // ... 现有请求逻辑不变 ...

    // ── 新增: 回填缓存 (24h TTL) ──
    if (m_cache && !cache_key.empty()) {
        llm_response resp;
        resp.content = nlohmann::json(result).dump();
        resp.model   = model;
        m_cache->put(cache_key, resp, std::chrono::hours(24));
    }

    return result;
}
```

### 5.8 新增 `token_estimator.h`

完整实现见 [appendix](#appendix-a-token_estimatorh-完整实现)。

核心算法：

```
estimate_text(text):
    遍历 UTF-8 字节:
        ASCII (≤0x7F):      ascii_count++
        3 字节 CJK (≥0xE0): cjk_count++
    return (ascii_count + 3) / 4 + (cjk_count + 1) / 2

estimate_messages(messages):
    total = Σ (4 + estimate_text(role) + estimate_text(content))
    total += 3  // messages array overhead

estimate_request(messages, options):
    total = estimate_messages(messages) + 10
    total += Σ (estimate_text(tool.name) + estimate_text(tool.desc) + 50)

remaining_capacity(messages, options, limits):
    used = estimate_request(messages, options)
    return max(0, limits.context_window - limits.reserved_output - used)

auto_truncate(messages, limits):
    分离 system 消息 (始终保留)
    budget = context_window - reserved_output - system_tokens
    从最新消息向前累计，超出 budget 的早期消息被丢弃
```

### 5.9 `llm_config.json` 扩展

```json
{
    "default_backend": "openai",
    "default_model": "gpt-4o",
    "model_limits": {
        "gpt-4o":        { "context_window": 128000, "max_output": 16384 },
        "gpt-4o-mini":   { "context_window": 128000, "max_output": 16384 },
        "claude-3.5":    { "context_window": 200000, "max_output": 8192 },
        "claude-3-opus": { "context_window": 200000, "max_output": 4096 },
        "deepseek-r1":   { "context_window": 65536,  "max_output": 8192 },
        "qwen-2.5":      { "context_window": 131072, "max_output": 8192 },
        "ollama-local":  { "context_window": 204800, "max_output": 4096 }
    },
    "backends": {
        "openai": {
            "api_key": "",
            "base_url": "https://api.openai.com",
            "default_model": "gpt-4o"
        },
        "anthropic": {
            "api_key": "",
            "base_url": "https://api.anthropic.com",
            "default_model": "claude-3.5-sonnet"
        },
        "ollama": {
            "base_url": "http://localhost:11434",
            "default_model": "llama3"
        }
    }
}
```

`factory.h` 新增解析：

```cpp
struct llm_config {
    // ... 现有字段 ...
    std::unordered_map<std::string, model_limits> model_limits;  // 新增
};

// 从 JSON 加载时解析 model_limits:
void llm_config::load(const std::string& path) {
    // ... 现有逻辑 ...
    if (j.contains("model_limits")) {
        for (auto& [name, info] : j["model_limits"].items()) {
            model_limits ml;
            ml.name           = name;
            ml.context_window = info.value("context_window", 128000);
            ml.max_output     = info.value("max_output", 4096);
            model_limits_map[name] = ml;
        }
    }
}
```

---

## 6. 实施计划

### 阶段 1：缓存核心优化 + 流式缓存

**改动文件**：`llm_cache.h`, `llm_cache.cpp`, `client_base.h`, 5 个后端 `.cpp`

**包含问题**：P0 #1-#4, P1 #5-#6-#7-#10, P2 #11-#12

**预估工作量**：~800 行改动

| 步骤 | 内容 | 文件 |
|------|------|------|
| 1.1 | `touch_lru` 增加 `m_lru_index` 索引，所有操作同步维护 | llm_cache.h, llm_cache.cpp |
| 1.2 | `std::mutex` → `std::shared_mutex`，读操作用 shared_lock | llm_cache.h, llm_cache.cpp |
| 1.3 | `save_to_disk` 改为写 .tmp + rename 原子写盘 | llm_cache.cpp |
| 1.4 | 持久化补全 error/done 字段 | llm_cache.cpp |
| 1.5 | stats 补全 disk_reads/disk_writes/bytes | llm_cache.h, llm_cache.cpp |
| 1.6 | 删除 `llm_cache::make_key` 三参数版本 | llm_cache.cpp |
| 1.7 | `make_cache_key()` 移除 stream，补全 tools/top_k 等字段 | client_base.h |
| 1.8 | openai `chat_stream()` 接入缓存（策略 A） | openai_backend.cpp |
| 1.9 | anthropic `chat_stream()` 接入缓存 | anthropic_backend.cpp |
| 1.10 | ollama `chat_stream()` 接入缓存 | ollama_backend.cpp |
| 1.11 | mimo `chat_stream()` 接入缓存 | mimo_backend.cpp |
| 1.12 | lmstudio `chat_stream()` 接入缓存 | lmstudio_backend.cpp |

### 阶段 2：Token 预估 + 配置扩展

**新增文件**：`token_estimator.h`

**改动文件**：`types.h`, `factory.h`, `factory.cpp`, `llm_config.json`, `mimo_backend.cpp`

**包含问题**：P1 #8-#9, P2 #14

**预估工作量**：~300 行

| 步骤 | 内容 | 文件 |
|------|------|------|
| 2.1 | `llm_options` 新增 max_context_window/auto_truncate/reserved_output | types.h |
| 2.2 | 实现 `token_estimator` (header-only) | token_estimator.h (新增) |
| 2.3 | `llm_config` 新增 model_limits 映射 | factory.h, factory.cpp |
| 2.4 | `llm_config.json` 增加 model_limits 配置 | llm_config.json |
| 2.5 | mimo `embedding()` 接入缓存 | mimo_backend.cpp |

### 阶段 3：测试 + 文档

**新增文件**：测试用例

**改动文件**：`README.md`

**预估工作量**：~400 行

| 步骤 | 内容 |
|------|------|
| 3.1 | 单元测试：流式缓存命中 / 未命中 / 回填 |
| 3.2 | 单元测试：token 预估精度（英文/中文/混合） |
| 3.3 | 单元测试：auto_truncate 保留 system + 截断早期消息 |
| 3.4 | 单元测试：并发缓存访问（shared_mutex） |
| 3.5 | 单元测试：原子写盘（中断恢复） |
| 3.6 | 更新 README.md 文档 |

---

## 7. 预期收益

| 指标 | 当前 | 改进后 | 提升 |
|------|------|--------|------|
| 流式重复请求延迟 | 网络 RTT (~200ms) | 缓存命中 (~0.01ms) | ~20000x |
| LRU touch 复杂度 | O(n) | O(1) | 线性 → 常数 |
| 并发读吞吐量 | 互斥（1 个读/写） | 共享锁（N 个读并发） | 理论 N 倍 |
| MiMo embedding 缓存率 | 0% | ~90%（24h TTL） | 全量缓存 |
| Token 预估能力 | 无 | ±15% 启发式 | 新增功能 |
| 上下文溢出防护 | 无（API 报错） | 自动截断 + 预检 | 新增功能 |
| 写盘安全性 | 覆盖写（崩溃损坏） | 原子写（.tmp + rename） | 数据安全 |

---

## Appendix A: `token_estimator.h` 完整实现

```cpp
#pragma once
/**
 * @file token_estimator.h
 * @brief 启发式 Token 预估工具 (header-only, 零外部依赖)
 *
 * 估算精度: ±15% (基于 UTF-8 字符分类)
 * 英文: ~4 chars/token, CJK: ~1.5 chars/token
 */

#include <string>
#include <vector>
#include <algorithm>
#include "types.h"

namespace AI::llm {

// ── 模型上下文窗口限制 ──
struct model_limits {
    std::string name;
    int context_window = 128000;
    int max_output     = 4096;
    int reserved_output = 4096;
};

// ── 预定义模型限制 ──
namespace models {
    inline const model_limits GPT_4O        = {"gpt-4o",        128000, 16384, 4096};
    inline const model_limits GPT_4O_MINI   = {"gpt-4o-mini",   128000, 16384, 4096};
    inline const model_limits CLAUDE_3_5    = {"claude-3.5",    200000, 8192,  4096};
    inline const model_limits CLAUDE_3_OPUS = {"claude-3-opus", 200000, 4096,  4096};
    inline const model_limits DEEPSEEK_R1   = {"deepseek-r1",   65536,  8192,  4096};
    inline const model_limits QWEN_2_5      = {"qwen-2.5",      131072, 8192,  4096};
    inline const model_limits OLLAMA_DEFAULT = {"ollama-local",  204800, 4096,  2048};
}

class token_estimator {
public:
    /**
     * @brief 单段文本 token 估算
     *
     * 英文: (ASCII 字符数 + 3) / 4
     * CJK:  (CJK 字符数 + 1) / 2
     */
    static int estimate_text(const std::string& text) {
        if (text.empty()) return 0;

        int ascii_count = 0;
        int cjk_count = 0;

        for (size_t i = 0; i < text.size(); ++i) {
            auto c = static_cast<unsigned char>(text[i]);

            if (c <= 0x7F) {
                ++ascii_count;
            } else if ((c & 0xE0) == 0xC0) {
                i += 1;  // 2-byte UTF-8 (Latin/Greek/etc)
            } else if ((c & 0xF0) == 0xE0) {
                ++cjk_count;  // 3-byte UTF-8 (CJK)
                i += 2;
            } else if ((c & 0xF8) == 0xF0) {
                i += 3;  // 4-byte UTF-8 (emoji/etc)
            }
            // continuation bytes (10xxxxxx) are handled by above
        }

        return (ascii_count + 3) / 4 + (cjk_count + 1) / 2;
    }

    /**
     * @brief 消息组 token 估算
     *
     * 每条消息开销: ~4 tokens (role prefix + JSON 结构)
     * messages 数组开销: ~3 tokens
     */
    static int estimate_messages(const std::vector<llm_message>& messages) {
        int total = 0;
        for (const auto& msg : messages) {
            total += 4;  // {"role":"...","content":"..."} 开销
            total += estimate_text(msg.content);
            for (const auto& part : msg.parts) {
                if (!part.text.empty()) {
                    total += estimate_text(part.text);
                }
                if (!part.image_base64.empty()) {
                    total += 1000;  // 图片约 1000 tokens (低分辨率)
                }
                if (!part.audio_data.empty()) {
                    total += 500;   // 短音频约 500 tokens
                }
            }
        }
        total += 3;  // messages 数组结构开销
        return total;
    }

    /**
     * @brief 完整请求预估 (messages + tools + options)
     */
    static int estimate_request(const std::vector<llm_message>& messages,
                                const llm_options& options) {
        int tokens = estimate_messages(messages);
        tokens += 10;  // model, temperature 等请求级参数开销

        // tools 定义开销
        for (const auto& tool : options.tools) {
            tokens += estimate_text(tool.function.name);
            tokens += estimate_text(tool.function.description);
            tokens += 50;  // parameters schema 约 50 tokens
        }

        return tokens;
    }

    /**
     * @brief 上下文余量检查
     * @return 剩余可用 token 数 (≥0)
     */
    static int remaining_capacity(const std::vector<llm_message>& messages,
                                  const llm_options& options,
                                  const model_limits& limits) {
        int used = estimate_request(messages, options);
        int available = limits.context_window - limits.reserved_output;
        return std::max(0, available - used);
    }

    /**
     * @brief 自动截断: 保留 system + 最近 N 轮对话
     *
     * 截断策略:
     *   1. system 消息始终保留
     *   2. 从最新消息向前累计 tokens
     *   3. 超出 budget 的早期消息被丢弃
     */
    static std::vector<llm_message> auto_truncate(
        const std::vector<llm_message>& messages,
        const model_limits& limits,
        int reserved_for_output = 4096)
    {
        int budget = limits.context_window - reserved_for_output;

        // 分离 system 和非 system 消息
        std::vector<llm_message> system_msgs;
        std::vector<llm_message> chat_msgs;
        for (const auto& msg : messages) {
            if (msg.role == llm_role::system) {
                system_msgs.push_back(msg);
            } else {
                chat_msgs.push_back(msg);
            }
        }

        int system_tokens = estimate_messages(system_msgs);
        int remaining = budget - system_tokens;

        if (remaining <= 0 || chat_msgs.empty()) {
            return system_msgs;  // system 已超限, 只返回 system
        }

        // 从最新消息向前保留
        std::vector<llm_message> result = system_msgs;
        int accumulated = 0;
        for (int i = static_cast<int>(chat_msgs.size()) - 1; i >= 0; --i) {
            int msg_tokens = 4 + estimate_text(chat_msgs[i].content);
            if (accumulated + msg_tokens > remaining) break;
            accumulated += msg_tokens;
            result.insert(result.begin() + system_msgs.size(), chat_msgs[i]);
        }

        return result;
    }
};

} // namespace AI::llm
```

---

## Appendix B: 修改文件 diff 预览

### `client_base.h` — make_cache_key 变更

```diff
  nlohmann::json j;
  j["model"] = model;
- j["stream"] = options.stream;  // ← 删除: stream 不影响响应语义
  j["temperature"] = options.temperature;
  j["max_tokens"] = options.max_tokens;
  j["top_p"] = options.top_p;
+ j["top_k"] = options.top_k;
+ j["frequency_penalty"] = options.frequency_penalty;
+ j["presence_penalty"] = options.presence_penalty;
+ j["tool_choice"] = options.tool_choice;
+ j["response_format"] = options.response_format;

+ // tools 定义参与哈希
+ if (!options.tools.empty()) {
+     json tj = json::array();
+     for (const auto& tool : options.tools) {
+         tj.push_back({
+             {"name", tool.function.name},
+             {"desc", tool.function.description},
+             {"params_schema", tool.function.parameters}
+         });
+     }
+     j["tools"] = tj;
+ }
```

### `llm_cache.h` — 核心类型变更

```diff
- #include <mutex>
+ #include <shared_mutex>

  class llm_cache {
  public:
+     struct stats {
+         size_t hits = 0;
+         size_t misses = 0;
+         size_t evictions = 0;
+         size_t expired = 0;
+         size_t entries = 0;
+         size_t disk_reads = 0;
+         size_t disk_writes = 0;
+         size_t total_saved_bytes = 0;
+         size_t total_load_bytes = 0;
+     };
+     const stats& statistics() const;
+     void reset_stats();
+
  private:
+     std::unordered_map<std::string,
+         std::list<std::string>::iterator> m_lru_index;
-     std::mutex m_mutex;
+     mutable std::shared_mutex m_mutex;
+     stats m_stats;
  };
```
