# my-cloud 私有云系统设计文档

> [!NOTE]
> This document may not reflect the current implementation.
> See the final report for up-to-date state:
> [Final Report](../reports/my-cloud.md)

## [S1] 项目概述

my-cloud 是一个基于 My_lib 工具库的私有云存储系统，提供文件管理、共享和预览功能。系统采用分离架构，包含独立的客户端（Window UI）和服务器（WebUI + API）程序。

## [S2] 系统架构

### 2.1 整体架构

```
my-cloud (Window UI客户端)
    ↕ HTTP/WebSocket
my-cloud-server (WebUI + REST API)
    ↕ 文件系统操作
本地文件系统 + 自定义轻量级数据库
```

### 2.2 组件职责

#### my-cloud 客户端
- **技术栈**: My_lib Window UI 控件库
- **核心功能**:
  - 文件浏览器界面（仿百度网盘布局）
  - 文件上传、下载、删除
  - 目录创建、导航
  - 文件预览（图片、文本、视频）
  - 拖拽操作支持

#### my-cloud-server 服务器
- **技术栈**: My_lib 网络模块 + WebUI 后端
- **核心功能**:
  - WebUI 界面（通过浏览器访问）
  - REST API（供客户端访问）
  - 自定义轻量级数据库
  - 文件系统存储管理
  - 用户认证与权限控制
  - 局域网共享存储支持

## [S3] 数据库设计

### 3.1 自定义轻量级数据库

采用自定义实现，平衡功能和复杂度：

#### 文件元数据表 (files)
```cpp
struct FileMetadata {
    uint64_t id;           // 文件ID
    std::string path;      // 相对路径
    std::string name;      // 文件名
    uint64_t size;         // 文件大小
    uint32_t type;         // 文件类型（目录/文件）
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

### 3.2 存储实现

- **内存索引**: 使用哈希表和B+树实现快速查询
- **持久化**: 定期将内存数据写入磁盘文件
- **事务支持**: 简单的写前日志（WAL）保证数据一致性

## [S4] 文件存储设计

### 4.1 存储结构

```
storage/
├── files/              # 实际文件存储
│   ├── 2026/07/01/    # 按日期组织
│   └── ...
├── metadata/           # 元数据存储
│   ├── files.db       # 文件元数据
│   ├── users.db       # 用户数据
│   └── shares.db      # 共享数据
└── temp/               # 临时文件（上传中）
```

### 4.2 文件命名策略

- 使用文件哈希（MD5/SHA256）作为存储名
- 保留原始文件名在元数据中
- 支持文件去重（相同内容只存一份）

### 4.3 共享存储实现

- **符号链接**: 创建共享时生成符号链接
- **权限控制**: 通过数据库记录共享权限
- **过期清理**: 定期检查并清理过期共享

## [S5] 通信协议设计

### 5.1 REST API 设计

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

### 5.2 WebSocket 事件

```json
{
  "type": "upload_progress",
  "data": {
    "file_id": 123,
    "progress": 0.75,
    "speed": "2.5MB/s"
  }
}
```

## [S6] UI设计（仿百度网盘）

### 6.1 客户端布局（Window UI）

```
+-------------------------------------------+
|  Logo  |  搜索框  |  用户头像  |  设置    |
+--------+----------------------------------+
|        |  工具栏（上传/下载/删除/新建）    |
| 导航栏 |----------------------------------|
|        |  文件列表（表格/网格视图）        |
| - 全部 |  - 文件名 | 大小 | 修改时间 | 操作 |
| - 图片 |                                  |
| - 视频 |                                  |
| - 文档 |                                  |
| - 音乐 |                                  |
+--------+----------------------------------+
|  状态栏（存储空间/文件数量）              |
+-------------------------------------------+
```

### 6.2 WebUI 布局（浏览器访问）

采用响应式设计，适配不同屏幕尺寸：
- 桌面端：与客户端类似的三栏布局
- 移动端：单栏布局，底部导航

### 6.3 核心交互

1. **文件上传**: 拖拽上传 + 按钮上传
2. **文件预览**: 图片/视频/文档在线预览
3. **批量操作**: 多选文件进行批量删除/移动/下载
4. **右键菜单**: 文件/目录的右键操作菜单
5. **搜索功能**: 按文件名、类型、时间搜索

## [S7] 技术集成

### 7.1 My_lib 模块使用

| 模块 | 用途 |
|------|------|
| mylib_network | HTTP/WebSocket 通信 |
| mylib_file | 文件系统操作 |
| mylib_thread | 线程池（并发处理） |
| mylib_config | 配置管理 |
| mylib_message | 日志系统 |
| mylib_id | UID 生成 |
| Window UI | 客户端界面 |
| WebUI 后端 | 服务器 WebUI |

### 7.2 依赖关系

```
my-cloud
├── My_lib (所有模块)
├── SQLite (可选，用于数据库备选方案)
└── zlib (文件压缩)

my-cloud-server
├── My_lib (网络、文件、线程模块)
├── 自定义数据库实现
└── WebUI 后端
```

## [S8] 第一阶段实现范围

### 8.1 核心功能（第一阶段）

1. **文件管理基础**
   - 文件上传（单文件）
   - 文件下载
   - 文件删除
   - 目录创建和导航
   - 文件列表显示

2. **客户端基础UI**
   - 三栏布局（导航栏、工具栏、文件列表）
   - 文件表格视图
   - 基本操作按钮

3. **服务器基础功能**
   - HTTP API 服务
   - 文件系统存储
   - 简单的用户认证（本地用户）

### 8.2 排除功能（后续阶段）

- 文件预览（图片/视频/文档）
- 文件分享链接
- 拖拽上传
- 批量操作
- 搜索功能
- 多用户权限管理
- 局域网共享存储

## [S9] 项目结构

```
examples/my-cloud/
├── CMakeLists.txt          # 构建配置
├── README.md              # 项目说明
├── src/
│   ├── client/            # 客户端代码
│   │   ├── main.cpp       # 客户端入口
│   │   ├── ui/            # UI组件
│   │   └── network/       # 网络通信
│   └── server/            # 服务器代码
│       ├── main.cpp       # 服务器入口
│       ├── api/           # REST API
│       ├── storage/       # 文件存储
│       └── database/      # 数据库实现
├── include/               # 公共头文件
└── resources/             # 资源文件（图标、样式等）
```

## [S10] 设计决策

1. **分离架构**: 客户端和服务器独立，便于维护和扩展
2. **自定义数据库**: 避免外部依赖，保持项目轻量
3. **文件系统存储**: 简单直接，易于备份和迁移
4. **仿百度网盘UI**: 用户熟悉，降低学习成本
5. **第一阶段最小化**: 先实现核心功能，确保能运行