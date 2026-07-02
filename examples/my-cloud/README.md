# my-cloud — 私有云存储系统

**my-cloud** 是 My_lib 工具库的私有云存储示例程序，提供文件管理、共享和预览功能。采用分离架构，包含独立的桌面客户端（Window UI）和服务器（WebUI + REST API）。

## 功能特性

### 客户端（Window UI）
- 仿百度网盘三栏布局
- 文件浏览器（导航栏 + 工具栏 + 文件列表）
- 文件上传、下载、删除、移动
- 文件夹创建和导航
- 文件类型筛选（图片/视频/文档/音乐）

### 服务器（WebUI + REST API）
- 内嵌仿百度网盘 Web 界面
- RESTful API（文件CRUD、目录管理）
- 自定义轻量级 JSON 数据库（持久化）
- 文件系统存储（MD5哈希去重）
- 支持二进制文件上传下载

## 架构

```
my-cloud (Window UI 客户端)
    ↕ HTTP/WebSocket
my-cloud-server (WebUI + REST API)
    ↕ 文件系统操作
本地文件系统 + 自定义轻量级数据库 (JSON持久化)
```

## 快速开始

```bash
# 构建
cmake --preset x64-debug
cmake --build --preset x64-debug --target my-cloud my-cloud-server

# 启动服务器
./build/examples/my-cloud/Debug/my-cloud-server.exe --port 8080 --storage ./mycloud_data

# 启动客户端
./build/examples/my-cloud/Debug/my-cloud.exe http://localhost:8080
```

## 服务器命令行参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `--port <端口>` | HTTP 服务端口 | 8080 |
| `--storage <路径>` | 数据存储目录 | 同目录/mycloud_data |
| `--help` | 显示帮助信息 | - |

## WebUI 功能

启动服务器后，浏览器访问 `http://localhost:8080` 即可使用 WebUI：

- **文件列表**：显示当前目录下的文件和文件夹
- **上传文件**：点击"上传文件"按钮或拖拽文件
- **下载文件**：点击文件行的"下载"按钮
- **删除文件**：点击"删除"按钮，确认后删除
- **移动文件**：点击"移动"按钮，输入目标文件夹路径
- **新建文件夹**：点击"新建文件夹"按钮
- **返回上级**：点击"返回"按钮或点击文件夹进入

## REST API

| 方法 | 路径 | 说明 |
|------|------|------|
| `GET` | `/api/files/{path}` | 列出目录内容 |
| `POST` | `/api/files/{path}` | 上传文件 |
| `DELETE` | `/api/files/{path}` | 删除文件 |
| `POST` | `/api/mkdir/{path}` | 创建文件夹 |
| `GET` | `/api/download/{path}` | 下载文件 |
| `POST` | `/api/move` | 移动文件（JSON body: `{source, dest}`） |

## 项目结构

```
examples/my-cloud/
├── CMakeLists.txt              # 构建配置
├── README.md                   # 本文档
├── include/common/
│   └── types.h                 # 公共数据结构
├── src/
│   ├── client/                 # 客户端
│   │   ├── main.cpp            # 客户端入口
│   │   ├── ui/
│   │   │   ├── main_window.h/cpp      # 主窗口（Window UI）
│   │   │   └── file_list_widget.h/cpp # 文件列表组件
│   │   └── network/
│   │       └── api_client.h/cpp       # API 客户端
│   └── server/                 # 服务器
│       ├── main.cpp            # 服务器入口
│       ├── api/
│       │   └── api_server.h/cpp        # HTTP API 服务器
│       ├── storage/
│       │   └── storage_manager.h/cpp   # 文件存储管理
│       └── database/
│           └── database.h/cpp          # JSON 持久化数据库
└── tests/
    ├── test_database.cpp       # 数据库测试
    ├── test_storage.cpp        # 存储管理器测试
    ├── test_api.cpp            # API 服务器测试
    ├── test_client_network.cpp # 客户端网络测试
    ├── test_client_ui.cpp      # 客户端 UI 测试
    └── test_integration.cpp    # 集成测试
```

## 技术栈

- **客户端 UI**：My_lib Window UI（SDL2 后端）
- **服务器**：My_lib RHI WebUI HTTP 服务器
- **数据库**：自定义 JSON 持久化数据库
- **文件存储**：本地文件系统
- **日志**：My_lib Message 模块
- **构建**：CMake 3.20+, C++20

## 依赖模块

| 模块 | 用途 |
|------|------|
| `mylib_ui_core` | Window UI 核心 |
| `mylib_ui_sdl2` | SDL2 渲染后端 |
| `mylib_network` | HTTP 通信 |
| `mylib_file` | 文件路径操作 |
| `mylib_thread` | 线程池 |
| `mylib_message` | 日志系统 |
| `mylib_rhi` | WebUI HTTP 服务器 |

## 集成测试

```bash
# 构建并运行集成测试
cmake --build --preset x64-debug --target test_integration
./build/examples/my-cloud/Debug/test_integration.exe
```

测试覆盖：
- 服务器启动/停止
- 文件上传/下载
- 目录创建/列出
- 数据库持久化
- 客户端窗口创建