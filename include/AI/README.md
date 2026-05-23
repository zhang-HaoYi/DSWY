# AI 模块

AI 模块提供完整的人工智能基础设施，包括大语言模型（LLM）客户端接口和神经网络计算框架。

## 模块概述

本模块整合了以下核心能力：

- **LLM 客户端**：统一的 API 接口，支持 OpenAI、Anthropic 等多种 AI 服务提供商
- **神经网络**：完整的深度学习基础设施，支持 GPU 加速
- **本地推理**：Ollama C++ 客户端，支持本地大模型部署

## 目录结构

```
AI/
├── client/              # LLM 客户端模块
│   ├── client.h         # 统一入口
│   ├── factory.h        # 工厂类
│   ├── types.h          # 类型定义
│   ├── openai_backend.h
│   └── anthropic_backend.h
├── network/             # 神经网络模块
│   ├── core/            # 核心组件（激活函数、损失函数、优化器）
│   ├── gpu/             # GPU 加速
│   ├── layers/          # 网络层
│   ├── models/          # 网络模型
│   └── rl/              # 强化学习
└── OllamaCpp.hpp        # Ollama C++ 客户端
```

## 子模块说明

| 子模块 | 功能 | 主要特性 |
|--------|------|----------|
| [client 模块](./client/README.md) | LLM 客户端接口 | OpenAI/Anthropic 支持、流式输出、工具调用、多模态 |
| [network 模块](./network/README.md) | 神经网络计算 | 网络层、优化器、GPU 加速、强化学习 |
| OllamaCpp.hpp | Ollama 本地客户端 | 本地模型部署、流式生成、模型管理 |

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
#include <AI/OllamaCpp.hpp>

using namespace AI::ollama;

// 创建客户端
Client client("localhost", 11434);

// 检查服务可用性
if (client.is_available()) {
    // 列出可用模型
    auto models = client.list();
    
    // 生成文本
    GenerateOptions options;
    options.temperature = 0.7;
    
    auto response = client.generate("llama3", "你好，请介绍一下自己", options);
    std::cout << response.response << std::endl;
}
```

### 流式输出示例

```cpp
// LLM 客户端流式输出
client->chat_stream(messages, [](const llm_stream_chunk& chunk) {
    if (chunk.done) {
        std::cout << "\n[完成]" << std::endl;
        return false;
    }
    std::cout << chunk.delta_content << std::flush;
    return true;
}, options);

// Ollama 流式生成
client.generate_stream("llama3", "讲一个故事", [](const GenerateResponse& resp) {
    std::cout << resp.response << std::flush;
    return !resp.done;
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
├─────────────────┬───────────────────┬───────────────────────┤
│    client/      │     network/      │    OllamaCpp.hpp      │
│  (LLM 客户端)   │   (神经网络)       │   (本地推理)          │
├─────────────────┼───────────────────┼───────────────────────┤
│ - nlohmann/json │ - nlohmann/json   │ - nlohmann/json       │
│ - cpp-httplib   │ - RHI (GPU 加速)  │ - cpp-httplib         │
│                 │ - message/print   │                       │
└─────────────────┴───────────────────┴───────────────────────┘
```

### 内部依赖

- **client 模块**：独立模块，无内部依赖
- **network 模块**：依赖 `message/print.hpp`（日志输出）和 `rhi/rhi.h`（GPU 加速，可选）
- **OllamaCpp.hpp**：独立模块，无内部依赖

## 命名空间

```cpp
AI::llm              // LLM 客户端
AI::ollama           // Ollama 客户端
AI::network          // 神经网络主命名空间
AI::network::core    // 核心组件（激活函数、损失函数、优化器）
AI::network::gpu     // GPU 加速
AI::network::layers  // 网络层
AI::network::models  // 网络模型
AI::network::rl      // 强化学习
```

## 注意事项

1. **API Key 安全**：请勿将 API Key 硬编码到代码中，建议使用环境变量或配置文件
2. **GPU 支持**：network 模块的 GPU 加速依赖 RHI 模块，不可用时自动回退到 CPU
3. **线程安全**：`AI::ollama::Client` 是线程安全的，但网络层实例不应跨线程共享
4. **Anthropic 限制**：Anthropic 不支持 Embedding API
