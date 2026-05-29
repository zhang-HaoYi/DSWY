# AI 模块

AI 模块提供完整的人工智能基础设施，包括大语言模型（LLM）客户端接口和神经网络计算框架。

## 模块概述

本模块整合了以下核心能力：

- **LLM 客户端**：统一的 API 接口，支持 OpenAI、Anthropic、Ollama 等多种 AI 服务提供商
- **神经网络**：完整的深度学习基础设施，支持 GPU 加速

## 目录结构

```
AI/
├── client/              # LLM 客户端模块
│   ├── client.h         # 统一入口
│   ├── factory.h        # 工厂类
│   ├── types.h          # 类型定义
│   ├── openai_backend.h
│   ├── anthropic_backend.h
│   └── ollama_backend.h
├── network/             # 神经网络模块
│   ├── core/            # 核心组件（激活函数、损失函数、优化器）
│   ├── gpu/             # GPU 加速
│   ├── layers/          # 网络层
│   ├── models/          # 网络模型
│   ├── api/             # 统一API接口（仿PyTorch/Keras）
│   ├── Compatible/      # 兼容层（YOLOv8等）
│   └── rl/              # 强化学习
└── OllamaCpp.hpp        # Ollama 独立客户端（保留向后兼容）
```

## 子模块说明

| 子模块 | 功能 | 主要特性 |
|--------|------|----------|
| [client 模块](./client/README.md) | LLM 客户端接口 | OpenAI/Anthropic/Ollama 支持、流式输出、工具调用、多模态 |
| [network 模块](./network/README.md) | 神经网络计算 | 网络层、优化器、GPU 加速、强化学习 |
| OllamaCpp.hpp | Ollama 独立客户端（保留） | 本地模型部署、流式生成、模型管理 |

## 快速开始

### 使用 LLM 客户端

```cpp
#include <AI/client/client.h>

using namespace AI::llm;

// 创建 OpenAI 客户端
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

### 使用 Ollama 客户端

```cpp
#include <AI/client/client.h>

using namespace AI::llm;

// 创建 Ollama 客户端
llm_config config;
config.type = llm_backend_type::_OLLAMA;
config.host = "localhost";
config.port = 11434;

auto client = create_llm_client(config);

// 发送对话请求
std::vector<llm_message> messages;
messages.push_back(llm_message::user("你好，请介绍一下自己"));

llm_options options;
options.model = "llama3";
options.temperature = 0.7;

auto response = client->chat(messages, options);
std::cout << response.content << std::endl;

// 使用 Ollama 特有方法
auto ollama = std::dynamic_pointer_cast<ollama_client>(client);
auto models = ollama->list();  // 列出可用模型
```

### 流式输出示例

```cpp
// LLM 客户端流式输出（OpenAI/Anthropic/Ollama 通用）
client->chat_stream(messages, [](const llm_stream_chunk& chunk) {
    if (chunk.done) {
        std::cout << "\n[完成]" << std::endl;
        return false;
    }
    std::cout << chunk.delta_content << std::flush;
    return true;
}, options);

// Ollama 原始 generate 流式（保留）
auto ollama = std::dynamic_pointer_cast<ollama_client>(client);
ollama->generate_stream("llama3", "讲一个故事", [](const llm_stream_chunk& chunk) {
    std::cout << chunk.delta_content << std::flush;
    return !chunk.done;
}, options);
```

## 依赖关系

### 外部依赖

| 库 | 用途 | 头文件 |
|----|------|--------|
| nlohmann/json | JSON 解析与构建 | `<nlohmann/json.hpp>` |
| cpp-httplib | HTTP 客户端 | `<httplib.h>` |

### 模块依赖图

```
┌─────────────────────────────────────────────────────────────┐
│                         AI 模块                              │
├─────────────────────────┬───────────────────────────────────┤
│       client/           │            network/               │
│     (LLM 客户端)         │          (神经网络)                │
├─────────────────────────┼───────────────────────────────────┤
│  OpenAI / Anthropic     │  - nlohmann/json                  │
│  / Ollama 后端           │  - RHI (GPU 加速)                 │
│  - nlohmann/json        │  - message/print                  │
│  - cpp-httplib          │                                   │
└─────────────────────────┴───────────────────────────────────┘
```

### 内部依赖

- **client 模块**：独立模块，无内部依赖，包含 OpenAI、Anthropic、Ollama 三个后端
- **network 模块**：依赖 `message/print.hpp`（日志输出）和 `rhi/rhi.h`（GPU 加速，可选）
- **OllamaCpp.hpp**：保留的独立 Ollama 客户端，无内部依赖（建议迁移到 client 模块）

## 命名空间

```cpp
AI::llm              // LLM 客户端（含 OpenAI/Anthropic/Ollama 后端）
AI::llm::openai      // OpenAI 后端特有类型
AI::llm::anthropic   // Anthropic 后端特有类型
AI::llm::ollama      // Ollama 后端特有类型
AI::ollama           // 独立 Ollama 客户端（保留向后兼容）
AI::network          // 神经网络主命名空间
AI::network::core    // 核心组件（激活函数、损失函数、优化器）
AI::network::gpu     // GPU 加速
AI::network::layers  // 网络层
AI::network::models  // 网络模型
AI::network::rl      // 强化学习
AI::network::api     // 统一API接口（仿PyTorch/Keras）
AI::network::compatible      // 兼容层基础
AI::network::compatible::yolov8  // YOLOv8兼容层
```

## 注意事项

1. **API Key 安全**：请勿将 API Key 硬编码到代码中，建议使用环境变量或配置文件
2. **GPU 支持**：network 模块的 GPU 加速依赖 RHI 模块，不可用时自动回退到 CPU
3. **线程安全**：所有客户端实例是线程安全的（每个请求创建独立 HTTP 连接）
4. **Ollama 限制**：Ollama 不支持 Embedding API 和 Function Calling
5. **Ollama 迁移**：建议从 `AI::ollama` 迁移到 `AI::llm::ollama_client` 以获得统一接口
