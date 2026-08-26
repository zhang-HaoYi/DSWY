# Communication 进程通信模块

## 模块概述

communication 模块提供进程间通信（IPC）和 Shell 命令执行功能，并包含 Python 集成、aria2 下载管理、FFmpeg 封装和 Docker IPC 四个子模块。封装了 Windows 平台的进程创建、管道通信等底层 API，提供简洁易用的 C++ 接口。

### 主要功能

- **进程通信**：创建子进程并通过管道进行双向数据通信
- **高级管道**：支持异步 IO、回调机制、多路复用的高级进程管道
- **Shell 执行**：便捷的 Shell 命令执行接口
- **Python 集成**：Python 环境管理、虚拟环境、脚本执行（子模块）
- **aria2 下载**：多协议下载任务管理（子模块）
- **FFmpeg 封装**：视频/音频处理与转换（子模块）
- **Docker IPC**：Docker 命令透传与常用命令封装，Linux 完整实现、Windows 空桩（子模块）

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `Communication` | 基础进程通信类，适用于简单的双向通信场景 |
| `ProcessPipe` | 高级进程管道类，支持异步操作和回调 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `shell(cmd)` | 执行 Shell 命令并返回输出 |

---

## 文件结构

```
communication/
├── communication_module.hpp  # 模块主入口，包含所有通信相关类
├── communication.hpp         # 基础进程通信类
├── process_pipe.hpp          # 高级进程管道类
├── shell.hpp                 # Shell 命令执行
├── python/                   # Python 集成子模块
│   ├── python.hpp            # Python 环境管理
│   ├── venv.hpp              # 虚拟环境管理
│   ├── uv.hpp                # uv 包管理器封装
│   ├── script_manager.hpp    # 脚本管理器
│   └── types.hpp             # 类型定义
├── aria2/                    # aria2 下载子模块
│   └── aria2_rpc.hpp         # aria2 RPC 客户端
├── ffmpeg/                   # FFmpeg 封装子模块
│   └── ffmpeg_wrapper.hpp    # FFmpeg 封装器
└── docker/                   # Docker IPC 子模块
    └── docker_ipc.hpp        # Docker IPC 客户端
```

---

## 使用示例

### 1. 基础进程通信

```cpp
#include <communication/communication.hpp>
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

```cpp
#include <communication/process_pipe.hpp>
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

```cpp
#include <communication/shell.hpp>
#include <iostream>

int main() {
    try {
        // 执行命令并获取输出
        std::string result = comm::shell("dir");
        std::cout << "命令输出:\n" << result << std::endl;
        
    } catch (const std::runtime_error& e) {
        std::cerr << "命令执行失败: " << e.what() << std::endl;
        return 1;
    }
    
    return 0;
}
```

---

## 依赖关系

### 内部依赖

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

## 子模块说明

### Python 子模块

提供 Python 脚本执行和虚拟环境管理功能。详见 [python/README.md](python/README.md)。

### aria2 子模块

提供 aria2 JSON-RPC 客户端封装，实现下载任务管理。详见 [aria2/README.md](aria2/README.md)。

### FFmpeg 子模块

提供 FFmpeg C++ 封装，实现视频/音频处理和转换功能。详见 [ffmpeg/README.md](ffmpeg/README.md)。

### Docker IPC 子模块

提供 Docker 命令透传与容器、镜像、网络等常用命令封装。Linux 平台完整实现，Windows 平台保留一致 API 但内部为空桩。所有接口返回 `mylib::result<T, docker_error>`，并通过单一 `docker` 字段校验、危险模式过滤、`sudo` 提权白名单等机制保障命令安全。详见 [docker/README.md](docker/README.md)。

---

## 注意事项

1. **平台限制**：本模块主要支持 Windows 平台
2. **线程安全**：`ProcessPipe` 类的回调函数在独立线程中执行，需注意线程安全
3. **资源管理**：进程结束后会自动关闭相关句柄
4. **编码**：`Communication` 类使用宽字符（`std::wstring`）路径，`ProcessPipe` 使用窄字符（`std::string`）
5. **异常处理**：`shell()` 函数在命令执行失败时会抛出 `std::runtime_error` 异常
6. **`ProcessPipe` 读线程「无数据 ≠ EOF」（Windows）**：`read_pipe_data` 中 `PeekNamedPipe` 返回 `bytes_avail==0` 仅表示写端尚未产出新数据（子进程持续输出时瞬时读空完全正常），**此时保持读句柄并返回真**，让 `WaitForMultipleObjects` 继续等待下一批数据；**真正的管道断开（写端全部关闭）以 `PeekNamedPipe` 返回 FALSE 为判据**。切勿在 `bytes_avail==0` 时 `CloseHandle` 并丢弃 stdout 读句柄（旧实现会误判 EOF），否则被拉起子进程后续所有输出会堆积在管道 FIFO 无人读取——实时日志空白、进度解析不出、服务端空等退出标识（详见 2026-08-26 修复）
