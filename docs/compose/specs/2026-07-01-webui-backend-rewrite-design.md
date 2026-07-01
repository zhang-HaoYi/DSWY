# WebUI 后端重写设计规格

> [!NOTE]
> This document may not reflect the current implementation.
> See the final report for up-to-date state:
> [Final Report](../reports/webui-backend-rewrite.md)

## [S1] 问题定义

### 现状分析

当前 `rhi::webui` 模块存在以下问题：

1. **功能不完善**
   - WebGL 命令覆盖不全，缺少 WebGL 2.0 核心特性（如 UBO、SSBO、Transform Feedback）
   - 错误处理缺失，WebGL 错误无法反馈到 C++ 层
   - 不支持批量命令，每次调用都发送单独的 JSON 消息

2. **架构缺陷**
   - 资源管理混乱：`webui_buffer` 等资源持有 `WebRHIBridge*` 裸指针，生命周期无法保证
   - 线程安全问题：`WebRHIBridge::resources_` 使用 mutex 但资源注册/注销逻辑不完善
   - 缺少命令队列：无法实现帧同步和延迟渲染

3. **协议效率低**
   - 所有命令使用 JSON 文本格式，序列化/反序列化开销大
   - WebSocket 帧处理实现简单，缺少压缩支持
   - HTTP 服务器不支持 keep-alive 和 chunked transfer

### 重写目标

- 完整支持 WebGL 2.0 API（后续扩展 WebGL 1.0 和 WebGPU）
- 正确的资源生命周期管理（基于引用计数或 handle 机制）
- 高效的命令传输协议（二进制协议 + JSON 控制消息）
- 稳定的多客户端并发支持

## [S2] 目标架构

```
rhi::webui
├── core/
│   ├── webui_context.h      # 顶层上下文，管理设备和服务器
│   ├── webui_device.h       # 设备实现，创建所有资源
│   └── webui_types.h        # 公共类型定义
├── protocol/
│   ├── websocket_server.h   # WebSocket 协议实现
│   ├── http_server.h        # HTTP 服务实现
│   ├── message.h            # 消息定义和序列化
│   └── binary_protocol.h    # 二进制协议支持
├── bridge/
│   ├── command_bridge.h     # 命令桥接层，C++ → WebGL
│   ├── command_queue.h      # 命令队列，支持帧批量
│   └── webgl_translator.h   # WebGL 命令翻译器
├── resources/
│   ├── resource_manager.h   # 资源生命周期管理
│   ├── webui_buffer.h       # 缓冲区资源
│   ├── webui_texture.h      # 纹理资源
│   ├── webui_shader.h       # 着色器资源
│   ├── webui_pipeline.h     # 管线资源
│   └── webui_render.h       # 渲染相关资源
└── frontend/
    ├── webgl_renderer.js    # WebGL 渲染器
    └── protocol.js          # 协议解析器
```

## [S3] 核心模块设计

### 3.1 webui_context

```cpp
class webui_context : public context {
public:
    bool initialize() override;
    void shutdown() override;
    std::unique_ptr<device> get_device() override;
    
    // 服务器管理
    bool start_servers(uint16_t http_port, uint16_t ws_port);
    void stop_servers();
    
    // 客户端管理
    size_t get_client_count() const;
    void broadcast(const json& command);
    void send_to(int client_id, const json& command);
    
private:
    std::unique_ptr<webui_device> device_;
    std::unique_ptr<http_server> http_server_;
    std::unique_ptr<websocket_server> ws_server_;
    std::unique_ptr<command_bridge> bridge_;
};
```

### 3.2 webui_device

```cpp
class webui_device : public device {
public:
    // 资源创建（返回 handle 而非裸指针）
    buffer_handle create_buffer(size_t size, buffer_type type, buffer_usage usage);
    texture_handle create_texture(texture_type type, texture_format format, extents3d extents);
    shader_handle create_shader(shader_stage stage, const std::string& source);
    pipeline_handle create_graphics_pipeline(const pipeline_state& state);
    
    // 命令录制
    command_buffer_handle create_command_buffer();
    void submit(command_buffer_handle cmd);
    
    // 资源查询
    device_info get_device_info() const override;
    bool supports_texture_format(texture_format format) const override;
    
private:
    resource_manager resources_;
    command_bridge* bridge_;
};
```

### 3.3 command_bridge

```cpp
class command_bridge {
public:
    // 命令发送
    void send_command(const command& cmd);
    void send_batch(const std::vector<command>& commands);
    
    // 响应处理
    using response_callback = std::function<void(uint64_t req_id, const response& resp)>;
    void set_response_callback(response_callback cb);
    
    // WebGL 命令翻译
    json translate_buffer_create(uint32_t id, size_t size, const std::string& target);
    json translate_texture_upload(uint32_t id, const void* data, size_t size);
    json translate_draw(uint32_t mode, uint32_t first, uint32_t count);
    // ... 更多命令
    
private:
    websocket_server* ws_server_;
    resource_manager* resources_;
    std::atomic<uint64_t> next_request_id_;
};
```

### 3.4 resource_manager

```cpp
class resource_manager {
public:
    // 资源注册
    uint32_t register_resource(resource_type type, const json& properties);
    void unregister_resource(uint32_t id);
    
    // 资源查询
    resource_info get_resource(uint32_t id) const;
    bool is_resource_valid(uint32_t id) const;
    
    // 批量清理
    void clear();
    size_t get_resource_count() const;
    
private:
    mutable std::shared_mutex mutex_;
    std::unordered_map<uint32_t, resource_info> resources_;
    std::atomic<uint32_t> next_id_{1};
};
```

## [S4] 通信协议设计

### 4.1 消息格式

**JSON 控制消息**（用于初始化、资源创建等）：
```json
{
  "type": "command",
  "id": 12345,
  "command": "createBuffer",
  "params": {
    "target": "ARRAY_BUFFER",
    "size": 1024,
    "usage": "STATIC_DRAW"
  }
}
```

**二进制数据消息**（用于纹理上传、缓冲区数据等）：
```
[4 bytes: message_type][4 bytes: resource_id][4 bytes: data_size][N bytes: data]
```

### 4.2 响应格式

```json
{
  "type": "response",
  "id": 12345,
  "success": true,
  "data": {}
}
```

错误响应：
```json
{
  "type": "response",
  "id": 12345,
  "success": false,
  "error": {
    "code": "INVALID_OPERATION",
    "message": "Buffer already bound"
  }
}
```

## [S5] WebGL 2.0 支持范围

### 核心 API 支持

| 类别 | API | 优先级 |
|------|-----|--------|
| 缓冲区 | createBuffer, deleteBuffer, bindBuffer, bufferData, bufferSubData | P0 |
| 纹理 | createTexture, deleteTexture, bindTexture, texImage2D, texSubImage2D | P0 |
| 着色器 | createShader, shaderSource, compileShader, createProgram, linkProgram | P0 |
| 管线 | useProgram, getUniformLocation, uniform* | P0 |
| 绘制 | drawArrays, drawElements, drawArraysInstanced, drawElementsInstanced | P0 |
| 状态 | enable, disable, viewport, clearColor, clear | P0 |
| 帧缓冲 | createFramebuffer, bindFramebuffer, framebufferTexture2D | P1 |
| 渲染缓冲 | createRenderbuffer, bindRenderbuffer, renderbufferStorage | P1 |
| UBO | getUniformBlockIndex, uniformBlockBinding | P1 |
| 顶点数组 | createVertexArray, bindVertexArray | P1 |
| 采样器 | createSampler, samplerParameter* | P2 |
| Transform Feedback | beginTransformFeedback, endTransformFeedback | P2 |

## [S6] 测试策略

### 单元测试

1. **协议层测试**
   - WebSocket 握手测试
   - HTTP 请求解析测试
   - 消息序列化/反序列化测试

2. **资源管理测试**
   - 资源创建/销毁测试
   - 资源 ID 分配测试
   - 并发访问测试

3. **命令桥接测试**
   - 命令翻译正确性测试
   - 批量命令测试
   - 错误响应测试

### 集成测试

1. **端到端测试**
   - 启动服务器 → 客户端连接 → 发送命令 → 验证响应
   - 多客户端并发测试
   - 长时间运行稳定性测试

### 性能测试

1. **延迟测试**
   - 单命令往返延迟
   - 批量命令吞吐量

2. **资源测试**
   - 大量资源创建/销毁性能
   - 内存使用监控

## [S7] 实现阶段

### 阶段 1：核心通信层（2-3 天）

- 重写 `websocket_server.h`
- 重写 `http_server.h`
- 实现二进制协议支持
- 基础单元测试

### 阶段 2：资源管理（1-2 天）

- 实现 `resource_manager.h`
- 重写 `webui_buffer.h`
- 重写 `webui_texture.h`
- 资源生命周期测试

### 阶段 3：命令桥接（2-3 天）

- 实现 `command_bridge.h`
- 实现 `command_queue.h`
- 实现 WebGL 2.0 命令翻译
- 命令正确性测试

### 阶段 4：设备集成（1-2 天）

- 重写 `webui_device.h`
- 重写 `webui_context.h`
- 集成测试

### 阶段 5：前端基础（2-3 天）

- 实现 WebSocket 客户端
- 实现 WebGL 渲染器基础
- 端到端测试
