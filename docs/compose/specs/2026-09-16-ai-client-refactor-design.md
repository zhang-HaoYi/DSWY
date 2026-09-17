# AI Client 模块全量重构设计文档

> 版本: 1.1
> 日期: 2026-09-16
> 状态: Draft
> 变更: v1.1 — 替换 cpp-httplib 为项目自带 network 库，新增 SSE 流式扩展

---

## [S1] 问题与动机

当前 AI client 模块存在以下结构性问题:

### 1. Ollama 分支冗余

Ollama 使用私有 `/api/chat`、`/api/tags`、`/api/pull` 端点，与 OpenAI 兼容 API 完全不同。维护两套协议翻译层（Ollama 私有 API vs OpenAI 兼容 API）是不必要的复杂度。Ollama 本身已支持 OpenAI 兼容模式（`/v1/chat/completions`），用户可通过 OpenAI 后端 + 自定义 `base_url` 直接接入。

### 2. LM Studio 硬编码模型名

当前 `lmstudio_client` 继承 `openai_client`，直接走 `/v1/chat/completions`。模型名由配置文件 `default_model` 字段硬编码，无法感知本地已加载的模型列表。LM Studio 提供原生 API（`/v1/models`、`/v1/load`、`/v1/unload`），应直接使用而非绕道 OpenAI 兼容层。

### 3. 模型发现缺失

所有后端均依赖用户手动配置模型名。应支持通过 `/models` API 动态拉取可用模型列表，让用户从真实模型列表中选择，而非硬编码。

### 4. 并发模型过时

`llm_client_pool` 使用裸 `std::thread` + `std::future` 做竞速/广播，未接入项目统一的 `runtime::thread_pool`。`llm_http_client` 的请求缓冲使用 `new`/`delete` 裸分配，未接入 `runtime::memory` 内存池。

### 5. 工厂注册表重复造轮子

`llm_factory_registry` 自行实现了一套注册表（`unordered_map<string, factory_fn>`），但项目已有 `runtime::registry::TypeRegistry` 和 `runtime::registry::KeyValueRegistry`。应复用 runtime 注册表，消除重复。

### 6. HTTP 依赖未统一

`llm_http_client` 依赖外部 `cpp-httplib`（SSLClient），而项目已有完整的 `network::api::http_client`（GET/POST/异步/连接池/SSL/重定向）。两套 HTTP 库并存增加维护成本和二进制体积。应统一使用项目自带网络库。

---

## [S2] 重构目标

| # | 目标 | 优先级 |
|---|------|--------|
| G1 | 移除 Ollama 后端，删除 `ollama_backend.h/.cpp` | P0 |
| G2 | LM Studio 改用原生 API（不再继承 `openai_client`） | P0 |
| G3 | 所有后端支持 `list_models()` 动态拉取模型列表 | P0 |
| G4 | 引入 `runtime::thread_pool` 替换裸线程 | P1 |
| G5 | 引入 `runtime::memory::MemoryToken` 管理 HTTP 缓冲 | P1 |
| G6 | 引入 `runtime::registry` 替换自建工厂注册表 | P1 |
| G7 | 配置文件简化：移除 ollama 段，新增 lmstudio 原生配置 | P0 |
| G8 | README / CHANGELOG 同步更新 | P0 |
| G9 | 替换 cpp-httplib 为项目 network 库，新增 SSE 流式 POST | P0 |

---

## [S3] 架构设计

### 3.1 文件变更总览

```
删除:
  include/AI/client/ollama_backend.h
  src/AI/client/ollama_backend.cpp

重写:
  include/AI/client/lmstudio_backend.h      ← 原生 API，不再继承 openai
  src/AI/client/lmstudio_backend.cpp
  include/AI/client/llm_http_client.h       ← 底层改用 network::api::http_client
  src/AI/client/llm_http_client.cpp

新增:
  network/core/http_sse_stream.h            ← SSE 流式 POST 扩展 (基于 http_connection)
  network/core/http_sse_stream.cpp

修改:
  include/AI/client/client_base.h           ← 新增 list_models() 虚方法
  include/AI/client/factory.h               ← 移除 ollama 注册，改用 runtime 注册表
  include/AI/client/client_pool.h           ← 接入 runtime::thread_pool
  include/AI/client/client.h                ← 移除 ollama_backend.h include
  include/AI/client/types.h                 ← 新增 llm_model_info 类型
  src/AI/client/factory.cpp                 ← 移除 ollama 注册
  src/AI/client/client_pool.cpp             ← 用 thread_pool 替换裸线程
  include/AI/client/README.md               ← 全面更新
```

### 3.2 核心类型变更

#### 新增 `llm_model_info` (types.h)

```cpp
struct llm_model_info {
    std::string id;            // 模型 ID (如 "gpt-4o", "qwen2.5-7b")
    std::string name;          // 显示名
    std::string owned_by;      // 提供商
    int64_t size_bytes = 0;    // 模型大小 (本地模型)
    bool loaded = false;       // 是否已加载 (LM Studio)
    int context_length = 0;    // 上下文长度
    json extra;                // 后端特有字段

    static llm_model_info from_openai_json(const json& j);
    static llm_model_info from_lmstudio_json(const json& j);
    static llm_model_info from_anthropic_json(const json& j);
    static llm_model_info from_mimo_json(const json& j);
};
```

#### 修改 `llm_client` 基类 (client_base.h)

```cpp
// 新增虚方法:
virtual std::vector<llm_model_info> list_models();

// 默认实现: 返回空列表
inline std::vector<llm_model_info> llm_client::list_models() {
    return {};
}
```

#### `llm_options` 变更

`llm_options::model` 保留，但语义从"必须硬编码"变为"可选，不填则用后端 default_model"。`default_model` 本身也不再硬编码，而是从 `list_models()` 动态获取。

### 3.3 LM Studio 原生 API 后端

LM Studio 原生 API 端点:

| 端点 | 方法 | 说明 |
|------|------|------|
| `/v1/models` | GET | 列出已下载模型 |
| `/v1/load` | POST | 加载模型 `{model, gpu_layers?}` |
| `/v1/unload` | POST | 卸载当前模型 |
| `/v1/load` | GET | 查询加载状态 |
| `/v1/config` | POST | 配置 (如 GPU layers) |
| `/v1/chat/completions` | POST | 聊天 (OpenAI 兼容) |
| `/v1/embeddings` | POST | 嵌入 (OpenAI 兼容) |

新设计: `lmstudio_client` **直接继承 `llm_client`**（不再继承 `openai_client`），内部持有 `llm_http_client`。聊天/嵌入请求仍走 `/v1/chat/completions` 和 `/v1/embeddings`（LM Studio 本身提供这两个兼容端点），但模型管理走原生端点。

```cpp
class lmstudio_client : public llm_client {
public:
    explicit lmstudio_client(const lmstudio_config& config);

    uint64_t capabilities() const override;
    llm_response chat(...) override;
    void chat_stream(...) override;
    std::vector<std::vector<float>> embedding(...) override;
    std::vector<llm_model_info> list_models() override;
    nlohmann::json extended_call(...) override;
    std::string name() const override { return "LM Studio"; }
    bool is_available() const override;

private:
    lmstudio_config m_config;
    std::unique_ptr<llm_http_client> m_http;

    // LM Studio 原生方法
    nlohmann::json load_model(const std::string& model, int gpu_layers = 0);
    nlohmann::json unload_model();
    nlohmann::json get_load_status();
    nlohmann::json set_gpu_layers(int layers);
};
```

### 3.4 各后端 `list_models()` 实现

| 后端 | API 端点 | 解析方式 |
|------|----------|----------|
| OpenAI | `GET /v1/models` | `data[] → id, owned_by` |
| Anthropic | 无官方 models API | 返回空列表（或从配置推断） |
| MiMo | `GET /v1/models` (若支持) 或返回空 | 按实际 API 调整 |
| LM Studio | `GET /v1/models` | `data[] → id, loaded, size` |

统一返回 `std::vector<llm_model_info>`，各后端自行解析 JSON 格式。

### 3.5 网络库替换 (G9)

#### 3.5.0 SSE 流式 POST 扩展

项目 `network::api::http_client` 缺少 SSE 流式接收能力。新增 `http_sse_stream` 模块:

```cpp
// network/core/http_sse_stream.h
namespace network::http {

// SSE 流式回调
struct sse_stream_callbacks {
    std::function<void(const std::string& event_type,
                       const std::string& data)> on_event;   // 每条 SSE 事件
    std::function<void(const std::string& raw_line)> on_raw; // 原始行 (调试)
    std::function<void()> on_done;                           // 流结束
    std::function<void(const std::string& error)> on_error;  // 错误
};

// SSE 流式 POST: 发送 JSON body，逐行读取 chunked response
// 基于 http_connection 的 receive_data() 实现
class http_sse_stream {
public:
    explicit http_sse_stream(http_connection& conn);

    // 发送 POST 并开始流式读取
    // 发送请求头后，逐行读取响应体并分发给 callbacks
    // 阻塞直到流结束或 on_event 返回 false
    bool post_stream(const std::string& path,
                     const nlohmann::json& body,
                     const sse_stream_callbacks& callbacks);

private:
    http_connection& conn_;
    // 内部: 处理 chunked transfer encoding
    bool read_chunked_line(std::string& line);
};

} // namespace network::http
```

实现要点:
- 基于 `http_connection::send_raw()` 发送完整 HTTP 请求（含 `Transfer-Encoding: chunked`）
- 通过 `http_connection::receive_data()` 循环读取
- 手动解析 chunked transfer encoding（读取 chunk size → 读取 chunk data → 拼接）
- 按 `\n\n` 分割 SSE 事件，按 `\n` 分割 `data:` 行
- 支持 `[DONE]` 终止信号

#### 3.5.1 llm_http_client 重写

`llm_http_client` 从 `httplib::SSLClient` 改为 `network::api::http_client`:

```cpp
// 旧:
class llm_http_client {
    std::unique_ptr<httplib::SSLClient> m_client;
};

// 新:
class llm_http_client {
    std::unique_ptr<network::api::http_client> m_client;
    std::unique_ptr<network::http::http_connection> m_stream_conn; // SSE 专用
};
```

API 保持不变（`post()` / `post_stream()` / `get()`），内部实现切换:
- `post()`: `m_client->post(path, body.dump(), "application/json")` → 解析 `response.body` 为 JSON
- `get()`: `m_client->get(path)` → 解析 `response.body` 为 JSON
- `post_stream()`: 构造 `http_sse_stream` → 循环读取 SSE 事件 → 调用 callback

#### 3.5.2 连接池利用

`network::api::http_client` 内置 `http_connection_pool`，自动复用连接。`llm_http_client` 不再需要自行管理连接生命周期。SSE 流式连接使用独立的 `http_connection`（流式期间独占连接，不归还池）。

#### 3.5.3 SSL 处理

项目 `network::ssl_context` 已封装 OpenSSL，`http_connection` 在 `use_ssl=true` 时自动处理 TLS 握手。`llm_http_client` 根据 base_url scheme 自动设置 `use_ssl`。

### 3.6 运行时集成

#### 3.6.1 Thread Pool (client_pool)

`llm_client_pool` 的 `chat_all()`、`chat_race()` 改用 `runtime::thread_pool`:

```cpp
// 旧: std::async + std::future
auto fut = std::async(std::launch::async, [&]() {
    return pool.chat(backend, messages, options);
});

// 新: runtime::thread_pool::submit()
auto token = runtime::get_pool().submit([&, backend]() {
    return pool.chat(backend, messages, options);
});
auto result = token.get();  // 阻塞等待
```

`chat_all_stream()` 中的并行广播同理改用 `submit_lightweight()`。

#### 3.6.2 Memory Token (llm_http_client)

`llm_http_client` 的 HTTP 响应缓冲改用 `runtime::memory::MemoryToken`:

```cpp
class llm_http_client {
    // 新增:
    runtime::memory::MemoryToken m_mem_token;

    // 构造时从父令牌创建:
    llm_http_client(const std::string& base_url, int timeout,
                    runtime::memory::MemoryToken* parent_token = nullptr);
};
```

每个后端在构造时传入全局 `ai_client` 内存令牌，`llm_http_client` 从中创建子令牌管理请求/响应缓冲。默认无令牌时退化为 `malloc`。

#### 3.6.3 Registry (factory)

替换 `llm_factory_registry` 自建注册表，改用 `runtime::registry::TypeRegistry`:

```cpp
// 旧:
class llm_factory_registry {
    std::unordered_map<std::string, backend_factory_fn> m_factories;
};

// 新: 直接用 TypeRegistry + 工厂函数包装
// factory.h
inline auto& llm_backend_registry() {
    return runtime::registry::type_registry_index();
}

// 注册:
llm_backend_registry().register_creator("openai", []() -> std::shared_ptr<void> {
    // ... 创建 openai_client
});

// 创建:
auto client = llm_backend_registry().create_typed<llm_client>("openai");
```

或者更简单: 保留当前 `llm_factory_registry` 接口，但内部用 `TypeRegistry` 替换 map。考虑到类型安全和向后兼容，建议保留 `llm_factory_registry` 的公开接口，内部改用 `runtime::registry::KeyValueRegistry` 存储 factory_fn（作为 blob 或 string 存储，运行时 cast）。

**最终方案**: 保留 `llm_factory_registry` 接口不变，内部从 `unordered_map` 改为 `runtime::registry::KeyValueRegistry` + 工厂函数指针存储。这样不破坏现有调用方，同时接入 runtime 注册表的线程安全保证。

### 3.7 配置文件变更

```json
{
    "default_backend": "openai",
    "default_model": "",
    "backends": {
        "openai": {
            "api_key": "",
            "base_url": "https://api.openai.com",
            "timeout": 60
        },
        "anthropic": {
            "api_key": "",
            "base_url": "https://api.anthropic.com",
            "api_version": "2023-06-01",
            "timeout": 60
        },
        "mimo": {
            "api_key": "",
            "base_url": "https://api.xiaomimimo.com",
            "timeout": 60
        },
        "lmstudio": {
            "base_url": "https://localhost:1234/v1",
            "timeout": 60,
            "gpu_layers": -1
        }
    }
}
```

变更点:
- 移除 `"ollama"` 段
- `"lmstudio"` 新增 `gpu_layers` 字段
- `"default_model"` 改为空字符串（由 `list_models()` 动态填充）

### 3.8 环境变量变更

移除:
- `LLM_OLLAMA_HOST`
- `LLM_OLLAMA_PORT`

保留/新增:
- `LLM_LMSTUDIO_BASE_URL` (保留)
- `LLM_LMSTUDIO_GPU_LAYERS` (新增)

---

## [S4] 后端能力矩阵 (重构后)

| 能力 | OpenAI | Anthropic | MiMo | LM Studio |
|------|--------|-----------|------|-----------|
| chat | ✅ | ✅ | ✅ | ✅ |
| chat_stream | ✅ | ✅ | ✅ | ✅ |
| embedding | ✅ | ❌ | ✅ | ✅ |
| vision | ✅ | ✅ | ✅ | ✅ |
| tools | ✅ | ✅ | ✅ | ✅ |
| thinking | ✅ (o1/o3) | ✅ | ✅ | ❌ |
| tts | ❌ | ❌ | ✅ | ❌ |
| list_models | ✅ /v1/models | ❌ (空) | ✅ (若支持) | ✅ /v1/models |
| load/unload | ❌ | ❌ | ❌ | ✅ 原生 API |
| pull_model | ❌ | ❌ | ❌ | ❌ (已删除 Ollama) |

---

## [S5] 测试计划

### 单元测试

| 测试 | 覆盖 |
|------|------|
| `test_llm_model_info` | `from_openai_json` / `from_lmstudio_json` 解析 |
| `test_lmstudio_native_api` | LM Studio 原生端点 mock 测试 |
| `test_list_models` | 各后端 list_models 返回值解析 |
| `test_factory_no_ollama` | 注册表中无 "ollama" |
| `test_client_pool_thread_pool` | chat_all/chat_race 使用 runtime thread_pool |
| `test_http_sse_stream` | chunked 解码 + SSE 事件分发 + [DONE] 终止 |
| `test_llm_http_client_network_lib` | post/get/post_stream 底层切换验证 |

### 集成测试

| 测试 | 说明 |
|------|------|
| `test_lmstudio_e2e` | 需真实 LM Studio 实例 (可选) |
| `test_openai_list_models` | 需 API key (CI 跳过) |

### 回归测试

- 现有 `test_ai_client` 确保不 break
- 编译检查: 全项目无 ollama 引用残留

---

## [S6] 实施顺序

```
Phase 0: SSE 流式扩展 (G9 前置)
  T0.1  新增 network/core/http_sse_stream.h/.cpp (SSE 流式 POST)
  T0.2  单元测试: mock TCP 读取验证 chunked 解析 + SSE 事件分发

Phase 1: 删减 (G1, G7)
  T1.1  删除 ollama_backend.h/.cpp
  T1.2  从 factory.cpp 移除 ollama 注册
  T1.3  从 client.h 移除 ollama_backend.h include
  T1.4  更新 client_error.h (移除 ollama 相关)
  T1.5  更新 factory.h (移除 ollama 前向声明、环境变量)
  T1.6  更新 llm_config::apply_env_overrides (移除 ollama 分支)
  T1.7  更新配置文件模板

Phase 2: 新类型 (G3)
  T2.1  types.h 新增 llm_model_info
  T2.2  client_base.h 新增 list_models() 虚方法

Phase 3: LM Studio 原生 (G2)
  T3.1  重写 lmstudio_backend.h (脱离 openai_client 继承)
  T3.2  重写 lmstudio_backend.cpp (原生 API + chat/embedding 兼容)
  T3.3  更新 factory.cpp lmstudio 注册

Phase 4: 各后端 list_models (G3)
  T4.1  openai_backend: extended_call("list_models") → list_models()
  T4.2  anthropic_backend: list_models() 返回空
  T4.3  mimo_backend: list_models() 按 API 支持情况
  T4.4  lmstudio_backend: list_models() 走 /v1/models

Phase 5: 网络库替换 (G9)
  T5.1  重写 llm_http_client.h/.cpp: 底层改用 network::api::http_client
  T5.2  post_stream() 改用 http_sse_stream 实现
  T5.3  验证: 所有后端 chat/chat_stream 正常工作

Phase 6: 运行时集成 (G4, G5, G6)
  T6.1  client_pool.h/cpp 接入 runtime::thread_pool
  T6.2  llm_http_client 接入 MemoryToken
  T6.3  factory 内部改用 runtime::registry

Phase 7: 文档 (G8)
  T7.1  更新 README.md
  T7.2  更新 CHANGELOG.md
  T7.3  更新 res/llm_config.json 模板
```

---

## [S7] 风险与降级

| 风险 | 影响 | 降级 |
|------|------|------|
| LM Studio 原生 API 端点与文档不符 | chat 不可用 | fallback 到 /v1/chat/completions |
| runtime::thread_pool 未初始化 | client_pool 崩溃 | 检查 init，fallback 到 std::async |
| MemoryToken 预算不足 | HTTP 缓冲分配失败 | fallback 到 malloc |
| Anthropic 无 /models API | list_models 返回空 | 已在设计中预期，无影响 |
| network::http_connection SSE chunked 解码不完整 | 流式输出截断 | 实现 chunked 解码单元测试覆盖 |
| network::ssl_context 与 OpenSSL 版本不兼容 | HTTPS 连接失败 | 检查 OpenSSL 版本，回退到 cpp-httplib |

---

## [S8] 不在范围内

- MiMo 后端的 TTS / thinking / web_search 重构（保持不变）
- SSE 解析器重写（保持 `llm_sse_parser` 不变，仅替换底层传输）
- 配置文件加密 / 安全存储
- cpp-httplib 的其他消费方（如 Message Node）不在本次范围
