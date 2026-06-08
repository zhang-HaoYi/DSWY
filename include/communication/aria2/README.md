# aria2 子模块

> **所属模块**：communication 模块的子功能

## 模块概述

aria2 模块提供 aria2 JSON-RPC 客户端封装，实现下载任务的完整管理功能。通过 JSON-RPC over HTTP 与 aria2 进程通信，支持：

- **多协议下载**：HTTP/HTTPS/FTP/BT/磁力链接
- **任务管理**：添加、暂停、恢复、删除下载任务
- **状态监控**：实时查询下载进度、速度、连接数等信息
- **自动进程管理**：自动检测并启动 aria2c 进程，析构时自动清理

## 文件结构

```
aria2/
├── README.md        # 本文档
└── aria2_rpc.hpp    # Aria2 RPC 客户端核心实现
```

### aria2_rpc.hpp

核心类与结构：

| 名称 | 类型 | 说明 |
|------|------|------|
| `aria2_client` | 类 | RPC 客户端，提供完整下载管理接口 |
| `task_status` | 结构体 | 下载任务状态信息 |
| `rpc_response` | 结构体 | JSON-RPC 响应封装 |

主要接口：

| 方法 | 说明 |
|------|------|
| `add_uri()` | 添加 HTTP/FTP/磁力链接下载 |
| `add_torrent()` | 添加 BT 种子下载 |
| `pause()` / `unpause()` | 暂停/恢复任务 |
| `remove()` | 移除任务 |
| `tell_status()` | 查询任务状态 |
| `tell_active()` | 获取活动任务列表 |
| `get_global_stat()` | 获取全局统计信息 |

## 使用示例

### 基础用法

```cpp
#include <communication/aria2/aria2_rpc.hpp>

using namespace aria2_rpc;

int main() {
    // 创建客户端（自动启动 aria2c）
    aria2_client client("http://localhost:6800/jsonrpc");
    
    // 添加 HTTP 下载任务
    std::string gid = client.add_uri({"https://example.com/file.zip"});
    
    return 0;
}
```

### 添加下载任务

```cpp
aria2_client client;

// HTTP 下载
std::string gid1 = client.add_uri({"https://example.com/file.zip"});

// 多镜像下载
std::string gid2 = client.add_uri({
    "https://mirror1.com/file.zip",
    "https://mirror2.com/file.zip"
});

// 指定保存目录和文件名
std::string gid3 = client.add_uri(
    {"https://example.com/file.zip"},
    {{"dir", "D:/Downloads"}, {"out", "myfile.zip"}}
);

// BT 种子下载
std::string gid4 = client.add_torrent("path/to/file.torrent");

// 磁力链接下载
std::string gid5 = client.add_uri({"magnet:?xt=urn:btih:..."});
```

### 查询下载进度

```cpp
aria2_client client;
std::string gid = client.add_uri({"https://example.com/file.zip"});

// 查询任务状态
task_status status = client.tell_status(gid);

// 输出进度信息
std::cout << "状态: " << status.status << std::endl;
std::cout << "总大小: " << status.total_length << " 字节" << std::endl;
std::cout << "已完成: " << status.completed_length << " 字节" << std::endl;
std::cout << "下载速度: " << status.download_speed << " 字节/秒" << std::endl;

// 计算进度百分比
if (status.total_length > 0) {
    int progress = status.completed_length * 100 / status.total_length;
    std::cout << "进度: " << progress << "%" << std::endl;
}

// 获取全局统计
auto stat = client.get_global_stat();
std::cout << "活动任务数: " << stat["numActive"] << std::endl;
std::cout << "总下载速度: " << stat["downloadSpeed"] << std::endl;
```

### 暂停/恢复下载

```cpp
aria2_client client;
std::string gid = client.add_uri({"https://example.com/file.zip"});

// 暂停下载
client.pause(gid);
std::cout << "已暂停" << std::endl;

// 恢复下载
client.unpause(gid);
std::cout << "已恢复" << std::endl;

// 移除任务
client.remove(gid);
std::cout << "已移除" << std::endl;
```

### 连接已有服务

```cpp
// 连接远程 aria2 服务（不自动启动）
aria2_client client("http://192.168.1.100:6800/jsonrpc", false);

// 检查服务是否运行
if (aria2_client::is_service_running()) {
    std::cout << "aria2 服务正在运行" << std::endl;
}
```

### 任务列表管理

```cpp
aria2_client client;

// 获取活动任务
auto active = client.tell_active();
std::cout << "活动任务数: " << active.size() << std::endl;

// 获取等待中任务
auto waiting = client.tell_waiting();

// 获取已停止任务
auto stopped = client.tell_stopped();

// 清理已完成任务记录
for (const auto& gid : stopped) {
    client.remove_download_result(gid);
}
```

## 依赖关系

### 外部依赖

| 依赖 | 说明 | 安装方式 |
|------|------|----------|
| **aria2** | 下载服务端 | [aria2 官网](https://aria2.github.io/) 或包管理器安装 |
| nlohmann_json | JSON 解析库 | vcpkg: `nlohmann-json` |
| cpp-httplib | HTTP 客户端库 | vcpkg: `httplib` |

### aria2 服务安装

**Windows:**
```powershell
# 使用 scoop 安装
scoop install aria2

# 或使用 chocolatey
choco install aria2
```

**Linux:**
```bash
# Ubuntu/Debian
sudo apt install aria2

# CentOS/RHEL
sudo yum install aria2
```

**macOS:**
```bash
brew install aria2
```

### 项目内部依赖

- `../config.hpp` - 库配置（导出宏定义）

## 注意事项

1. **自动进程管理**：客户端默认自动启动 aria2c 进程，析构时会停止由其启动的进程
2. **线程安全**：客户端内部使用互斥锁保护，支持多线程调用
3. **跨平台**：支持 Windows 和 Linux 平台
4. **错误处理**：API 在错误时会抛出 `std::runtime_error` 异常
