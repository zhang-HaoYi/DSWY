# my-cloud — 私有云存储系统

**my-cloud** 是 My_lib 工具库的私有云存储示例程序，提供文件管理、共享和预览功能。采用分离架构，包含独立的桌面客户端（Window UI）和服务器（WebUI + REST API）。

## 更新记录

### v2.1 (2026-07-02)
- **客户端全面重构（第二阶段）**：
  - **视觉交互优化**：
    - 侧边栏支持拖拽调整宽度
    - 右键菜单支持（下载/重命名/删除）
    - 弹窗交互（新建文件夹输入框、删除确认、重命名）
    - 窗口缩放自适应布局
  - **通信修复**：
    - 修复 http_client 连接池状态污染导致二次请求失败的问题
    - 实现 `reset_http_client()` 每次 API 调用前重建连接
  - **底层修复**：
    - 修复 FileListWidget 自定义控件在 scene model 包装层下的崩溃
    - FileListWidget 改为独立对象（不加入场景控制列表）
    - 修复双击检测（使用 chrono 替代 SDL_GetTicks）
    - 修复文件列表字体为空时的崩溃
    - 修复集成测试中 ApiClient 的 shared_ptr 拷贝编译错误

### v2.0 (2026-07-02)
- **客户端全面重构（第一阶段）**：
  - API集成：重构客户端与服务端的通信逻辑，使用 `network::api::http_client` 实现完整 HTTP 通信
  - 视觉设计：仿百度网盘客户端风格，三栏布局（标题栏 + 工具栏 + 侧边栏/文件列表 + 状态栏）
  - 异步操作：支持异步文件列表获取、上传、下载
  - 进度回调：支持文件上传/下载进度通知
- **修复问题**：
  - URL端口解析：修复 http_client 初始化时端口被错误解析为默认值的问题
  - 主机名解析：添加 localhost → 127.0.0.1 的解析支持
  - Winsock初始化：添加客户端网络模块初始化（Windows 必需）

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

## 客户端功能

- **侧边栏导航**：全部文件、图片、视频、文档、音乐（文件类型筛选）
- **文件列表**：名称/大小/修改时间/操作四列，支持排序和滚动
- **文件操作**：上传、下载、删除（含确认弹窗）、重命名（含输入弹窗）
- **文件夹操作**：新建文件夹（输入弹窗）、双击进入、返回上级
- **右键菜单**：在文件上右键弹出下载/重命名/删除菜单
- **状态栏**：显示当前状态（加载中/就绪/错误）和文件计数
- **响应式布局**：窗口缩放时侧边栏和文件列表自动重排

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