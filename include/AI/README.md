# AI 模块

AI 模块提供完整的人工智能基础设施，包括大语言模型（LLM）客户端接口、神经网络计算框架和文本转语音（TTS）接口。

## 模块概述

本模块整合了以下核心能力：

- **LLM 客户端**：统一的 API 接口，支持 OpenAI、Anthropic、Ollama、MiMo 等多种 AI 服务提供商
- **神经网络**：完整的深度学习基础设施，支持 GPU 加速、强化学习、YOLOv8 兼容层
- **TTS 接口**：文本转语音统一接口，支持多提供商

## 目录结构

```
AI/
├── client/              # LLM 客户端模块
│   ├── client.h         # 统一入口
│   ├── client_base.h    # 客户端抽象基类
│   ├── factory.h        # 工厂类、配置管理器
│   ├── types.h          # 核心类型定义
│   ├── openai_backend.h    # OpenAI 后端
│   ├── anthropic_backend.h # Anthropic 后端
│   ├── ollama_backend.h    # Ollama 后端
│   └── mimo_backend.h      # MiMo 后端（小米 AI）
├── network/             # 神经网络模块
│   ├── core/            # 核心组件（激活函数、损失函数、优化器、张量）
│   ├── gpu/             # GPU 加速
│   ├── layers/          # 网络层（全连接、卷积、归一化）
│   ├── models/          # 网络模型（ANN）
│   ├── api/             # 统一API接口（仿PyTorch/Keras）
│   ├── Compatible/      # 兼容层（YOLOv8、GGUF）
│   └── rl/              # 强化学习（Q-Learning）
└── tts/                 # 文本转语音模块
    └── tts_interface.h  # TTS 统一接口
```

## 子模块说明

| 子模块 | 功能 | 主要特性 |
|--------|------|----------|
| [client 模块](./client/README.md) | LLM 客户端接口 | OpenAI/Anthropic/Ollama/MiMo 支持、流式输出、工具调用、多模态、TTS、深度思考 |
| [network 模块](./network/README.md) | 神经网络计算 | 网络层、优化器、GPU 加速、强化学习、YOLOv8 兼容层、统一 API |
| tts 模块 | 文本转语音接口 | 多提供商支持、同步/异步合成、语音管理 |

## 快速开始

### 使用 LLM 客户端

```cpp
#include <AI/client/client.h>

using namespace AI::llm;

// 从配置文件创建客户端（推荐）
auto client = create_llm_client_from_config("openai");

// 或手动配置
llm_config config;
config.type = llm_backend_type::_OPENAI;
config.api_key = "your-api-key";

auto client = create_llm_client(config);

// 发送对话请求
std::vector<llm_message> messages;
messages.push_back(llm_message::user("你好！"));

llm_options options;
options.model = "gpt-4o";

auto response = client->chat(messages, options);
std::cout << response.content << std::endl;
```

### 使用神经网络模块

```cpp
#include <AI/network/network.h>

using namespace AI::network;

// 创建 MLP 网络
models::ann_network net;
net.add_layer(784, 256, core::_RELU);
net.add_layer(256, 128, core::_RELU);
net.add_layer(128, 10, core::_SIGMOID);
net.set_optimizer(models::ann_network::_ADAM);
net.init_weights();

// 前向传播
std::vector<float> input(784);
auto output = net.forward(input, 1);
```

### 使用统一 API（PyTorch/Keras 风格）

```cpp
#include <AI/network/api/api.h>

using namespace AI::network;

// 链式 API 创建网络
auto model = api::network::mlp({784, 256, 128, 10})
    .activate(core::_RELU)
    .optimizer(core::optimizer_type::_ADAM, 0.001f)
    .build();

// 训练
auto result = model.fit(train_data, labels, 100, 32);

// 推理
auto output = model.predict(input_data);
```

### 使用 MiMo 客户端（含 TTS 和深度思考）

```cpp
#include <AI/client/client.h>

using namespace AI::llm;

// 创建 MiMo 客户端
auto client = create_llm_client_from_config("mimo");
auto mimo = std::dynamic_pointer_cast<mimo_client>(client);

// 深度思考对话
llm_options options;
options.model = "mimo-v2.5-pro";
auto response = mimo->chat_with_thinking(messages, options, mimo::thinking_type::enabled);

// TTS 语音合成
mimo::audio_config audio_cfg;
audio_cfg.format = mimo::audio_format::wav;
audio_cfg.voice = "冰糖";
auto tts_response = mimo->tts("你好，我是小米 AI 助手。", "mimo-v2.5-tts", audio_cfg);
```

## 依赖关系

### 外部依赖

| 库 | 用途 | 头文件 |
|----|------|--------|
| nlohmann/json | JSON 解析与构建 | `<nlohmann/json.hpp>` |
| cpp-httplib | HTTP 客户端 | `<httplib.h>` |
| OpenSSL | HTTPS 支持（可选） | `<openssl/ssl.h>` |

### 模块依赖图

```
┌─────────────────────────────────────────────────────────────┐
│                         AI 模块                              │
├─────────────────────────┬───────────────────────────────────┤
│       client/           │            network/               │
│     (LLM 客户端)         │          (神经网络)                │
├─────────────────────────┼───────────────────────────────────┤
│  OpenAI / Anthropic     │  - nlohmann/json                  │
│  / Ollama / MiMo 后端    │  - RHI (GPU 加速)                 │
│  - nlohmann/json        │  - message/print                  │
│  - cpp-httplib          │                                   │
│  - OpenSSL (HTTPS)      │                                   │
└─────────────────────────┴───────────────────────────────────┘
```

### 内部依赖

- **client 模块**：独立模块，无内部依赖，包含 OpenAI、Anthropic、Ollama、MiMo 四个后端
- **network 模块**：依赖 `message/print.hpp`（日志输出）和 `rhi/rhi.h`（GPU 加速，可选）
- **tts 模块**：独立接口模块，具体实现由各 LLM 后端提供（如 MiMo）

## 命名空间

```cpp
AI::llm              // LLM 客户端（含 OpenAI/Anthropic/Ollama/MiMo 后端）
AI::llm::openai      // OpenAI 后端特有类型
AI::llm::anthropic   // Anthropic 后端特有类型
AI::llm::ollama      // Ollama 后端特有类型
AI::llm::mimo        // MiMo 后端特有类型（TTS、深度思考等）
AI::network          // 神经网络主命名空间
AI::network::core    // 核心组件（激活函数、损失函数、优化器、张量）
AI::network::gpu     // GPU 加速
AI::network::layers  // 网络层
AI::network::models  // 网络模型
AI::network::rl      // 强化学习
AI::network::api     // 统一API接口（仿PyTorch/Keras）
AI::network::compatible      // 兼容层基础
AI::network::compatible::yolov8  // YOLOv8兼容层
AI::network::compatible::gguf    // GGUF模型兼容层
ai                   // TTS 接口（独立命名空间）
```

## 核心类/函数

### LLM 客户端

| 类/函数 | 说明 |
|---------|------|
| `llm_client` | 客户端抽象基类 |
| `openai_client` | OpenAI 后端客户端 |
| `anthropic_client` | Anthropic 后端客户端 |
| `ollama_client` | Ollama 后端客户端 |
| `mimo_client` | MiMo 后端客户端 |
| `create_llm_client()` | 工厂函数，创建客户端 |
| `create_llm_client_from_config()` | 从配置文件创建客户端 |
| `llm_config_manager` | 配置管理器 |

### 神经网络

| 类/函数 | 说明 |
|---------|------|
| `ann_network` | 人工神经网络（MLP） |
| `dense_layer` | 全连接层 |
| `conv2d_layer` | 卷积层 |
| `tensor_data` | 张量数据容器 |
| `adam_optimizer` | Adam 优化器 |
| `q_learning_agent` | Q-Learning 智能体 |
| `network` | 统一网络类（API） |

## 注意事项

1. **API Key 安全**：请勿将 API Key 硬编码到代码中，建议使用环境变量或配置文件
2. **GPU 支持**：network 模块的 GPU 加速依赖 RHI 模块，不可用时自动回退到 CPU
3. **线程安全**：所有客户端实例是线程安全的（每个请求创建独立 HTTP 连接）
4. **Ollama 限制**：Ollama 不支持 Embedding API 和 Function Calling
5. **Anthropic 限制**：Anthropic 不支持 Embedding API
6. **MiMo 特有功能**：TTS、深度思考、联网搜索功能仅 MiMo 后端支持
7. **配置文件**：使用 `res/llm_config.json` 管理多后端配置，环境变量优先级更高
