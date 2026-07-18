# WebUI - RHI Web渲染界面

## 概述

WebUI是mylib项目中RHI模块的Web渲染界面实现，提供基于浏览器的图形渲染能力。通过WebSocket实现实时通信，使用WebGL 2.0作为渲染后端，实现了一套完整的Web端渲染解决方案。

## 特性

- **跨平台支持**：基于Web技术，支持所有现代浏览器
- **实时通信**：WebSocket双向通信，低延迟命令传输
- **WebGL 2.0渲染**：完整的WebGL 2.0封装，支持现代图形特性
- **RHI集成**：与现有RHI模块无缝集成
- **响应式UI**：自适应不同屏幕尺寸
- **性能监控**：实时FPS、绘制调用、资源统计

## 架构

```
┌─────────────────────────────────────────────────┐
│                  浏览器界面                      │
│         (HTML/CSS/JavaScript)                   │
└─────────────────────────────────────────────────┘
                      ↓↑ WebSocket
┌─────────────────────────────────────────────────┐
│              WebUI服务器层                       │
│  ┌──────────────┐  ┌──────────────────────┐   │
│  │ HTTP Server  │  │  WebSocket Server     │   │
│  └──────────────┘  └──────────────────────┘   │
└─────────────────────────────────────────────────┘
                      ↓↑
┌─────────────────────────────────────────────────┐
│              RHI桥接层                           │
│  ┌──────────────────────────────────────────┐  │
│  │  Command Translator (RHI → WebGL)        │  │
│  └──────────────────────────────────────────┘  │
└─────────────────────────────────────────────────┘
                      ↓↑
┌─────────────────────────────────────────────────┐
│              RHI核心层                           │
│  (context, device, resources, pipeline)        │
└─────────────────────────────────────────────────┘
```

## 技术栈

### 后端
- **C++23**：现代C++特性
- **WebSocket**：实时双向通信
- **HTTP**：静态资源服务
- **JSON**：命令序列化

### 前端
- **HTML5**：语义化标签
- **CSS3**：现代样式和动画
- **JavaScript ES6+**：原生实现，无框架依赖
- **WebGL 2.0**：图形渲染API

## 文件结构

```
webui/
├── include/rhi/webui/          # 后端头文件
│   ├── init.h                  # 初始化接口
│   ├── websocket_server.h      # WebSocket服务器
│   ├── http_server.h           # HTTP服务器
│   ├── web_rhi_bridge.h        # RHI桥接层
│   ├── webui_context.h         # WebUI上下文
│   └── webui_resources.h       # 资源实现
├── res/webui/                  # 前端资源
│   ├── index.html              # 主页面
│   ├── css/
│   │   └── style.css           # 样式文件
│   └── js/
│       ├── webgl_renderer.js   # WebGL渲染器
│       ├── websocket_client.js # WebSocket客户端
│       └── app.js              # 主应用逻辑
└── src/webui/
    └── webui_test.h            # 测试用例
```

## 快速开始

### 1. 基本使用

```cpp
#include "rhi/webui/init.h"

int main() {
    // 配置WebUI
    rhi::webui::WebUIConfig config;
    config.http_port = 8080;
    config.websocket_port = 8081;
    config.static_directory = "res/webui";
    
    // 初始化
    if (!rhi::webui::initialize_with_config(config)) {
        std::cerr << "初始化失败" << std::endl;
        return -1;
    }
    
    // 在浏览器中访问 http://localhost:8080
    
    // 等待用户输入
    std::cin.get();
    
    // 关闭
    rhi::webui::shutdown_manager();
    return 0;
}
```

### 2. 发送渲染命令

```cpp
auto& manager = rhi::webui::get_manager();

// 初始化命令
json init_cmd = {
    {"command", "initialize"},
    {"width", 800},
    {"height", 600}
};
manager.broadcast(init_cmd);

// 清除颜色
json clear_cmd = {
    {"command", "clearColor"},
    {"r", 0.1f},
    {"g", 0.1f},
    {"b", 0.18f},
    {"a", 1.0f}
};
manager.broadcast(clear_cmd);

// 绘制三角形
json draw_cmd = {
    {"command", "drawArrays"},
    {"mode", "TRIANGLES"},
    {"first", 0},
    {"count", 3}
};
manager.broadcast(draw_cmd);
```

### 3. 处理客户端消息

```cpp
auto& manager = rhi::webui::get_manager();

manager.set_on_client_connected([](int client_id) {
    std::cout << "客户端连接: " << client_id << std::endl;
});

manager.set_on_client_disconnected([](int client_id) {
    std::cout << "客户端断开: " << client_id << std::endl;
});

manager.set_on_message([](int client_id, const std::string& message) {
    std::cout << "消息: " << message << std::endl;
});
```

## 支持的命令

### 资源创建
- `createBuffer` - 创建缓冲区
- `createTexture` - 创建纹理
- `createShader` - 创建着色器
- `createProgram` - 创建着色器程序
- `createVertexArray` - 创建顶点数组

### 资源绑定
- `bindBuffer` - 绑定缓冲区
- `bindTexture` - 绑定纹理
- `bindVertexArray` - 绑定顶点数组
- `useProgram` - 使用着色器程序

### 数据上传
- `bufferData` - 上传缓冲区数据
- `texImage2D` - 上传纹理数据

### 渲染状态
- `viewport` - 设置视口
- `clearColor` - 设置清除颜色
- `clear` - 清除缓冲区
- `enable` / `disable` - 启用/禁用功能
- `blendFunc` - 设置混合函数
- `depthFunc` - 设置深度测试函数

### 绘制命令
- `drawArrays` - 绘制数组
- `drawElements` - 绘制索引

## 测试

WebUI测试已整合到RHI测试菜单中（主菜单选项 5），包含以下测试项：

1. **基础功能测试** - 测试WebUI初始化和服务器启动
2. **WebSocket服务器测试** - 测试WebSocket实时通信
3. **HTTP服务器测试** - 测试HTTP静态资源服务
4. **RHI桥接层测试** - 测试RHI命令到WebGL命令转换
5. **渲染测试** - 测试Web端渲染（渐变三角形）
6. **集成测试** - 完整功能测试
7. **运行所有测试** - 运行所有WebUI后端测试用例

运行方式：
- 在主菜单中选择"5. 测试 RHI 渲染硬件抽象层"
- 在RHI测试菜单中选择相应的WebUI测试项

或直接调用测试函数：

```cpp
#include "webui/webui_test.h"

// 运行单个测试
webui_test::test_webui_basic();

// 运行所有测试
webui_test::run_webui_test_menu();
```

## 性能优化

### 后端优化
- 使用线程池处理客户端连接
- 命令批处理减少通信次数
- 资源缓存避免重复创建

### 前端优化
- WebGL状态缓存
- 资源池管理
- 按需更新DOM

## 浏览器兼容性

- Chrome 56+
- Firefox 51+
- Safari 11+
- Edge 79+

需要支持WebGL 2.0。

## 已知限制

1. 不支持计算着色器（WebGL 2.0限制）
2. 纹理格式支持有限
3. 实例化绘制性能有限
4. 不支持几何着色器

## 未来计划

- [ ] WebGL 2.0 Compute支持
- [ ] WebGPU后端
- [ ] 多线程渲染
- [ ] 资源预加载
- [ ] 压缩纹理支持
- [ ] VR/AR支持

## 许可证

与mylib项目主许可证一致。

## 贡献

欢迎提交Issue和Pull Request！

## 更新日志

### v1.0.0 (2026-06-08)
- 初始版本发布
- 实现WebSocket和HTTP服务器
- 实现WebGL 2.0渲染器
- 实现RHI桥接层
- 提供完整的前端界面
- 支持基本渲染命令
- 提供测试用例和文档
