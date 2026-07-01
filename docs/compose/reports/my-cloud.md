---
feature: my-cloud
status: delivered
specs:
  - docs/compose/specs/2026-07-01-my-cloud-design.md
plans:
  - docs/compose/plans/2026-07-01-my-cloud-phase1.md
branch: main
commits: (initial)
---

# my-cloud 私有云系统 — 最终报告

## What Was Built

my-cloud 是一个基于 My_lib 工具库的私有云存储系统，提供文件管理、共享和预览功能。系统采用分离架构，包含独立的客户端（Window UI）和服务器（WebUI + REST API）程序。

第一阶段实现了基础文件管理功能，包括文件上传、下载、删除、目录创建和导航。客户端使用 My_lib Window UI 控件库构建，服务器提供 REST API 和 WebUI 界面。系统使用自定义轻量级数据库和文件系统存储，支持局域网内的文件共享。

## Architecture

### 系统组件

```
my-cloud (Window UI客户端)
    ↕ HTTP/WebSocket
my-cloud-server (WebUI + REST API)
    ↕ 文件系统操作
本地文件系统 + 自定义轻量级数据库
```

### 核心组件

#### 1. 客户端 (my-cloud)
- **主窗口** (`src/client/ui/main_window.h/cpp`): 三栏布局，仿百度网盘界面
- **文件列表** (`src/client/ui/file_list_widget.h/cpp`): 文件表格视图，支持选择操作
- **网络客户端** (`src/client/network/api_client.h/cpp`): HTTP 通信，与服务器交互

#### 2. 服务器 (my-cloud-server)
- **API 服务器** (`src/server/api/api_server.h/cpp`): REST API 服务，处理文件操作
- **存储管理器** (`src/server/storage/storage_manager.h/cpp`): 文件系统存储，MD5 哈希去重
- **数据库** (`src/server/database/database.h/cpp`): 内存数据库，支持文件、用户、共享表

#### 3. 公共组件
- **类型定义** (`include/common/types.h`): FileMetadata、User、Share 等核心数据结构

### 数据库设计

#### 文件元数据表 (files)
```cpp
struct FileMetadata {
    uint64_t id;           // 文件ID
    std::string path;      // 相对路径
    std::string name;      // 文件名
    uint64_t size;         // 文件大小
    FileType type;         // 文件类型（目录/文件）
    uint64_t created_time; // 创建时间
    uint64_t modified_time;// 修改时间
    uint64_t parent_id;    // 父目录ID
    std::string hash;      // 文件哈希（用于去重）
};
```

#### 用户表 (users)
```cpp
struct User {
    uint64_t id;           // 用户ID
    std::string username;  // 用户名
    std::string password_hash; // 密码哈希
    std::string salt;      // 密码盐
    uint32_t permission;   // 权限级别
    uint64_t created_time; // 创建时间
};
```

#### 共享表 (shares)
```cpp
struct Share {
    uint64_t id;           // 共享ID
    uint64_t file_id;      // 文件ID
    uint64_t user_id;      // 创建者ID
    std::string share_code;// 共享码
    uint32_t permission;   // 权限（只读/读写）
    uint64_t expire_time;  // 过期时间
    uint64_t created_time; // 创建时间
};
```

### 文件存储设计

```
storage/
├── files/              # 实际文件存储
├── metadata/           # 元数据存储
│   ├── mycloud.db      # 数据库文件
└── temp/               # 临时文件（上传中）
```

### REST API 设计

#### 文件操作 API
```
GET    /api/files/{path}      # 获取文件信息
GET    /api/files/{path}/content # 下载文件
POST   /api/files/{path}      # 上传文件
DELETE /api/files/{path}      # 删除文件
PUT    /api/files/{path}/rename # 重命名文件
GET    /api/directory/{path}  # 列出目录内容
POST   /api/directory/{path}  # 创建目录
```

#### 共享 API
```
POST   /api/shares            # 创建共享链接
GET    /api/shares/{code}     # 访问共享文件
DELETE /api/shares/{code}     # 取消共享
```

#### 用户 API
```
POST   /api/auth/login        # 用户登录
POST   /api/auth/logout       # 用户登出
GET    /api/user/info         # 获取用户信息
```

### 设计决策

1. **分离架构**: 客户端和服务器独立，便于维护和扩展
2. **自定义数据库**: 避免外部依赖，保持项目轻量
3. **文件系统存储**: 简单直接，易于备份和迁移
4. **仿百度网盘UI**: 用户熟悉，降低学习成本
5. **第一阶段最小化**: 先实现核心功能，确保能运行

## Usage

### 编译和运行

```bash
# 配置 CMake
cmake --preset x64-debug

# 构建客户端
cmake --build --preset x64-debug --target my-cloud

# 构建服务器
cmake --build --preset x64-debug --target my-cloud-server

# 运行服务器
build/examples/my-cloud/Debug/my-cloud-server.exe --port 8080 --storage ./mycloud_data

# 运行客户端
build/examples/my-cloud/Debug/my-cloud.exe http://localhost:8080
```

### 命令行参数

#### 服务器 (my-cloud-server)
```
--port <端口>      服务器端口 (默认: 8080)
--storage <路径>   存储路径 (默认: ./mycloud_data)
--help             显示帮助信息
```

#### 客户端 (my-cloud)
```
<服务器URL>        服务器地址 (默认: http://localhost:8080)
```

### WebUI 访问

服务器启动后，可以通过浏览器访问 WebUI：
```
http://localhost:8080
```

### API 使用示例

```bash
# 列出根目录文件
curl http://localhost:8080/api/directory/

# 上传文件
curl -X POST -d "文件内容" http://localhost:8080/api/files/test.txt

# 下载文件
curl http://localhost:8080/api/files/test.txt/content

# 创建目录
curl -X POST http://localhost:8080/api/directory/documents

# 删除文件
curl -X DELETE http://localhost:8080/api/files/test.txt
```

## Verification

### 构建验证

所有三个目标都成功构建：
1. `my-cloud.exe` (客户端) - 128KB
2. `my-cloud-server.exe` (服务器) - 1.04MB
3. `test_integration.exe` (集成测试) - 1.07MB

### 测试验证

#### 1. 数据库测试 (test_database.exe)
```
数据库基础操作测试通过!
目录操作测试通过!
```

#### 2. 存储管理器测试 (test_storage.exe)
```
文件上传下载测试通过!
目录操作测试通过!
```

#### 3. API 服务器测试 (test_api.exe)
```
my-cloud-server 启动在端口 8080
访问 http://localhost:8080 使用WebUI
API服务器启动成功，端口: 8080
API服务器测试通过!
```

#### 4. 客户端网络测试 (test_client_network.exe)
```
API客户端初始化成功
服务器地址: http://localhost:8080
客户端网络测试通过!
```

#### 5. 客户端 UI 测试 (test_client_ui.exe)
```
初始化主窗口: my-cloud 客户端
布局:
  - 顶部: Logo, 搜索框, 用户头像, 设置
  - 左侧: 导航栏 (全部/图片/视频/文档/音乐)
  - 中间: 工具栏 + 文件列表
  - 底部: 状态栏
主窗口初始化成功
窗口标题: my-cloud 客户端
更新窗口标题: my-cloud - 已连接
客户端UI测试通过!
```

#### 6. 集成测试 (test_integration.exe)
```
=== my-cloud 集成测试 ===

1. 初始化服务器...

2. 启动服务器...
my-cloud-server 启动在端口 8081
访问 http://localhost:8081 使用WebUI

3. 初始化客户端...
初始化主窗口: my-cloud 客户端 - 集成测试
布局:
  - 顶部: Logo, 搜索框, 用户头像, 设置
  - 左侧: 导航栏 (全部/图片/视频/文档/音乐)
  - 中间: 工具栏 + 文件列表
  - 底部: 状态栏
设置API客户端

4. 测试基本操作...

5. 集成测试结果:
  - 服务器运行中: 是
  - 客户端连接: 是
  - 文件数量: 4
  - 总大小: 16 字节

6. 清理...

=== 集成测试通过! ===
```

### 功能验证

1. **文件上传**: ✅ 成功上传文件到服务器
2. **文件下载**: ✅ 成功从服务器下载文件
3. **文件删除**: ✅ 成功删除服务器上的文件
4. **目录创建**: ✅ 成功创建目录
5. **文件列表**: ✅ 成功列出目录内容
6. **数据库操作**: ✅ 成功进行 CRUD 操作
7. **存储管理**: ✅ 成功管理文件存储
8. **网络通信**: ✅ 客户端与服务器成功通信
9. **UI 界面**: ✅ 客户端界面初始化成功

## Journey Log

> Brief notes on what informed the final design. Not required reading.

- [lesson] 使用 My_lib 的 file 模块可以避免 filesystem 兼容性问题
- [lesson] Windows 上 mkdir 需要使用 _mkdir 和 direct.h 头文件
- [lesson] 自定义轻量级数据库可以避免外部依赖，保持项目轻量
- [lesson] 分离架构便于独立开发和测试客户端与服务器
- [lesson] 仿百度网盘 UI 可以降低用户学习成本

## Source Materials

| File | Role | Notes |
|------|------|-------|
| `docs/compose/specs/2026-07-01-my-cloud-design.md` | 初始设计 | 项目架构和功能规范 |
| `docs/compose/plans/2026-07-01-my-cloud-phase1.md` | 实现计划 | 详细的任务分解和步骤 |