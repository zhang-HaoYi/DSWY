# Communication 模块

## 概述

`communication` 模块提供进程间通信（IPC）和 Shell 命令执行功能，并包含 Python 集成和 aria2 下载管理两个子模块。该模块封装了 Windows 平台的进程创建、管道通信等底层 API，提供简洁易用的 C++ 接口。

### 主要功能

- **进程通信**：创建子进程并通过管道进行双向数据通信
- **高级管道**：支持异步 IO、回调机制、多路复用的高级进程管道
- **Shell 执行**：便捷的 Shell 命令执行接口
- **Python 集成**：Python 环境管理、虚拟环境、脚本执行（子模块）
- **aria2 下载**：多协议下载任务管理（子模块）

---

## 模块结构

```
communication/
├── core/                      # 核心通信功能
│   ├── communication.hpp      # 基础进程通信类
│   ├── process_pipe.hpp       # 高级进程管道类
│   └── shell.hpp              # Shell 命令执行
├── python/                    # Python 集成子模块
│   ├── python.hpp             # Python 环境管理
│   ├── venv.hpp               # 虚拟环境管理
│   ├── uv.hpp                 # uv 包管理器封装
│   ├── script_manager.hpp     # 脚本管理器
│   └── types.hpp              # 类型定义
├── aria2/                     # aria2 下载子模块
│   └── aria2_rpc.hpp          # aria2 RPC 客户端
└── communication_module.hpp   # 模块主入口
```

---

## 子模块说明

### Python 子模块

提供 Python 脚本执行和虚拟环境管理功能。详见 [python/README.md](python/README.md)。

```cpp
#include <communication/python/python.hpp>
#include <communication/python/venv.hpp>

// 设置 Python 环境
python::set_python("python3");

// 创建虚拟环境
python::set_venv(".venv");
```

### aria2 子模块

提供 aria2 JSON-RPC 客户端封装，实现下载任务管理。详见 [aria2/README.md](aria2/README.md)。

```cpp
#include <communication/aria2/aria2_rpc.hpp>

// 创建客户端
aria2_rpc::aria2_client client("http://localhost:6800/jsonrpc");

// 添加下载任务
std::string gid = client.add_uri({"https://example.com/file.zip"});
```

---

## 文件结构

```
communication/
├── communication_module.hpp  # 模块主入口，包含所有通信相关类
├── communication.hpp         # 基础进程通信类
├── process_pipe.hpp          # 高级进程管道类
└── shell.hpp                 # Shell 命令执行
```

### 文件说明

| 文件 | 说明 |
|------|------|
| `communication_module.hpp` | 模块统一入口，包含所有其他头文件 |
| `communication.hpp` | `Communication` 类，基础进程通信功能 |
| `process_pipe.hpp` | `ProcessPipe` 类，高级异步管道通信 |
| `shell.hpp` | `shell()` 函数，Shell 命令执行 |

---

## 使用示例

### 1. 基础进程通信

使用 `Communication` 类创建子进程并进行双向通信：

```cpp
#include <communication/communication_module.hpp>
#include <iostream>

int main() {
    // 创建子进程
    comm::Communication proc(L"python.exe", L"-i");
    
    if (!proc.is_process_running()) {
        std::cerr << "进程启动失败" << std::endl;
        return 1;
    }
    
    // 向子进程写入数据
    proc.write("print('Hello from parent!')\n");
    
    // 读取子进程输出
    proc.read(1000);  // 超时 1 秒
    std::string output = proc.get_data();
    
    std::cout << "子进程输出: " << output << std::endl;
    
    return 0;
}
```

### 2. 高级进程管道（异步回调）

使用 `ProcessPipe` 类实现异步通信和回调处理：

```cpp
#include <communication/communication_module.hpp>
#include <iostream>
#include <thread>
#include <chrono>

int main() {
    comm::ProcessPipe pipe;
    
    // 设置输出回调
    pipe.set_output_callback([](const std::string& data) {
        std::cout << "[输出] " << data << std::endl;
    });
    
    // 设置错误回调
    pipe.set_error_callback([](const std::string& data) {
        std::cerr << "[错误] " << data << std::endl;
    });
    
    // 设置退出回调
    pipe.set_exit_callback([](unsigned long exit_code) {
        std::cout << "进程退出，退出码: " << exit_code << std::endl;
    });
    
    // 初始化并启动进程
    pipe.init("ping.exe", {"127.0.0.1", "-n", "3"});
    pipe.start();
    
    // 等待进程完成
    while (pipe.is_running()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    std::cout << "退出码: " << pipe.get_exit_code() << std::endl;
    
    return 0;
}
```

### 3. Shell 命令执行

使用 `shell()` 函数快速执行命令并获取输出：

```cpp
#include <communication/shell.hpp>
#include <iostream>

int main() {
    try {
        // 执行命令并获取输出
        std::string result = comm::shell("dir");
        std::cout << "命令输出:\n" << result << std::endl;
        
        // 执行其他命令
        std::string ipconfig = comm::shell("ipconfig");
        std::cout << "网络配置:\n" << ipconfig << std::endl;
        
    } catch (const std::runtime_error& e) {
        std::cerr << "命令执行失败: " << e.what() << std::endl;
        return 1;
    }
    
    return 0;
}
```

### 4. 同步读取进程输出

```cpp
#include <communication/process_pipe.hpp>
#include <iostream>

int main() {
    comm::ProcessPipe pipe;
    pipe.init("cmd.exe", {"/c", "echo Hello && echo World"});
    pipe.start();
    
    // 同步读取输出
    std::string output = pipe.read_output(5000);  // 超时 5 秒
    std::cout << "输出: " << output << std::endl;
    
    // 读取错误输出
    std::string error = pipe.read_error(1000);
    if (!error.empty()) {
        std::cerr << "错误: " << error << std::endl;
    }
    
    pipe.stop();
    return 0;
}
```

---

## 类与接口

### Communication 类

基础进程通信类，适用于简单的双向通信场景。

| 方法 | 说明 |
|------|------|
| `Communication(exe_path, args)` | 构造函数，指定可执行文件路径和参数 |
| `read(timeout_ms, min_bytes)` | 读取子进程输出 |
| `write(data)` | 向子进程写入数据 |
| `get_data()` | 获取已读取的数据 |
| `is_process_running()` | 检查进程是否运行中 |

### ProcessPipe 类

高级进程管道类，支持异步操作和回调。

| 方法 | 说明 |
|------|------|
| `init(exe_path, args, working_dir)` | 初始化进程管道 |
| `start()` | 启动进程 |
| `stop()` | 停止进程 |
| `write(data)` | 写入数据 |
| `read_output(timeout_ms)` | 读取标准输出 |
| `read_error(timeout_ms)` | 读取标准错误 |
| `is_running()` | 检查是否运行中 |
| `get_exit_code()` | 获取退出码 |
| `set_output_callback(callback)` | 设置输出回调 |
| `set_error_callback(callback)` | 设置错误回调 |
| `set_exit_callback(callback)` | 设置退出回调 |

### shell 函数

便捷的 Shell 命令执行接口。

```cpp
std::string shell(const std::string& cmd);
```

---

## 依赖关系

```
communication_module.hpp
    ├── communication.hpp
    │   └── config.hpp (MYLIB_API 宏定义)
    ├── process_pipe.hpp
    │   └── config.hpp
    └── shell.hpp
        └── config.hpp
```

### 外部依赖

- **标准库**：`<string>`, `<vector>`, `<thread>`, `<mutex>`, `<atomic>`, `<memory>`, `<functional>`, `<stdexcept>`
- **平台依赖**：Windows API（进程管理、管道通信）
- **项目内部**：`config.hpp`（导出宏定义）

---

## 注意事项

1. **平台限制**：本模块仅支持 Windows 平台
2. **线程安全**：`ProcessPipe` 类的回调函数在独立线程中执行，需注意线程安全
3. **资源管理**：进程结束后会自动关闭相关句柄
4. **编码**：`Communication` 类使用宽字符（`std::wstring`）路径，`ProcessPipe` 使用窄字符（`std::string`）
5. **异常处理**：`shell()` 函数在命令执行失败时会抛出 `std::runtime_error` 异常

---

## 快速开始

只需包含主入口头文件即可使用所有功能：

```cpp
#include <communication/communication_module.hpp>
```

或按需包含单个头文件：

```cpp
#include <communication/shell.hpp>  // 仅使用 shell 功能
```
