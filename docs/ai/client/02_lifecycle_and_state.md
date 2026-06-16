# 02 — 生命周期与状态机

## 客户端生命周期

```
                    ┌──────────────┐
                    │   未创建      │
                    └──────┬───────┘
                           │ create_llm_client_from_config("openai")
                           ▼
                    ┌──────────────┐
                    │  已初始化     │ ← config 有效, SSL 连接池就绪
                    └──────┬───────┘
                           │ chat() / chat_stream() / embedding()
                           ▼
              ┌────────────┴────────────┐
              │                         │
              ▼                         ▼
     ┌──────────────┐          ┌──────────────┐
     │   同步请求    │          │   流式请求    │
     │   chat()     │          │ chat_stream() │
     └──────┬───────┘          └──────┬───────┘
            │                         │
            ▼                         ▼
     ┌──────────────┐          ┌──────────────┐
     │ 检查缓存      │          │ 检查缓存      │
     │ hit→直接返回  │          │ hit→直接返回  │
     │ miss→继续     │          │ miss→继续     │
     └──────┬───────┘          └──────┬───────┘
            │                         │
            ▼                         ▼
     ┌──────────────┐          ┌──────────────┐
     │ 构建请求 JSON │          │ 构建请求 JSON │
     │ stream=false │          │ stream=true  │
     └──────┬───────┘          └──────┬───────┘
            │                         │
            ▼                         ▼
     ┌──────────────┐          ┌──────────────┐
     │ HTTP POST    │          │ HTTP POST    │
     │ 等待完整响应  │          │ SSE 逐块接收  │
     └──────┬───────┘          └──────┬───────┘
            │                         │
            ▼                         ▼
     ┌──────────────┐          ┌──────────────┐
     │ 解析完整 JSON │          │ SSE parser   │
     │ → llm_response│          │ → chunk[]    │
     └──────┬───────┘          └──────┬───────┘
            │                         │
            ▼                         ▼
     ┌──────────────┐          ┌──────────────┐
     │ 存入缓存      │          │ callback 返回 │
     │ 返回响应      │          │ true→继续    │
     └──────────────┘          │ false→结束    │
                               └──────────────┘
```

## 请求状态机

### 同步请求状态

```
IDLE ──→ PREPARING ──→ SENDING ──→ RECEIVING ──→ PARSING ──→ COMPLETE
  │                   │            │              │            │
  │  timeout/error    │  网络错误   │  读取超时     │  JSON错误   │
  ▼                   ▼            ▼              ▼            ▼
FAILED             FAILED       FAILED         FAILED      (返回)
```

### 流式请求状态

```
IDLE ──→ PREPARING ──→ CONNECTING ──→ STREAMING ──→ COMPLETE
  │                    │               │              │
  │  config错误        │  连接失败       │  SSE解析错误  │
  ▼                    ▼               ▼              ▼
FAILED               FAILED          FAILED         (callback done)
                                        │
                                        │ callback 返回 false
                                        ▼
                                      ABORTED
```

## 配置加载流程

```
create_llm_client_from_config("openai")
  │
  ├── 1. 检查环境变量 LLM_OPENAI_API_KEY
  │      → 有值则创建 llm_config 并填充 api_key
  │
  ├── 2. 尝试加载 res/llm_config.json
  │      → 解析 JSON，找到 backends.openai 节点
  │      → 填充 base_url, timeout, api_key 等
  │
  ├── 3. 合并配置（环境变量覆盖文件）
  │      → api_key: env > json > 默认值
  │
  └── 4. 查找注册表
         → llm_factory_registry::create("openai", config)
         → 调用注册的创建函数
         → 返回 shared_ptr<openai_client>
```

## SSE 流式解析流程

```
HTTP 响应流（逐行到达）
  │
  ├── "data: {..."           → llm_sse_parser::parse_line()
  │     │
  │     ├── detect_format() → 首次调用时自动检测
  │     │     ├── 包含 "choices" → OPENAI 格式
  │     │     ├── 包含 "content_block_delta" → ANTHROPIC 格式
  │     │     ├── 包含 "response" 或 "model" → OLLAMA 格式
  │     │     └── 包含 "reasoning_content" → MIMO 格式
  │     │
  │     └── parse_xxx_chunk() → 解析为 llm_stream_chunk
  │           ├── delta_content      → 增量文本
  │           ├── delta_reasoning_content → 增量推理
  │           ├── delta_role         → 角色（首块）
  │           ├── delta_tool_calls   → 工具调用增量
  │           ├── audio_data         → 音频数据
  │           ├── done               → 流结束标记
  │           └── error              → 错误信息
  │
  └── "data: [DONE]"         → 生成 done=true 的最后一个 chunk
```

## 缓存生命周期

```
请求到达
  │
  ├── make_key(model, messages, options)
  │     → SHA-256 哈希 → cache_key
  │
  ├── get(key)
  │     ├── hit (且未过期)
  │     │     → 更新 access_count, last_access
  │     │     → 返回缓存的 llm_response
  │     │
  │     └── miss 或 expired
  │           → 继续执行实际请求
  │
  ├── 请求完成
  │     → put(key, response, ttl)
  │     → 如果 LRU 满 → 淘汰最久未访问的条目
  │
  └── 自动持久化（可选）
        → save_to_disk() → 每 N 秒保存到 JSON 文件
        → load_from_disk() → 启动时加载
```

## 客户端池生命周期

```
llm_client_pool pool;
  │
  ├── add_backend("openai", client)
  ├── add_backend("ollama", client)
  ├── add_backend("mimo", client)
  │
  ├── pool.chat("openai", messages, opts)
  │     → 查找 "openai" → 调用 openai_client->chat()
  │
  ├── pool.chat_all(messages, opts)
  │     → 并发调用所有已注册后端
  │     → 收集 vector<pair<name, response>>
  │
  └── pool.chat_race(messages, opts, timeout_ms)
        → 并发调用所有后端
        → 第一个完成的返回（取消其余）
        → 超时则全部失败
```

## 错误处理流程

```
请求异常
  │
  ├── SSL/连接错误
  │     → llm_response.error = "Connection failed: xxx"
  │     → llm_response.done = true
  │     → 不存入缓存
  │
  ├── HTTP 非 200
  │     → 解析错误 JSON（OpenAI/Anthropic/MiMo 各有格式）
  │     → llm_response.error = "API Error (429): rate limit"
  │     → 不存入缓存
  │
  ├── SSE 解析错误
  │     → llm_stream_chunk.error = "Parse error: xxx"
  │     → llm_stream_chunk.done = true
  │     → callback 返回 false
  │
  └── 能力检查失败
        → llm_client::has(CAP) 返回 false
        → 应用层应提前检查（避免运行时异常）
        → 调用不支持的能力 → 抛出 std::runtime_error
```
