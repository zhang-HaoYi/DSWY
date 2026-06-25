# 04 — API 核心字典：客户端基类与工厂

> `client_base.h` + `factory.h` — 能力系统、缓存集成、扩展调用、配置管理、注册式工厂

## 命名空间

```
AI::llm  — 所有类型
```

---

## `llm_client` — 客户端抽象基类

所有后端客户端的基类。继承 `std::enable_shared_from_this<llm_client>` 以支持安全的 `shared_from_this()`。

### 能力位掩码

```cpp
enum capability : uint64_t {
    CHAT              = 1ULL << 0,   // 对话补全
    CHAT_STREAM       = 1ULL << 1,   // 流式对话
    EMBEDDING         = 1ULL << 2,   // 向量嵌入
    VISION            = 1ULL << 3,   // 多模态图片理解
    AUDIO_INPUT       = 1ULL << 4,   // 音频输入理解
    TTS               = 1ULL << 5,   // 文本转语音
    THINKING          = 1ULL << 6,   // 深度思考/推理链
    TOOLS             = 1ULL << 7,   // 工具调用 (Function Calling)
    STRUCTURED_OUTPUT = 1ULL << 8,   // 结构化输出 (JSON Schema)
    LIST_MODELS       = 1ULL << 9,   // 列出可用模型
    PULL_MODEL        = 1ULL << 10,  // 拉取模型
    MANAGE_MODEL      = 1ULL << 11,  // 加载/卸载模型
};
```

### 能力查询

```cpp
// 获取全部能力位掩码
virtual uint64_t capabilities() const = 0;

// 检查是否支持某个能力
bool has(capability c) const;
```

使用示例：

```cpp
auto client = create_llm_client_from_config("openai");

if (client->has(llm_client::CHAT)) {
    auto resp = client->chat(messages, opts);
}
if (client->has(llm_client::EMBEDDING)) {
    auto vecs = client->embedding(model, inputs);
}
if (client->has(llm_client::TOOLS)) {
    // 工具调用...
}
```

### 核心虚方法

| 方法 | 签名 | 说明 |
|------|------|------|
| `chat` | `llm_response chat(const vector<llm_message>&, const llm_options&)` | 同步对话补全 |
| `chat_stream` | `void chat_stream(const vector<llm_message>&, function<bool(const llm_stream_chunk&)>, const llm_options&)` | 流式对话补全 |
| `embedding` | `vector<vector<float>> embedding(const string& model, const vector<string>& input)` | 文本向量嵌入 |
| `name` | `string name() const = 0` | 后端名称（"openai"/"anthropic"/...） |
| `is_available` | `bool is_available() const = 0` | 服务是否可达 |

> **注意**: 基类提供 `chat`/`chat_stream`/`embedding` 的默认实现（空操作或返回空值）。子类只须重写需要支持的方法。

### 缓存集成

```cpp
// 设置缓存实例
void set_cache(std::shared_ptr<llm_cache> cache);

// 获取缓存实例
std::shared_ptr<llm_cache> get_cache() const;
```

子类在实现 `chat` / `embedding` 时使用以下保护方法：

| 方法 | 签名 | 说明 |
|------|------|------|
| `make_cache_key` | `string make_cache_key(model, messages, options) const` | 生成 SHA-256 哈希键 |
| `try_cache` | `optional<llm_response> try_cache(const string& key) const` | 查询缓存（命中返回响应） |
| `store_cache` | `void store_cache(key, response, optional<seconds> ttl)` | 存入缓存 |

典型用法：

```cpp
llm_response my_client::chat(const vector<llm_message>& messages, const llm_options& options) {
    // 1. 尝试缓存
    auto key = make_cache_key(m_model, messages, options);
    if (auto cached = try_cache(key)) return *cached;

    // 2. 发送实际请求...

    // 3. 存入缓存
    store_cache(key, response);
    return response;
}
```

### 统一扩展调用 (extended_call)

```cpp
virtual nlohmann::json extended_call(
    std::string_view method,
    const nlohmann::json& params);
```

| 支持的方法 | 后端 | 参数 | 返回 |
|------------|------|------|------|
| `"tts"` | MiMo | `{text, model, voice?, audio_config?}` | `{audio: base64_string}` |
| `"chat_thinking"` | MiMo | `{messages, options, mimo_options?}` | `{content, reasoning_content}` |
| `"list_models"` | Ollama / LM Studio | `{}` | `{models: [...]}` |
| `"pull_model"` | Ollama | `{model, stream?}` | 流式回调 |
| `"load_model"` | LM Studio | `{model, gpu_layers?}` | `{status}` |
| `"unload_model"` | LM Studio | `{model}` | `{status}` |
| `"get_load_status"` | LM Studio | `{}` | `{model, status, ...}` |
| `"set_gpu_layers"` | LM Studio | `{layers}` | `{status}` |

> **设计原则**: 通过 `extended_call` 实现无 downcast 的扩展接口。调用方无需知道具体后端类型，基类指针即可调用后端特有功能。

---

## `llm_config` — 统一配置结构

```cpp
struct llm_config {
    std::string backend_type = "openai";   // 后端名称
    std::string api_key;                    // API 密钥
    std::string base_url;                   // 基础 URL
    int timeout = 60;                       // 超时秒数
    std::string default_model;              // 默认模型名
    std::string org_id;                     // 组织 ID (OpenAI)
    std::string api_version;                // API 版本 (Anthropic)
    std::string host = "localhost";         // 主机 (Ollama)
    int port = 11434;                       // 端口 (Ollama)
    std::unordered_map<std::string, std::::string> extra; // 扩展字段
};
```

### 配置加载流程

```
llm_config::load("openai")
  │
  ├── 1. 读取 res/llm_config.json
  │     → root["backends"]["openai"] → from_json()
  │
  ├── 2. 环境变量覆盖
  │     → LLM_OPENAI_API_KEY → api_key
  │     → LLM_OPENAI_BASE_URL → base_url
  │
  └── 3. 返回 llm_config
```

### 环境变量对照表

| 通用 | OpenAI | Anthropic | Ollama | MiMo | LM Studio |
|------|--------|-----------|--------|------|-----------|
| `LLM_DEFAULT_BACKEND` | `LLM_OPENAI_API_KEY` | `LLM_ANTHROPIC_API_KEY` | `LLM_OLLAMA_HOST` | `LLM_MIMO_API_KEY` | `LLM_LMSTUDIO_BASE_URL` |
| `LLM_DEFAULT_MODEL` | `LLM_OPENAI_BASE_URL` | `LLM_ANTHROPIC_BASE_URL` | `LLM_OLLAMA_PORT` | `LLM_MIMO_BASE_URL` | |
| `LLM_API_KEY` | `LLM_OPENAI_ORG_ID` | `LLM_ANTHROPIC_API_VERSION` | | `LLM_MIMO_DEFAULT_MODEL` | |

### 序列化

```cpp
json to_json() const;                              // → JSON 对象
static llm_config from_json(const json& j, ...);   // ← JSON 对象
static llm_config load(const string& backend = ""); // 完整加载流程
```

---

## `llm_config_manager` — 配置管理器单例

```cpp
class llm_config_manager {
public:
    static llm_config_manager& get_instance();

    bool load();                                  // 加载默认路径
    bool load(const string& config_path);         // 加载指定路径
    llm_config get_config(const string& backend = "") const;
    string get_default_backend() const;
    string get_default_model() const;
    vector<string> list_backends() const;
    bool has_backend(const string& backend) const;
};
```

### 使用示例

```cpp
// 初始化（程序启动时）
auto& mgr = llm_config_manager::get_instance();
mgr.load();

// 获取默认后端配置
auto default_config = mgr.get_config();
auto client = create_llm_client(default_config);

// 获取指定后端配置
auto mimo_config = mgr.get_config("mimo");
auto mimo_client = create_llm_client(mimo_config);

// 列出所有可用后端
for (const auto& name : mgr.list_backends()) {
    std::cout << name << std::endl;
}
```

---

## `llm_factory_registry` — 注册式工厂

```cpp
class llm_factory_registry {
public:
    static llm_factory_registry& instance();

    void register_backend(const string& name, backend_factory_fn factory);
    shared_ptr<llm_client> create(const string& name, const llm_config& config);
    bool has_backend(const string& name) const;
    vector<string> list_backends() const;
};
```

### 注册过程（在 `factory.cpp` 中静态初始化）

```
factory.cpp 静态初始化
  │
  ├── registry.register_backend("openai",    fn → make_shared<openai_client>)
  ├── registry.register_backend("anthropic", fn → make_shared<anthropic_client>)
  ├── registry.register_backend("ollama",    fn → make_shared<ollama_client>)
  ├── registry.register_backend("mimo",      fn → make_shared<mimo_client>)
  └── registry.register_backend("lmstudio",  fn → make_shared<lmstudio_client>)
```

---

## 工厂便捷函数

| 函数 | 说明 |
|------|------|
| `create_llm_client(config)` | 从完整配置创建 |
| `create_llm_client(backend, config)` | 指定后端名 + 配置创建 |
| `create_llm_client_from_config()` | 从配置文件创建默认后端 |
| `create_llm_client_from_config("openai")` | 从配置文件创建指定后端 |
| `create_llm_client_from_config("openai", "gpt-4o")` | 指定后端和模型 |

### 推荐使用方式

```cpp
// 方式 1: 配置文件驱动（推荐）
auto client = create_llm_client_from_config("openai");

// 方式 2: 代码配置
llm_config config;
config.backend_type = "mimo";
config.api_key = "your-key";
config.base_url = "https://api.xiaomimimo.com";
config.default_model = "mimo-v2.5-pro";
auto client = create_llm_client(config);

// 方式 3: 配置管理器
auto& mgr = llm_config_manager::get_instance();
mgr.load();
auto client = create_llm_client(mgr.get_config("anthropic"));
```
