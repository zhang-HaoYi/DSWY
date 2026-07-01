---
feature: webui-backend-rewrite
status: delivered
specs:
  - docs/compose/specs/2026-07-01-webui-backend-rewrite-design.md
plans:
  - docs/compose/plans/2026-07-01-webui-backend-rewrite.md
---

# WebUI 后端重写 — 最终报告

## What Was Built

完全重写了 RHI WebUI 后端模块，实现了分层架构设计。新模块支持 WebGL 2.0 命令翻译、资源生命周期管理、高效的二进制消息协议，以及可扩展的 HTTP/WebSocket 服务器框架。

核心功能包括：
- **类型安全的 Handle 系统**：使用模板标签区分不同资源类型，防止类型混淆
- **线程安全的资源管理器**：支持资源注册、注销和查询，基于 shared_mutex 实现并发访问
- **高效的命令桥接层**：将 C++ RHI 命令翻译为 WebGL JSON 命令，支持完整的 WebGL 2.0 API
- **批量命令队列**：支持帧批量提交，优化网络传输效率
- **HTTP/WebSocket 服务器**：基于项目自实现网络模块，支持静态文件和自定义请求处理

## Architecture

```
rhi::webui
├── core/                      # 核心层
│   ├── webui_types.h          # Handle 类型和枚举定义
│   ├── resource_manager.h     # 资源生命周期管理
│   ├── webui_device.h         # 设备实现
│   └── webui_context.h        # 顶层上下文
├── protocol/                  # 协议层
│   ├── message.h              # 消息格式定义
│   ├── http_server.h          # HTTP 服务器
│   └── websocket_server.h     # WebSocket 服务器
├── bridge/                    # 桥接层
│   ├── command_bridge.h       # 命令翻译器
│   └── command_queue.h        # 命令队列
└── resources/                 # 资源层
    ├── webui_buffer.h         # 缓冲区资源
    └── webui_texture.h        # 纹理资源
```

### Design Decisions

1. **Header-only 实现**：所有核心组件采用 header-only 设计，简化集成，避免链接问题
2. **Handle 机制**：使用类型安全的 handle 替代裸指针，防止资源误用
3. **二进制消息协议**：定义了 `RHIW` 魔数的二进制帧格式，支持高效的数据传输
4. **nlohmann/json 可选依赖**：通过 CMake 条件编译，nlohmann_json 为可选依赖

## Usage

### 基本用法

```cpp
#include "rhi/webui/core/webui_context.h"

// 创建并初始化上下文
rhi::webui::webui_context ctx;
ctx.initialize();

// 获取设备创建资源
auto* device = ctx.get_device();
auto buf = device->create_buffer(1024, "ARRAY_BUFFER", "STATIC_DRAW");
auto tex = device->create_texture(256, 256, "RGBA");

// 启动服务器
ctx.start_servers(8080, 8081);

// 清理
ctx.shutdown();
```

### 命令翻译

```cpp
#include "rhi/webui/bridge/command_bridge.h"

rhi::webui::command_bridge bridge;

// 翻译缓冲区创建命令
auto cmd = bridge.translate_buffer_create(1, 1024, "ARRAY_BUFFER", "STATIC_DRAW");
// cmd["command"] == "createBuffer"
// cmd["id"] == 1
// cmd["size"] == 1024

// 翻译绘制命令
auto draw_cmd = bridge.translate_draw_arrays("TRIANGLES", 0, 3);
```

### 批量命令

```cpp
#include "rhi/webui/bridge/command_queue.h"

rhi::webui::command_queue queue;
rhi::webui::command_bridge bridge;

// 推送多个命令
for (int i = 0; i < 10; i++) {
    auto cmd = bridge.translate_draw_arrays("TRIANGLES", i * 3, 3);
    queue.push(std::move(cmd), i);
}

// 批量刷新
auto cmds = queue.flush();
// cmds 包含 10 个命令
```

## Verification

### 单元测试

所有核心组件都有对应的单元测试：

| 测试文件 | 覆盖组件 | 测试用例 |
|---------|---------|---------|
| `test_webui_types.cpp` | Handle 类型 | 创建、比较、验证 |
| `test_resource_manager.cpp` | 资源管理器 | 注册、注销、查询、清空 |
| `test_message.cpp` | 消息协议 | 头部验证、序列化、反序列化 |
| `test_http_server.cpp` | HTTP 服务器 | 创建、生命周期、请求处理 |
| `test_websocket_server.cpp` | WebSocket 服务器 | 创建、生命周期、回调 |
| `test_command_bridge.cpp` | 命令桥接层 | 所有 WebGL 命令翻译 |
| `test_command_queue.cpp` | 命令队列 | 推送、刷新、清空、混合 |
| `test_webui_buffer.cpp` | 缓冲区资源 | 创建、上传、映射、偏移 |
| `test_webui_texture.cpp` | 纹理资源 | 创建、上传、边界检查 |
| `test_webui_device.cpp` | 设备集成 | 资源创建、销毁、查询 |

### 集成测试

`tests/webui/test_integration.cpp` 包含完整的集成测试：
- 完整初始化流程
- 命令翻译正确性
- 批量命令处理
- HTTP/WebSocket 服务器基础功能

所有测试通过。

## Journey Log

- [lesson] Handle 类型安全设计：不同类型的 handle 不能直接比较，这是预期行为，确保类型安全
- [lesson] Header-only 实现：对于测试驱动的开发，header-only 更方便，但需要 inline 关键字
- [pivot] nlohmann/json 可选化：项目中已有 nlohmann/json，但作为可选依赖处理，避免强制依赖

## Source Materials

| File | Role | Notes |
|------|------|-------|
| `docs/compose/specs/2026-07-01-webui-backend-rewrite-design.md` | 设计规格 | 初始设计 |
| `docs/compose/plans/2026-07-01-webui-backend-rewrite.md` | 实现计划 | 12 个任务 |
