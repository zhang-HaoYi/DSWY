# Communication 模块

本模块提供跨平台的进程间通信功能，支持通过匿名管道与子进程进行双向数据通信。

## 跨平台兼容性

> **适配日期**：2026-05-02  
> **适配状态**：✅ 已完成

| 平台 | 状态 | 说明 |
|------|------|------|
| Windows | ✅ 已验证 | 使用 Windows API |
| Linux | ✅ 已适配 | 使用 POSIX API |

**API 映射**：

| Windows API | Linux POSIX API |
|-------------|-----------------|
| `CreatePipe()` | `pipe()` |
| `CreateProcessW/A()` | `fork()` + `execvp()` |
| `ReadFile()` | `read()` |
| `WriteFile()` | `write()` |
| `WaitForMultipleObjects()` | `poll()` |
| `CloseHandle()` | `close()` |
| `TerminateProcess()` | `kill(SIGTERM/SIGKILL)` |

## 组件概览

### 1. Communication (communication.h)

基础的进程管道通信类，适用于简单的单向通信场景。

**主要功能：**
- 创建子进程并建立双向管道
- 支持向子进程写入数据
- 从子进程读取输出数据
- 自动管理进程生命周期

**使用示例：**
```cpp
#include "communication.h"

Communication comm(L"C:\\path\\to\\program.exe", L"arg1 arg2");
if (comm.is_process_running()) {
    comm.write("Hello from parent!");
    comm.read(1000); // 等待最多1秒
    std::string output = comm.get_data();
}
```

---

### 2. ProcessPipe (process_pipe.h)

功能完整的进程管道通信类，支持异步读取、回调函数和多线程。

**主要功能：**
- 双向通信（标准输入、标准输出、标准错误）
- 异步读取线程，支持回调函数
- 缓冲区管理，防止内存溢出
- 进程状态监控
- 线程安全操作

**使用示例：**
```cpp
#include "process_pipe.h"

ProcessPipe pipe;
pipe.init("C:\\path\\to\\program.exe", {"arg1", "arg2"});

// 设置回调函数
pipe.setOutputCallback([](const std::string& data) {
    std::cout << "输出: " << data << std::endl;
});

pipe.setErrorCallback([](const std::string& data) {
    std::cerr << "错误: " << data << std::endl;
});

pipe.setExitCallback([](DWORD exitCode) {
    std::cout << "进程退出，代码: " << exitCode << std::endl;
});

if (pipe.start()) {
    pipe.write("Hello World!");
    // 读取数据
    std::string output = pipe.readOutput(1000);
    std::string error = pipe.readError(1000);
    pipe.stop();
}
```

---

### 3. ProcessPipeWide (process_pipe_wide.h)

宽字符版本的进程管道通信类，内部使用 UTF-16 与 Windows API 交互，外部接口使用 UTF-8。

**主要功能：**
- 继承 ProcessPipe 的所有功能
- 自动 UTF-8/UTF-16 编码转换
- 支持包含 Unicode 字符的路径和参数

**使用示例：**
```cpp
#include "process_pipe_wide.h"

wide::ProcessPipeWide pipe;
pipe.init("C:\\路径\\程序.exe", {"参数1", "参数2"});
pipe.start();
pipe.write("UTF-8 数据");
std::string result = pipe.readOutput();
pipe.stop();
```

---

### 4. ProcessPipeUnified (process_pipe_unified.h)

统一版本的进程管道通信类，合并了 ProcessPipe 和 ProcessPipeWide 的功能，同时支持 ANSI 和 Unicode 编码。

**主要功能：**
- 双向通信（标准输入、标准输出、标准错误）
- 异步读取线程，支持回调函数
- 自动 UTF-8/UTF-16 编码转换
- 支持包含 Unicode 字符的路径和参数
- 缓冲区管理，防止内存溢出
- 进程状态监控
- 线程安全操作
- 使用线程池管理读取任务，提高性能
- 管道断开时自动读取剩余数据，防止信息遗漏

**使用示例：**
```cpp
#include "process_pipe_unified.h"

using namespace communication;

// 创建管道通信对象（Unicode模式）
ProcessPipeUnified pipe("cmd.exe", {"/c", "echo 管道通信测试成功！"}, "", true);

// 设置回调函数
pipe.setOutputCallback([](const std::string& data) {
    std::cout << "输出: " << data << std::endl;
});

pipe.setErrorCallback([](const std::string& data) {
    std::cerr << "错误: " << data << std::endl;
});

pipe.setExitCallback([](DWORD exitCode) {
    std::cout << "进程退出，代码: " << exitCode << std::endl;
});

if (pipe.start()) {
    // 等待进程执行完成
    while (pipe.isRunning()) {
        std::string output = pipe.readOutput(100);
        if (!output.empty()) {
            std::cout << "管道输出: " << output;
        }
    }
    pipe.stop();
}
```

---

### 5. shell (shell.h)

简单的 Shell 命令执行函数，适用于一次性命令执行。

**主要功能：**
- 执行 Shell 命令并返回结果
- 跨平台支持（Windows PowerShell / Unix bash）
- 异常处理

**使用示例：**
```cpp
#include "shell.h"

try {
    std::string result = shell("dir");
    std::cout << result << std::endl;
} catch (const std::exception& e) {
    std::cerr << "执行失败: " << e.what() << std::endl;
}
```

---

## 编译要求

- C++17 或更高版本
- Windows：Visual Studio 2015+ 或兼容编译器
- Linux：GCC 7+ 或 Clang 6+

## 依赖

- `../message/print.h` - 项目日志系统
- `../message/message.h` - 消息定义（可选）
- `../thread/pool.h` - 线程池（ProcessPipeUnified 使用）
- `../thread/task_token.h` - 任务令牌（ProcessPipeUnified 使用）

## 注意事项

1. **线程安全**：`ProcessPipe`、`ProcessPipeWide` 和 `ProcessPipeUnified` 的公共方法都是线程安全的
2. **缓冲区大小**：默认输出缓冲区最大 10MB，可通过 `setMaxBufferSize()` 调整
3. **进程管理**：`stop()` 会先尝试优雅退出，超时后强制终止
4. **编码问题**：使用 `ProcessPipeWide` 或 `ProcessPipeUnified`（启用 Unicode 模式）处理包含中文或特殊字符的路径
5. **资源清理**：析构函数会自动调用 `stop()`，但建议显式管理生命周期
6. **线程池**：`ProcessPipeUnified` 使用线程池管理读取任务，需要确保线程池已初始化

## 性能建议

- 频繁读写时，复用同一个 `ProcessPipe` 或 `ProcessPipeUnified` 实例
- 根据数据量调整缓冲区大小
- 使用回调函数处理持续输出，避免轮询
- 对于简单的一次性命令，使用 `shell()` 函数更简便
- `ProcessPipeUnified` 使用线程池管理读取任务，适合处理多个并发管道通信

## 许可证

本项目遵循 MIT 许可证。
