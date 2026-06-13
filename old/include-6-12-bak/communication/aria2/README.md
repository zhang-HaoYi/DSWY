# aria2 子模块

> **所属模块**：communication 模块的子功能

## 模块概述

aria2 子模块提供 aria2 JSON-RPC 客户端封装，实现下载任务的完整管理功能。通过 JSON-RPC over HTTP 与 aria2 进程通信，支持多协议下载、任务管理、状态监控和自动进程管理。

### 主要功能

- **多协议下载**：HTTP/HTTPS/FTP/BT/磁力链接
- **任务管理**：添加、暂停、恢复、删除下载任务
- **状态监控**：实时查询下载进度、速度、连接数等信息
- **自动进程管理**：自动检测并启动 aria2c 进程，析构时自动清理

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `aria2_client` | RPC 客户端，提供完整下载管理接口 |
| `task_status` | 下载任务状态信息结构体 |
| `rpc_response` | JSON-RPC 响应封装结构体 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `add_uri(uris, options)` | 添加 HTTP/FTP/磁力链接下载 |
| `add_torrent(torrent_file_path, options)` | 添加 BT 种子下载 |
| `pause(gid)` | 暂停任务 |
| `unpause(gid)` | 恢复任务 |
| `remove(gid)` | 移除任务 |
| `tell_status(gid)` | 查询任务状态 |
| `tell_active()` | 获取活动任务列表 |
| `get_global_stat()` | 获取全局统计信息 |

---

## 文件结构

```
aria2/
├── README.md        # 本文档
└── aria2_rpc.hpp    # Aria2 RPC 客户端核心实现
```

---

## 使用示例

### 基础用法

```cpp
#include <communication/aria2/aria2_rpc.hpp>
#include <iostream>

int main() {
    // 创建客户端（自动启动 aria2c）
    aria2_rpc::aria2_client client("http://localhost:6800/jsonrpc");
    
    // 添加 HTTP 下载任务
    std::string gid = client.add_uri({"https://example.com/file.zip"});
    
    // 查询任务状态
    auto status = client.tell_status(gid);
    std::cout << "状态: " << status.status << std::endl;
    
    return 0;
}
```

### 添加下载任务

```cpp
#include <communication/aria2/aria2_rpc.hpp>

void add_downloads() {
    aria2_rpc::aria2_client client;
    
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
}
```

### 查询下载进度

```cpp
#include <communication/aria2/aria2_rpc.hpp>
#include <iostream>

void query_progress() {
    aria2_rpc::aria2_client client;
    std::string gid = client.add_uri({"https://example.com/file.zip"});
    
    // 查询任务状态
    aria2_rpc::task_status status = client.tell_status(gid);
    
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
}
```

### 暂停/恢复下载

```cpp
#include <communication/aria2/aria2_rpc.hpp>
#include <iostream>

void control_download() {
    aria2_rpc::aria2_client client;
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
}
```

---

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| **aria2** | 下载服务端 |
| **nlohmann_json** | JSON 解析库（vcpkg: `nlohmann-json`） |

### 内部依赖

```
aria2_rpc.hpp
    └── config.hpp    # 库配置（导出宏定义）
```

---

## 注意事项

1. **自动进程管理**：客户端默认自动启动 aria2c 进程，析构时会停止由其启动的进程
2. **线程安全**：客户端内部使用互斥锁保护，支持多线程调用
3. **跨平台**：支持 Windows 和 Linux 平台
4. **错误处理**：API 在错误时会抛出 `std::runtime_error` 异常
