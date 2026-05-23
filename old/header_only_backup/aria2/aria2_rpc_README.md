# aria2_rpc.hpp

一个 C++17 header-only 的 aria2 JSON-RPC 客户端库。

## 特性

- **Header-only**: 单头文件，直接 `#include` 即可使用
- **跨平台**: 支持 Windows 和 Linux
- **自动管理**: 自动检测并启动 aria2c 进程
- **线程安全**: 所有公共方法均使用互斥锁保护
- **完整接口**: 支持添加、暂停、恢复、移除、查询任务等完整功能

## 依赖

通过 vcpkg 安装：

```bash
vcpkg install nlohmann-json cpp-httplib
```

## 快速开始

```cpp
#include "aria2_rpc.hpp"
#include <iostream>

int main() {
    try {
        // 创建客户端（自动检测并启动 aria2c）
        aria2_rpc::aria2_client client;
        
        // 添加下载任务
        std::string gid = client.add_uri(
            {"https://example.com/file.zip"},
            {{"dir", "D:/Downloads"}}
        );
        std::cout << "任务已添加，GID: " << gid << std::endl;
        
        // 查询任务状态
        auto status = client.tell_status(gid);
        std::cout << "状态: " << status.status << std::endl;
        std::cout << "进度: " << status.completed_length << "/" << status.total_length << std::endl;
        
        // 暂停任务
        client.pause(gid);
        
        // 恢复任务
        client.unpause(gid);
        
        // 移除任务
        client.remove(gid);
        
    } catch (const std::exception& e) {
        std::cerr << "错误: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
```

## API 参考

### aria2_client 类

#### 构造函数

```cpp
explicit aria2_client(const std::string& rpc_url = "http://localhost:6800/jsonrpc", 
                      bool auto_start = true);
```

- `rpc_url`: RPC 服务地址
- `auto_start`: 若服务未运行是否自动启动 aria2c

#### 任务管理

| 方法 | 说明 |
|------|------|
| `add_uri(uris, options)` | 通过 URI 添加下载任务 |
| `add_torrent(file_path, options)` | 通过 .torrent 文件添加任务 |
| `pause(gid)` | 暂停任务 |
| `unpause(gid)` | 恢复任务 |
| `remove(gid)` | 移除活动任务 |
| `remove_download_result(gid)` | 移除已完成任务记录 |

#### 状态查询

| 方法 | 说明 |
|------|------|
| `tell_status(gid)` | 查询任务状态，返回 `task_status` |
| `get_global_stat()` | 获取全局统计信息 |
| `tell_active()` | 获取活动任务 GID 列表 |
| `tell_waiting(offset, num)` | 获取等待任务列表 |
| `tell_stopped(offset, num)` | 获取停止任务列表 |

#### 静态方法

| 方法 | 说明 |
|------|------|
| `is_aria2c_available()` | 检查 aria2c 是否在 PATH 中 |
| `is_service_running(url)` | 检查 RPC 服务是否运行 |
| `version()` | 获取库版本号 |

### task_status 结构体

```cpp
struct task_status {
    std::string gid;              // 任务 GID
    std::string status;           // 状态: active/waiting/paused/error/complete/removed
    uint64_t total_length;        // 总大小（字节）
    uint64_t completed_length;    // 已完成大小
    uint64_t download_speed;      // 下载速度（字节/秒）
    uint64_t upload_speed;        // 上传速度（字节/秒）
    int connections;              // 连接数
    std::string error_code;       // 错误码
    std::string error_message;    // 错误信息
    std::vector<std::string> files; // 文件列表
    std::string dir;              // 保存目录
};
```

## 下载选项

`add_uri` 和 `add_torrent` 的 `options` 参数支持 aria2 的所有选项：

```cpp
std::map<std::string, std::string> options = {
    {"dir", "D:/Downloads"},              // 下载目录
    {"out", "filename.zip"},              // 文件名
    {"max-connection-per-server", "16"},  // 最大连接数
    {"split", "16"},                      // 分片数
    {"max-download-limit", "10M"},        // 最大下载速度
    {"header", "User-Agent: MyAgent"}     // 自定义请求头
};
```

## 编译

### CMake

```cmake
cmake_minimum_required(VERSION 3.15)
project(my_project)

set(CMAKE_CXX_STANDARD 17)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)

add_executable(my_app main.cpp)

target_link_libraries(my_app PRIVATE 
    nlohmann_json::nlohmann_json
    httplib::httplib
)

target_include_directories(my_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# MSVC UTF-8 支持
if(MSVC)
    target_compile_options(my_app PRIVATE /utf-8)
endif()
```

### 直接编译

```bash
# GCC/Clang
g++ -std=c++17 -I. -I<vcpkg>/installed/x64-windows/include main.cpp -o my_app

# MSVC
cl /std:c++17 /utf-8 /I. /I<vcpkg>/installed/x64-windows/include main.cpp
```

## 系统要求

- C++17 或更高版本
- aria2c 可执行文件（需在系统 PATH 中，或库自动启动）
- Windows 10+ 或 Linux

## 注意事项

1. 确保系统中已安装 aria2c 并在 PATH 中，或让库自动启动
2. 默认使用端口 6800，确保端口未被占用
3. 析构时会自动终止由库启动的 aria2c 进程
4. 所有错误通过 `std::runtime_error` 异常抛出

## 许可证

MIT License

## 相关链接

- [aria2 官方文档](https://aria2.github.io/manual/en/html/aria2c.html#rpc-interface)
- [nlohmann/json](https://github.com/nlohmann/json)
- [cpp-httplib](https://github.com/yhirose/cpp-httplib)
