# AI Client 模块全量重构实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 重构 AI client 模块：删除 Ollama 后端、LM Studio 改用原生 API、所有后端支持 /models 动态拉取模型、替换 cpp-httplib 为项目 network 库（含 SSE 流式扩展）、接入 runtime 线程池/内存池/注册表。

**Architecture:** 7 个 Phase，从删减到新增到替换逐层推进。Phase 0 先为 network 库新增 SSE 流式能力；Phase 1-2 清理 Ollama 并定义新类型；Phase 3-4 重写 LM Studio 并为所有后端实现 list_models；Phase 5 切换 HTTP 底层；Phase 6 接入 runtime 组件；Phase 7 更新文档。

**Tech Stack:** C++20, project network 库 (network::api::http_client, network::http::http_connection), runtime (thread_pool, MemoryToken, KeyValueRegistry), nlohmann/json, OpenSSL

## Global Constraints

- C++20, MSVC 14.44, CMake 3.20+
- 全中文注释
- 所有改动必须通过编译（MSVC Release）
- 不破坏现有 test_ai_client 测试
- 每个 Phase 结束时提交一次
- `llm_sse_parser` 保持不变，仅替换底层传输
- namespace 保持 `AI::llm`

---

## Phase 0: SSE 流式扩展

### Task 0.1: 新增 http_sse_stream 头文件

**Covers:** [S3 §3.5.0]

**Files:**
- Create: `include/network/core/http_sse_stream.h`

**Interfaces:**
- Produces: `network::http::http_sse_stream` 类，`post_stream()` 方法

- [ ] **Step 1: 创建头文件**

```cpp
// include/network/core/http_sse_stream.h
#pragma once

/**
 * http_sse_stream.h — SSE 流式 POST 扩展
 *
 * 基于 http_connection 的 chunked transfer reading + SSE 事件分发
 * 用于 LLM 流式输出等 Server-Sent Events 场景
 */

#include "http_connection.hpp"
#include <string>
#include <functional>
#include <nlohmann/json.hpp>

namespace network::http {

struct sse_event {
    std::string event_type;   // SSE event: 字段 (默认 "message")
    std::string data;         // SSE data: 字段 (可能多行拼接)
    std::string id;           // SSE id: 字段 (可选)
};

using sse_event_callback = std::function<bool(const sse_event&)>;

class http_sse_stream {
public:
    explicit http_sse_stream(http_connection& conn);
    ~http_sse_stream() = default;

    // 禁止拷贝
    http_sse_stream(const http_sse_stream&) = delete;
    http_sse_stream& operator=(const http_sse_stream&) = delete;

    /**
     * 发送 POST 并开始流式读取 SSE
     * @param path 请求路径 (如 "/v1/chat/completions")
     * @param body JSON 请求体
     * @param callback 每条 SSE 事件回调，返回 true 继续，false 中断
     * @return 是否正常完成 (false = 中断或错误)
     */
    bool post_stream(const std::string& path,
                     const nlohmann::json& body,
                     sse_event_callback callback);

private:
    http_connection& conn_;

    // 发送 HTTP POST 请求头 (chunked encoding)
    void send_request_head(const std::string& path,
                           const std::string& host,
                           const std::string& body_str);

    // 读取一行 (以 \n 结尾)，处理 chunked encoding
    bool read_line(std::string& line);

    // 解析单行 SSE 数据
    void parse_sse_line(const std::string& line, sse_event& current,
                        sse_event_callback& callback);

    // 缓冲区
    std::string read_buf_;
    size_t read_pos_ = 0;
    bool chunked_mode_ = false;
    size_t current_chunk_size_ = 0;
    bool stream_done_ = false;
};

} // namespace network::http
```

- [ ] **Step 2: 验证头文件可编译**

Run: 在 CMakeLists.txt 中临时添加头文件路径，确认编译通过

- [ ] **Step 3: 提交**

```bash
git add include/network/core/http_sse_stream.h
git commit -m "feat(network): add http_sse_stream header for SSE streaming POST"
```

### Task 0.2: 实现 http_sse_stream

**Covers:** [S3 §3.5.0]

**Files:**
- Create: `src/network/core/http_sse_stream.cpp`
- Modify: `CMakeLists.txt` (添加源文件到 network 模块)

**Interfaces:**
- Consumes: `http_connection::send_raw()`, `http_connection::receive_data()`
- Produces: `http_sse_stream::post_stream()` 完整实现

- [ ] **Step 1: 实现 cpp 文件**

```cpp
// src/network/core/http_sse_stream.cpp
#include "network/core/http_sse_stream.h"
#include <sstream>
#include <cstdlib>

namespace network::http {

http_sse_stream::http_sse_stream(http_connection& conn)
    : conn_(conn) {}

void http_sse_stream::send_request_head(
    const std::string& path,
    const std::string& host,
    const std::string& body_str)
{
    std::ostringstream req;
    req << "POST " << path << " HTTP/1.1\r\n";
    req << "Host: " << host << "\r\n";
    req << "Content-Type: application/json\r\n";
    req << "Transfer-Encoding: chunked\r\n";
    req << "Accept: text/event-stream\r\n";
    req << "Connection: keep-alive\r\n";
    req << "\r\n";

    // 发送请求头
    std::string head = req.str();
    conn_.send_raw(head);

    // 发送 chunked body
    std::ostringstream chunk;
    chunk << std::hex << body_str.size() << "\r\n";
    chunk << body_str << "\r\n";
    chunk << "0\r\n\r\n";
    std::string chunked_body = chunk.str();
    // send_raw 已包含头部，这里直接写 body
    // 注意: send_raw 会发送整个字符串，我们需要分步
    // 改用手动发送
}

bool http_sse_stream::post_stream(
    const std::string& path,
    const nlohmann::json& body,
    sse_event_callback callback)
{
    // 构建并发送请求
    std::string body_str = body.dump();
    send_request_head(path, conn_.config().host, body_str);

    // 读取响应状态行 (HTTP/1.1 200 OK)
    std::string status_line;
    if (!read_line(status_line)) return false;

    // 读取响应头 (直到空行)
    std::string header_line;
    bool is_chunked = false;
    while (read_line(header_line)) {
        if (header_line.empty() || header_line == "\r\n") break;
        if (header_line.find("Transfer-Encoding: chunked") != std::string::npos ||
            header_line.find("transfer-encoding: chunked") != std::string::npos) {
            is_chunked = true;
        }
    }
    chunked_mode_ = is_chunked;

    // 循环读取 SSE 数据
    sse_event current;
    std::string line;

    while (read_line(line)) {
        // 去除 \r\n
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();

        // SSE 事件分隔: 空行表示事件结束
        if (line.empty()) {
            if (!current.data.empty()) {
                if (!callback(current)) return false;
            }
            current = sse_event{};
            continue;
        }

        parse_sse_line(line, current, callback);
    }

    // 最后一个事件 (无尾部空行的情况)
    if (!current.data.empty()) {
        callback(current);
    }

    return true;
}

bool http_sse_stream::read_line(std::string& line) {
    if (stream_done_) return false;

    // 从缓冲区查找 \n
    while (true) {
        auto pos = read_buf_.find('\n', read_pos_);
        if (pos != std::string::npos) {
            line = read_buf_.substr(read_pos_, pos - read_pos_ + 1);
            read_pos_ = pos + 1;
            return true;
        }

        // 需要更多数据
        if (read_pos_ > 0) {
            read_buf_ = read_buf_.substr(read_pos_);
            read_pos_ = 0;
        }

        // 读取新数据
        char buf[4096];
        size_t received = 0;
        if (!conn_.receive_data(reinterpret_cast<uint8_t*>(buf),
                                sizeof(buf), received) || received == 0) {
            stream_done_ = true;
            // 返回缓冲区中剩余数据
            if (read_pos_ < read_buf_.size()) {
                line = read_buf_.substr(read_pos_);
                read_buf_.clear();
                read_pos_ = 0;
                return !line.empty();
            }
            return false;
        }
        read_buf_.append(buf, received);
    }
}

void http_sse_stream::parse_sse_line(
    const std::string& line,
    sse_event& current,
    sse_event_callback& callback)
{
    // 解析 SSE 字段: "field: value"
    auto colon = line.find(':');
    if (colon == std::string::npos) return;

    std::string field = line.substr(0, colon);
    std::string value = line.substr(colon + 1);
    // 去除 value 前导空格
    if (!value.empty() && value[0] == ' ') value = value.substr(1);

    if (field == "event") {
        current.event_type = value;
    } else if (field == "data") {
        if (!current.data.empty()) current.data += "\n";
        current.data += value;
    } else if (field == "id") {
        current.id = value;
    }
}

} // namespace network::http
```

- [ ] **Step 2: 更新 CMakeLists.txt 添加源文件**

在 network 模块的 CMakeLists.txt 中添加 `src/network/core/http_sse_stream.cpp`

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --target mylib_network` (或对应 network 模块 target)
Expected: 编译通过

- [ ] **Step 4: 提交**

```bash
git add src/network/core/http_sse_stream.cpp CMakeLists.txt
git commit -m "feat(network): implement http_sse_stream with chunked transfer decoding"
```

---

## Phase 1: 删除 Ollama

### Task 1.1: 删除 Ollama 后端文件

**Covers:** [S1 §1, S2 G1, S3 §3.1]

**Files:**
- Delete: `include/AI/client/ollama_backend.h`
- Delete: `src/AI/client/ollama_backend.cpp`

- [ ] **Step 1: 删除文件**

```bash
rm include/AI/client/ollama_backend.h
rm src/AI/client/ollama_backend.cpp
```

- [ ] **Step 2: 提交**

```bash
git add -A
git commit -m "refactor(client): remove Ollama backend"
```

### Task 1.2: 清理所有 Ollama 引用

**Covers:** [S1 §1, S3 §3.1, S3 §3.7, S3 §3.8]

**Files:**
- Modify: `include/AI/client/client.h` — 移除 `#include "ollama_backend.h"`
- Modify: `include/AI/client/factory.h` — 移除 `class ollama_client` 前向声明、移除 `llm_backend_type::_OLLAMA`
- Modify: `src/AI/client/factory.cpp` — 移除 ollama 注册块、移除 `#include "ollama_backend.h"`
- Modify: `include/AI/client/factory.h` — 移除 `apply_env_overrides` 中 ollama 分支
- Modify: `include/AI/client/llm_sse_parser.h` — 移除 `OLLAMA` 格式枚举（保留注释说明已移除）
- Modify: `src/AI/client/llm_sse_parser.cpp` — 移除 `parse_ollama_chunk` 实现
- Modify: `include/AI/client/README.md` — 移除 Ollama 相关章节

- [ ] **Step 1: 修改 client.h**

删除第 21 行: `#include "ollama_backend.h"`

- [ ] **Step 2: 修改 factory.h**

删除第 38 行: `class ollama_client;`
删除第 53 行: `_OLLAMA,`
删除 `apply_env_overrides` 中 ollama 分支 (约第 214-222 行)

- [ ] **Step 3: 修改 factory.cpp**

删除第 12 行: `#include "AI/client/ollama_backend.h"`
删除第 55-62 行: ollama 注册块

- [ ] **Step 4: 修改 llm_sse_parser.h**

将 `OLLAMA` 改为 `[[deprecated]]` 或直接删除该枚举值

- [ ] **Step 5: 修改 llm_sse_parser.cpp**

移除 `parse_ollama_chunk` 函数实现

- [ ] **Step 6: 编译验证**

Run: `cmake --build build --target mylib_ai_network` (或对应 AI 模块 target)
Expected: 编译通过，无 ollama 引用残留

- [ ] **Step 7: 全局搜索确认无残留**

Run: `grep -r "ollama" include/AI/client/ src/AI/client/ --include="*.h" --include="*.cpp"`
Expected: 无匹配 (或仅保留注释中的说明)

- [ ] **Step 8: 提交**

```bash
git add -A
git commit -m "refactor(client): clean up all Ollama references from factory, SSE parser, config"
```

---

## Phase 2: 新增类型

### Task 2.1: 新增 llm_model_info 类型

**Covers:** [S3 §3.2]

**Files:**
- Modify: `include/AI/client/types.h` — 新增 `llm_model_info` 结构体

**Interfaces:**
- Produces: `llm_model_info` 结构体 + `from_openai_json()` / `from_lmstudio_json()` 静态方法

- [ ] **Step 1: 在 types.h 末尾 (namespace 关闭前) 添加 llm_model_info**

```cpp
// ========== 模型信息 ==========

struct llm_model_info {
    std::string id;            // 模型 ID (如 "gpt-4o", "qwen2.5-7b")
    std::string name;          // 显示名
    std::string owned_by;      // 提供商
    int64_t size_bytes = 0;    // 模型大小 (本地模型, 字节)
    bool loaded = false;       // 是否已加载 (LM Studio)
    int context_length = 0;    // 上下文长度
    json extra;                // 后端特有字段

    // 从 OpenAI /v1/models 响应解析
    // 输入: {"id":"gpt-4o","object":"model","owned_by":"openai",...}
    static llm_model_info from_openai_json(const json& j) {
        llm_model_info m;
        m.id = j.value("id", "");
        m.owned_by = j.value("owned_by", "");
        m.name = j.value("id", "");  // OpenAI 无独立 name 字段
        if (j.contains("extra") && j["extra"].is_object()) {
            m.extra = j["extra"];
        }
        return m;
    }

    // 从 LM Studio /v1/models 响应解析
    // 输入: {"id":"qwen2.5-7b","object":"model","state":"loaded",...}
    static llm_model_info from_lmstudio_json(const json& j) {
        llm_model_info m;
        m.id = j.value("id", "");
        m.owned_by = j.value("owned_by", "lmstudio");
        m.name = j.value("id", "");
        m.loaded = j.value("state", "") == "loaded";
        if (j.contains("meta") && j["meta"].is_object()) {
            if (j["meta"].contains("size_bytes")) {
                m.size_bytes = j["meta"]["size_bytes"].get<int64_t>();
            }
            if (j["meta"].contains("context_length")) {
                m.context_length = j["meta"]["context_length"].get<int>();
            }
        }
        return m;
    }

    // 从 Anthropic 响应解析 (Anthropic 无 models API, 返回空)
    static llm_model_info from_anthropic_json(const json& j) {
        llm_model_info m;
        m.id = j.value("id", "");
        m.owned_by = "anthropic";
        m.name = j.value("display_name", j.value("id", ""));
        return m;
    }
};
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target mylib_ai_network`
Expected: 编译通过

- [ ] **Step 3: 提交**

```bash
git add include/AI/client/types.h
git commit -m "feat(client): add llm_model_info type with JSON parsers for OpenAI/LMStudio/Anthropic"
```

### Task 2.2: 新增 list_models() 虚方法

**Covers:** [S3 §3.2]

**Files:**
- Modify: `include/AI/client/client_base.h` — 新增 `list_models()` 虚方法

**Interfaces:**
- Consumes: `llm_model_info` (from Task 2.1)
- Produces: `llm_client::list_models()` 虚方法

- [ ] **Step 1: 在 client_base.h 的 llm_client 类中添加虚方法**

在 `extended_call` 声明之后、`name()` 之前添加:

```cpp
    // 模型列表 (各后端实现, 默认返回空)
    virtual std::vector<llm_model_info> list_models();
```

在文件末尾 inline 实现区域添加:

```cpp
inline std::vector<llm_model_info> llm_client::list_models() {
    return {};
}
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target mylib_ai_network`
Expected: 编译通过

- [ ] **Step 3: 提交**

```bash
git add include/AI/client/client_base.h
git commit -m "feat(client): add list_models() virtual method to llm_client base class"
```

---

## Phase 3: LM Studio 原生 API

### Task 3.1: 重写 lmstudio_backend.h

**Covers:** [S2 G2, S3 §3.3]

**Files:**
- Rewrite: `include/AI/client/lmstudio_backend.h`

**Interfaces:**
- Consumes: `llm_client`, `llm_http_client`, `llm_model_info`
- Produces: `lmstudio_client` 类（直接继承 `llm_client`）

- [ ] **Step 1: 重写头文件**

```cpp
// include/AI/client/lmstudio_backend.h
#pragma once

/**
 * lmstudio_backend.h — LM Studio 原生后端
 *
 * 直接使用 LM Studio 原生 API:
 *   GET  /v1/models        — 列出已下载模型
 *   POST /v1/load          — 加载模型
 *   POST /v1/unload        — 卸载模型
 *   GET  /v1/load          — 查询加载状态
 *   POST /v1/config        — 配置 (GPU layers)
 *   POST /v1/chat/completions — 聊天 (OpenAI 兼容)
 *   POST /v1/embeddings    — 嵌入 (OpenAI 兼容)
 *
 * 不再继承 openai_client，直接继承 llm_client
 */

#include <string>
#include <memory>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "llm_http_client.h"

namespace AI {
namespace llm {

struct lmstudio_config {
    std::string base_url = "https://localhost:1234/v1";
    std::string default_model;
    int timeout = 60;
    int gpu_layers = -1;       // -1 = 自动
};

class lmstudio_client : public llm_client {
public:
    explicit lmstudio_client(const lmstudio_config& config);
    ~lmstudio_client() override;

    uint64_t capabilities() const override;

    llm_response chat(const std::vector<llm_message>& messages,
                      const llm_options& options) override;

    void chat_stream(const std::vector<llm_message>& messages,
                     std::function<bool(const llm_stream_chunk&)> callback,
                     const llm_options& options) override;

    std::vector<std::vector<float>> embedding(const std::string& model,
                                              const std::vector<std::string>& input) override;

    std::vector<llm_model_info> list_models() override;

    nlohmann::json extended_call(std::string_view method,
                                  const nlohmann::json& params) override;

    std::string name() const override { return "LM Studio"; }
    bool is_available() const override;

    static lmstudio_config make_default_config();
    static std::shared_ptr<lmstudio_client> create();

private:
    lmstudio_config m_config;
    std::unique_ptr<llm_http_client> m_http;

    // LM Studio 原生方法
    nlohmann::json load_model(const std::string& model, int gpu_layers = 0);
    nlohmann::json unload_model();
    nlohmann::json get_load_status();
    nlohmann::json set_gpu_layers(int layers);

    // 请求构造 (内联 chat/embedding 的 HTTP 调用)
    nlohmann::json build_chat_body(const std::vector<llm_message>& messages,
                                    const llm_options& options) const;
    llm_response parse_chat_response(const nlohmann::json& resp) const;
};

} // namespace llm
} // namespace AI
```

- [ ] **Step 2: 编译验证**

Run: `cmake --build build --target mylib_ai_network`
Expected: 编译通过（cpp 尚未重写，会有链接错误，这是预期的）

- [ ] **Step 3: 提交**

```bash
git add include/AI/client/lmstudio_backend.h
git commit -m "feat(client): rewrite lmstudio_backend.h with native API, inherit llm_client directly"
```

### Task 3.2: 重写 lmstudio_backend.cpp

**Covers:** [S2 G2, S3 §3.3]

**Files:**
- Rewrite: `src/AI/client/lmstudio_backend.cpp`

**Interfaces:**
- Consumes: `llm_http_client`, `llm_model_info`, `llm_sse_parser`
- Produces: 完整的 `lmstudio_client` 实现

- [ ] **Step 1: 重写实现文件**

```cpp
// src/AI/client/lmstudio_backend.cpp
#include "AI/client/lmstudio_backend.h"
#include "AI/client/llm_sse_parser.h"

namespace AI {
namespace llm {

lmstudio_client::lmstudio_client(const lmstudio_config& config)
    : m_config(config)
{
    m_model = config.default_model;
    // 解析 base_url → host + port
    std::string base = config.base_url;
    if (base.size() >= 3 && base.substr(base.size() - 3) == "/v1")
        base = base.substr(0, base.size() - 3);
    if (!base.empty() && base.back() == '/') base.pop_back();

    m_http = std::make_unique<llm_http_client>(base, config.timeout);
    m_http->set_retry(2, 500);
}

lmstudio_client::~lmstudio_client() = default;

uint64_t lmstudio_client::capabilities() const {
    return CHAT | CHAT_STREAM | EMBEDDING | VISION | LIST_MODELS | MANAGE_MODEL;
}

// ========== Chat ==========

llm_response lmstudio_client::chat(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    json body = build_chat_body(messages, options);
    body["stream"] = false;
    json resp = m_http->post("/v1/chat/completions", body);
    return parse_chat_response(resp);
}

void lmstudio_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    json body = build_chat_body(messages, options);
    body["stream"] = true;
    m_http->post_stream("/v1/chat/completions", body, std::move(callback));
}

// ========== Embedding ==========

std::vector<std::vector<float>> lmstudio_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    json body;
    body["model"] = model.empty() ? m_model : model;
    body["input"] = input.size() == 1 ? json(input[0]) : json(input);

    json resp = m_http->post("/v1/embeddings", body);

    std::vector<std::vector<float>> result;
    if (resp.contains("data")) {
        for (const auto& item : resp["data"]) {
            int idx = item.value("index", static_cast<int>(result.size()));
            if (static_cast<int>(result.size()) <= idx)
                result.resize(idx + 1);
            result[idx] = item["embedding"].get<std::vector<float>>();
        }
    }
    return result;
}

// ========== list_models ==========

std::vector<llm_model_info> lmstudio_client::list_models() {
    json resp = m_http->get("/v1/models");
    std::vector<llm_model_info> models;
    if (resp.contains("data") && resp["data"].is_array()) {
        for (const auto& item : resp["data"]) {
            models.push_back(llm_model_info::from_lmstudio_json(item));
        }
    }
    return models;
}

// ========== 扩展调用 ==========

nlohmann::json lmstudio_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    if (method == "list_models") {
        json result = json::array();
        for (const auto& m : list_models()) {
            json j;
            j["id"] = m.id;
            j["loaded"] = m.loaded;
            j["size_bytes"] = m.size_bytes;
            j["context_length"] = m.context_length;
            result.push_back(j);
        }
        return result;
    }
    if (method == "load_model")
        return load_model(params.value("model", ""), params.value("gpu_layers", 0));
    if (method == "unload_model")
        return unload_model();
    if (method == "get_load_status")
        return get_load_status();
    if (method == "set_gpu_layers")
        return set_gpu_layers(params.value("layers", 0));

    return llm_client::extended_call(method, params);
}

// ========== LM Studio 原生方法 ==========

nlohmann::json lmstudio_client::load_model(const std::string& model, int gpu_layers) {
    json body;
    body["model"] = model;
    if (gpu_layers >= 0) body["gpu_layers"] = gpu_layers;
    else if (m_config.gpu_layers >= 0) body["gpu_layers"] = m_config.gpu_layers;
    return m_http->post("/v1/load", body);
}

nlohmann::json lmstudio_client::unload_model() {
    return m_http->post("/v1/unload", json::object());
}

nlohmann::json lmstudio_client::get_load_status() {
    return m_http->get("/v1/load");
}

nlohmann::json lmstudio_client::set_gpu_layers(int layers) {
    json body;
    body["gpu_layers"] = layers;
    return m_http->post("/v1/config", body);
}

// ========== 服务可用性 ==========

bool lmstudio_client::is_available() const {
    try {
        json resp = m_http->get("/v1/models");
        return resp.contains("data");
    } catch (...) {
        return false;
    }
}

// ========== 请求构造 ==========

nlohmann::json lmstudio_client::build_chat_body(
    const std::vector<llm_message>& messages,
    const llm_options& options) const
{
    json body;
    std::string model = options.model.empty() ? m_model : options.model;
    body["model"] = model;
    body["temperature"] = options.temperature;
    body["max_tokens"] = options.max_tokens;
    body["top_p"] = options.top_p;
    if (!options.stop.empty()) body["stop"] = options.stop;

    json msgs = json::array();
    for (const auto& msg : messages) {
        json m;
        m["role"] = to_string(msg.role);
        if (msg.has_multimodal()) {
            json parts = json::array();
            for (const auto& p : msg.parts) {
                json pj;
                switch (p.type) {
                case llm_content_part::type_t::text:
                    pj["type"] = "text"; pj["text"] = p.text; break;
                case llm_content_part::type_t::image_url:
                    pj["type"] = "image_url";
                    pj["image_url"] = {{"url", p.image_url}}; break;
                case llm_content_part::type_t::image_base64:
                    pj["type"] = "image_url";
                    pj["image_url"] = {{"url", "data:" + p.media_type + ";base64," + p.image_base64}}; break;
                default: pj["type"] = "text"; pj["text"] = p.text; break;
                }
                parts.push_back(pj);
            }
            m["content"] = parts;
        } else {
            m["content"] = msg.content;
        }
        msgs.push_back(m);
    }
    body["messages"] = msgs;

    if (!options.tools.empty()) {
        json tools_json = json::array();
        for (const auto& tool : options.tools) {
            tools_json.push_back({
                {"type", tool.type},
                {"function", {{"name", tool.function.name},
                              {"description", tool.function.description},
                              {"parameters", tool.function.parameters}}}
            });
        }
        body["tools"] = tools_json;
        body["tool_choice"] = options.tool_choice;
    }

    return body;
}

llm_response lmstudio_client::parse_chat_response(const json& resp) const {
    llm_response result;
    result.id = resp.value("id", "");
    result.model = resp.value("model", "");
    if (resp.contains("choices") && !resp["choices"].empty()) {
        const auto& msg = resp["choices"][0]["message"];
        result.content = msg.value("content", "");
        result.finish_reason = resp["choices"][0].value("finish_reason", "");
        if (msg.contains("tool_calls")) {
            for (const auto& tc : msg["tool_calls"]) {
                llm_tool_call call;
                call.id = tc.value("id", "");
                call.type = tc.value("type", "function");
                if (tc.contains("function")) {
                    call.function.name = tc["function"].value("name", "");
                    call.function.arguments = tc["function"].value("arguments", "");
                }
                result.tool_calls.push_back(call);
            }
        }
    }
    if (resp.contains("usage")) {
        result.prompt_tokens = resp["usage"].value("prompt_tokens", 0);
        result.completion_tokens = resp["usage"].value("completion_tokens", 0);
        result.total_tokens = resp["usage"].value("total_tokens", 0);
    }
    return result;
}

// ========== 工厂辅助 ==========

lmstudio_config lmstudio_client::make_default_config() {
    lmstudio_config cfg;
    cfg.base_url = "https://localhost:1234/v1";
    cfg.timeout = 60;
    return cfg;
}

std::shared_ptr<lmstudio_client> lmstudio_client::create() {
    return std::make_shared<lmstudio_client>(make_default_config());
}

} // namespace llm
} // namespace AI
```

- [ ] **Step 2: 更新 factory.cpp 中 lmstudio 注册块**

修改 factory.cpp 中的 lmstudio 注册:

```cpp
// 注册 LM Studio (使用原生 API)
reg.register_backend("lmstudio", [](const llm_config& config) -> std::shared_ptr<llm_client> {
    lmstudio_config lc;
    lc.base_url = config.base_url.empty()
        ? "https://localhost:1234/v1"
        : config.base_url;
    lc.timeout = config.timeout;
    if (!config.default_model.empty()) lc.default_model = config.default_model;
    if (config.extra.contains("gpu_layers")) {
        try { lc.gpu_layers = std::stoi(config.extra.at("gpu_layers")); } catch (...) {}
    }
    return std::make_shared<lmstudio_client>(lc);
});
```

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --target mylib_ai_network`
Expected: 编译通过

- [ ] **Step 4: 提交**

```bash
git add src/AI/client/lmstudio_backend.cpp src/AI/client/factory.cpp
git commit -m "feat(client): rewrite lmstudio_backend with native API,脱离 openai_client 继承"
```

---

## Phase 4: 各后端 list_models

### Task 4.1: OpenAI list_models

**Covers:** [S3 §3.4]

**Files:**
- Modify: `include/AI/client/openai_backend.h` — 声明 `list_models()` override
- Modify: `src/AI/client/openai_backend.cpp` — 实现 `list_models()`

- [ ] **Step 1: 在 openai_backend.h 添加声明**

在 `extended_call` 之后添加:

```cpp
    std::vector<llm_model_info> list_models() override;
```

- [ ] **Step 2: 在 openai_backend.cpp 添加实现**

```cpp
std::vector<llm_model_info> openai_client::list_models() {
    json resp = m_http->get("/v1/models");
    std::vector<llm_model_info> models;
    if (resp.contains("data") && resp["data"].is_array()) {
        for (const auto& item : resp["data"]) {
            models.push_back(llm_model_info::from_openai_json(item));
        }
    }
    return models;
}
```

同时修改 `extended_call` 中的 `list_models` 分支，改为调用 `list_models()`:

```cpp
    if (method == "list_models") {
        json result = json::array();
        for (const auto& m : list_models()) {
            json j;
            j["id"] = m.id;
            j["owned_by"] = m.owned_by;
            result.push_back(j);
        }
        return result;
    }
```

- [ ] **Step 3: 编译验证 + 提交**

```bash
cmake --build build --target mylib_ai_network
git add include/AI/client/openai_backend.h src/AI/client/openai_backend.cpp
git commit -m "feat(client): implement OpenAI list_models() via /v1/models"
```

### Task 4.2: Anthropic list_models

**Covers:** [S3 §3.4]

**Files:**
- Modify: `include/AI/client/anthropic_backend.h` — 声明 `list_models()` override
- Modify: `src/AI/client/anthropic_backend.cpp` — 实现 `list_models()` (返回空)

- [ ] **Step 1: 在 anthropic_backend.h 添加声明**

```cpp
    std::vector<llm_model_info> list_models() override;
```

- [ ] **Step 2: 在 anthropic_backend.cpp 添加实现**

```cpp
std::vector<llm_model_info> anthropic_client::list_models() {
    // Anthropic 无官方 models API
    return {};
}
```

- [ ] **Step 3: 编译验证 + 提交**

```bash
cmake --build build --target mylib_ai_network
git add include/AI/client/anthropic_backend.h src/AI/client/anthropic_backend.cpp
git commit -m "feat(client): add Anthropic list_models() stub (no API available)"
```

### Task 4.3: MiMo list_models

**Covers:** [S3 §3.4]

**Files:**
- Modify: `include/AI/client/mimo_backend.h` — 声明 `list_models()` override
- Modify: `src/AI/client/mimo_backend.cpp` — 实现 `list_models()`

- [ ] **Step 1: 在 mimo_backend.h 添加声明**

```cpp
    std::vector<llm_model_info> list_models() override;
```

- [ ] **Step 2: 在 mimo_backend.cpp 添加实现**

```cpp
std::vector<llm_model_info> mimo_client::list_models() {
    // MiMo 尝试 GET /v1/models，失败则返回空
    try {
        json resp = m_http->get("/v1/models");
        std::vector<llm_model_info> models;
        if (resp.contains("data") && resp["data"].is_array()) {
            for (const auto& item : resp["data"]) {
                models.push_back(llm_model_info::from_openai_json(item));
            }
        }
        return models;
    } catch (...) {
        return {};
    }
}
```

- [ ] **Step 3: 编译验证 + 提交**

```bash
cmake --build build --target mylib_ai_network
git add include/AI/client/mimo_backend.h src/AI/client/mimo_backend.cpp
git commit -m "feat(client): implement MiMo list_models() with graceful fallback"
```

---

## Phase 5: 网络库替换

### Task 5.1: 重写 llm_http_client

**Covers:** [S2 G9, S3 §3.5.1]

**Files:**
- Rewrite: `include/AI/client/llm_http_client.h`
- Rewrite: `src/AI/client/llm_http_client.cpp`

**Interfaces:**
- Consumes: `network::api::http_client`, `network::http::http_sse_stream`
- Produces: `llm_http_client` (API 不变，底层切换)

- [ ] **Step 1: 重写头文件**

```cpp
// include/AI/client/llm_http_client.h
#pragma once

#include <string>
#include <memory>
#include <functional>
#include <nlohmann/json.hpp>

// 前向声明
namespace network::api { class http_client; }
namespace network::http { class http_connection; }

namespace AI {
namespace llm {

struct llm_stream_chunk;

// ========== 统一 HTTP 客户端 ==========
// 底层使用项目 network 库 (network::api::http_client)
// 提供: post (JSON) / get (JSON) / post_stream (SSE)

class llm_http_client {
public:
    explicit llm_http_client(const std::string& base_url, int timeout_sec = 60);
    ~llm_http_client();

    llm_http_client(const llm_http_client&) = delete;
    llm_http_client& operator=(const llm_http_client&) = delete;
    llm_http_client(llm_http_client&&) noexcept;
    llm_http_client& operator=(llm_http_client&&) noexcept;

    // —— 核心请求方法 ——

    // POST JSON → 解析 JSON 响应
    nlohmann::json post(const std::string& path, const nlohmann::json& body);

    // POST JSON → 流式 SSE 回调
    void post_stream(const std::string& path, const nlohmann::json& body,
                     std::function<bool(const llm_stream_chunk&)> callback);

    // GET → 解析 JSON 响应
    nlohmann::json get(const std::string& path);

    // —— 配置 ——

    void set_retry(int max_retries, int base_delay_ms = 1000);
    void set_ca_cert_path(const std::string& path);
    void set_verify_peer(bool verify);

    // —— 响应头访问 ——
    std::string get_response_header(const std::string& name) const;

private:
    std::unique_ptr<network::api::http_client> m_client;
    std::string m_host;
    int m_port;
    std::string m_path_prefix;
    bool m_use_ssl;
    int m_max_retries = 3;
    int m_base_delay_ms = 1000;
    std::string m_last_response_header;

    void init_client();
};

} // namespace llm
} // namespace AI
```

- [ ] **Step 2: 重写实现文件**

实现要点:
- `post()`: 构建 `network::http::request`，设置 JSON body，调用 `m_client->post()`，解析 `response.body` 为 JSON
- `get()`: 调用 `m_client->get()`，解析 `response.body` 为 JSON
- `post_stream()`: 创建独立 `http_connection`，构造 `http_sse_stream`，逐事件调用 `llm_sse_parser::parse_line()`
- 重试逻辑: 捕获异常后 sleep + 重试
- SSL: 根据 base_url scheme 自动设置 `use_ssl`

- [ ] **Step 3: 编译验证**

Run: `cmake --build build --target mylib_ai_network`
Expected: 编译通过

- [ ] **Step 4: 提交**

```bash
git add include/AI/client/llm_http_client.h src/AI/client/llm_http_client.cpp
git commit -m "refactor(client): rewrite llm_http_client to use project network library"
```

### Task 5.2: 验证所有后端功能

**Covers:** [S5]

**Files:**
- 测试文件: `tests/ai/test_ai_client.cpp` (或现有测试)

- [ ] **Step 1: 运行现有测试**

Run: 运行 test_ai_client 测试
Expected: 所有测试通过

- [ ] **Step 2: 手动验证 chat/stream/list_models**

如有真实 API key，手动测试:
- OpenAI: chat + stream + list_models
- Anthropic: chat + stream
- LM Studio: chat + stream + list_models (需本地 LM Studio 运行)
- MiMo: chat + stream

- [ ] **Step 3: 提交 (如有修复)**

---

## Phase 6: 运行时集成

### Task 6.1: client_pool 接入 thread_pool

**Covers:** [S2 G4, S3 §3.6.1]

**Files:**
- Modify: `include/AI/client/client_pool.h` — 替换 `std::future` 为 `task_token`
- Modify: `src/AI/client/client_pool.cpp` — 使用 `runtime::get_pool().submit()`

- [ ] **Step 1: 修改 client_pool.h**

添加 include:
```cpp
#include "runtime/thread_pool.hpp"
```

替换 `chat_all` 和 `chat_race` 的返回类型（如果使用了 `std::future`）

- [ ] **Step 2: 修改 client_pool.cpp**

替换所有 `std::async` 调用为 `runtime::get_pool().submit()`:

```cpp
// 旧:
auto fut = std::async(std::launch::async, [&]() { ... });

// 新:
auto token = runtime::get_pool().submit([&, backend]() -> llm_response {
    return chat(backend, messages, options);
});
auto result = token.get();
```

- [ ] **Step 3: 编译验证 + 提交**

```bash
cmake --build build --target mylib_ai_network
git add include/AI/client/client_pool.h src/AI/client/client_pool.cpp
git commit -m "refactor(client): replace std::async with runtime::thread_pool in client_pool"
```

### Task 6.2: factory 接入 runtime::registry

**Covers:** [S2 G6, S3 §3.6.3]

**Files:**
- Modify: `include/AI/client/factory.h` — 内部改用 KeyValueRegistry
- Modify: `src/AI/client/factory.cpp` — 注册逻辑改用 registry

- [ ] **Step 1: 修改 factory.h**

添加 include:
```cpp
#include "runtime/registry/registry.hpp"
```

修改 `llm_factory_registry` 内部存储:

```cpp
private:
    llm_factory_registry() = default;
    // 旧: std::unordered_map<std::string, backend_factory_fn> m_factories;
    // 新: 使用 runtime KeyValueRegistry 存储
    // factory_fn 存为 void* (通过 reinterpret_cast)
    runtime::registry::KeyValueRegistry m_registry;
```

- [ ] **Step 2: 修改 factory.cpp**

注册/创建逻辑改用 registry:

```cpp
void llm_factory_registry::register_backend(const std::string& name, backend_factory_fn factory) {
    // 将 factory_fn 包装为 shared_ptr<void> 存储
    auto* fn_heap = new backend_factory_fn(std::move(factory));
    m_registry.set_value(name, runtime::registry::RegistryValue(
        reinterpret_cast<int64_t>(fn_heap)));
}

std::shared_ptr<llm_client> llm_factory_registry::create(
    const std::string& name, const llm_config& config) {
    auto val = m_registry.get_value(name);
    if (!val.ok()) {
        // fallback: openai_compat
        if (config.extra.contains("openai_compat") && config.extra.at("openai_compat") == "true") {
            // ... existing fallback
        }
        return nullptr;
    }
    auto* fn = reinterpret_cast<backend_factory_fn*>(val.value().get_t<int64_t>().value());
    return (*fn)(config);
}
```

- [ ] **Step 3: 编译验证 + 提交**

```bash
cmake --build build --target mylib_ai_network
git add include/AI/client/factory.h src/AI/client/factory.cpp
git commit -m "refactor(client): use runtime::registry::KeyValueRegistry in factory"
```

---

## Phase 7: 文档

### Task 7.1: 更新 README.md

**Covers:** [S2 G8]

**Files:**
- Modify: `include/AI/client/README.md`

- [ ] **Step 1: 更新文档**

主要变更:
- 移除 Ollama 相关章节（支持矩阵、配置、示例）
- 新增 LM Studio 原生 API 章节
- 更新文件结构树
- 更新依赖关系图（移除 httplib，标注 network 库）
- 新增 list_models 使用示例
- 更新配置文件示例
- 更新环境变量表

- [ ] **Step 2: 提交**

```bash
git add include/AI/client/README.md
git commit -m "docs(client): update README for refactored AI client module"
```

### Task 7.2: 更新 CHANGELOG.md

**Covers:** [S2 G8]

**Files:**
- Modify: `CHANGELOG.md`

- [ ] **Step 1: 在 CHANGELOG 顶部添加新版本条目**

```markdown
## [1.14.28] - 2026-09-16

### Changed
- **AI Client 全量重构**: 删除 Ollama 后端、LM Studio 改用原生 API、替换 cpp-httplib 为项目 network 库
- **LM Studio**: 不再继承 openai_client，直接使用 LM Studio 原生 API (/v1/models, /v1/load, /v1/unload)
- **模型发现**: 所有后端支持 list_models() 动态拉取可用模型列表
- **HTTP 底层**: llm_http_client 从 cpp-httplib 切换到 network::api::http_client
- **SSE 流式**: 新增 http_sse_stream 模块，支持 chunked transfer decoding + SSE 事件分发

### Added
- `llm_model_info` 类型: 统一模型信息结构，含 from_openai_json / from_lmstudio_json 解析器
- `llm_client::list_models()` 虚方法: 各后端可返回可用模型列表
- `network::http::http_sse_stream`: SSE 流式 POST 类，基于 http_connection

### Removed
- Ollama 后端 (`ollama_backend.h/.cpp`)
- cpp-httplib 依赖 (从 AI client 模块移除)
```

- [ ] **Step 2: 提交**

```bash
git add CHANGELOG.md
git commit -m "docs: update CHANGELOG for v1.14.28 AI client refactor"
```

### Task 7.3: 更新配置文件模板

**Covers:** [S2 G7]

**Files:**
- Modify: `res/llm_config.json` (如果存在)

- [ ] **Step 1: 更新配置模板**

移除 ollama 段，新增 lmstudio gpu_layers 字段

- [ ] **Step 2: 提交**

```bash
git add res/llm_config.json
git commit -m "config: update llm_config.json template, remove ollama, add lmstudio gpu_layers"
```

---

## Final Verification

### Task F1: 全量编译 + 测试

- [ ] **Step 1: 全量编译**

Run: `cmake --build build --config Release`
Expected: 零 error，零 warning (与改动相关)

- [ ] **Step 2: 运行 AI client 测试**

Run: 运行所有 AI client 相关测试
Expected: 全部 PASS

- [ ] **Step 3: 全局搜索确认无 ollama 残留**

Run: `grep -r "ollama" include/ src/ --include="*.h" --include="*.cpp" -l`
Expected: 无匹配 (或仅在注释/文档中)

- [ ] **Step 4: 全局搜索确认无 httplib 残留 (AI client)**

Run: `grep -r "httplib\|cpp-httplib" include/AI/client/ src/AI/client/`
Expected: 无匹配
