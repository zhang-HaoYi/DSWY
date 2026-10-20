# stacktrace 开发手册

> 模块文件：`include/debug/stacktrace.hpp`（声明）+ `src/debug/stacktrace.cpp`、`src/debug/stacktrace_win.cpp`、`src/debug/stacktrace_posix.cpp`（实现）
> 职责：调用栈捕获与格式化输出，以及断言、信号处理器可用的崩溃安全 stderr 输出。
> 交叉链接：[README.md](./README.md)、[debug.md](./debug.md)、[assert.md](./assert.md)、[symbol.md](./symbol.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

本模块覆盖调用栈的捕获、格式化与打印，另外把不依赖堆分配的输出工具 `detail::crash_safe_*` 放在这里。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [symbol.md](./symbol.md) | 地址到符号的解析 | `to_string()` 逐帧调用 `resolve_symbol` |
| [assert.md](./assert.md) | 断言处理器 | 默认处理器用 `stack_trace(2).print()` 输出失败现场 |

设计要点：

1. 构造时捕获，只记原始地址；符号解析推迟到 `to_string()` / `print()`，不解析就不付成本。
2. 平台捕获函数 `capture_stack_frames` 是内部接口，在 `stacktrace.cpp` 声明、由 `stacktrace_win.cpp` 或 `stacktrace_posix.cpp` 实现，头文件不暴露。
3. `detail::crash_safe_print` 直写 `stderr` 句柄，不做堆分配、不加锁，供断言等危险上下文使用。

## 2. 引入方式与依赖

```cpp
#include <debug/stacktrace.hpp>
```

头文件内部相对引入：

```text
stacktrace.hpp
├── <vector>   → std::vector<stack_frame>
├── <string>   → std::string
└── <cstddef>  → std::size_t
```

实现文件的引入：

```text
src/debug/stacktrace.cpp
├── <debug/stacktrace.hpp> / <debug/symbol.hpp> → 模块声明与符号解析
├── <cstdio> / <cstdarg> / <cstring> → 格式化与 stderr 输出
└── <windows.h> → 仅 _WIN32：WriteFile、STD_ERROR_HANDLE

src/debug/stacktrace_win.cpp   → <windows.h>、CaptureStackBackTrace
src/debug/stacktrace_posix.cpp → <execinfo.h>（backtrace）、<cstring>
```

标准库依赖：`<vector>`、`<string>`、`<cstddef>`、`<cstdio>`、`<cstdarg>`、`<cstring>`。平台依赖：Windows 用 `kernel32` 的 `CaptureStackBackTrace` 与 `WriteFile`；Linux、macOS 用 `backtrace()`（`<execinfo.h>`，随 libc 提供）。链接目标 `mylib_debug`，POSIX 侧的 `dl` 由 `symbol_posix.cpp` 使用、CMake 统一链接。

## 3. 类型定义

### 3.1 struct stack_frame

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `address` | `void*` | `nullptr` | 帧的返回地址，捕获阶段唯一填充的字段 |
| `function_name` | `std::string` | 空 | 捕获阶段不填，见下方提醒 |
| `file_name` | `std::string` | 空 | 同上 |
| `line` | `unsigned` | `0` | 同上 |

> ⚠️ `frames()` 返回的 `function_name`、`file_name`、`line` 始终是默认值。捕获只写 `address`，`to_string()` 解析符号时用的是局部 `symbol_info`，不回填帧结构。要拿到符号信息，用 `to_string()` 或自己调 `resolve_symbol(frame.address, info)`（与实现一致）。

### 3.2 class stack_trace

```cpp
class stack_trace {
public:
    explicit stack_trace(int skip_frames = 0, int max_frames = 62);
    const std::vector<stack_frame>& frames() const noexcept;
    std::string to_string() const;
    void print() const;
private:
    std::vector<stack_frame> m_frames;
};
```

| 成员 | 说明 |
|---|---|
| `m_frames` | 构造时由 `capture_stack_frames` 填充的地址列表 |

## 4. API 参考

### 4.1 构造与访问

```cpp
explicit stack_trace(int skip_frames = 0, int max_frames = 62);
const std::vector<stack_frame>& frames() const noexcept;
```

| 参数 | 说明 |
|---|---|
| `skip_frames` | 在捕获函数自身之外再跳过的栈帧数，语义见 §5.1 |
| `max_frames` | 最大捕获帧数，平台上限见 §5.2 |
| `frames()` | 返回内部帧列表的常引用，只含 `address`（见 §3.1） |

处理流程（构造函数，与实现一致）：调用 `capture_stack_frames(m_frames, skip_frames, max_frames)`，其余字段不动。

### 4.2 格式化与打印

```cpp
std::string to_string() const;
void print() const;
```

`to_string()` 逐帧调用 `resolve_symbol` 后按三种格式之一输出（格式与实现一致）：

| 帧的解析结果 | 行格式 | 函数名占位 |
|---|---|---|
| `file_name` 非空 | `  [i] 函数名\n         (文件:行)\n` | 函数名为空时写 `??` |
| 仅 `function_name` 非空 | `  [i] 函数名\n` | |
| 两者都空 | `  [i] 地址\n`（`%p`） | |

行内缓冲为 256 字节，超长的函数名或路径被 `snprintf` 截断。帧列表为空时返回空串。

`print()` 把 `to_string()` 的结果写 `stderr`（`fprintf` 加 `fflush`）；结果为空时什么都不写。

### 4.3 便利函数

```cpp
void print_stack_trace(int skip_frames = 0);
```

构造 `stack_trace(skip_frames + 1)` 并 `print()`，比直接构造多跳一帧以隐藏自身。

### 4.4 崩溃安全输出（namespace detail）

```cpp
void crash_safe_print(const char* msg);
void crash_safe_vprintf(const char* fmt, ...);
```

| API | 参数 | 行为 |
|---|---|---|
| `crash_safe_print` | `msg`，`nullptr` 直接返回 | Windows 用 `WriteFile(STD_ERROR_HANDLE)`，POSIX 用 `::write(STDERR_FILENO)`，不分配不加锁 |
| `crash_safe_vprintf` | `fmt` 与可变参数 | 格式化进 4096 字节栈缓冲（`vsnprintf`，超长截断到 4095 字节）后转调 `crash_safe_print` |

## 5. 行为详解

### 5.1 skip_frames 语义

捕获函数自身的帧总是被跳过（实现里加 1），`skip_frames` 在此之上继续上移。对照（与实现一致）：

| 调用 | `[0]` 帧是谁 |
|---|---|
| `stack_trace t(0);` | 构造 `stack_trace` 的那一帧 |
| `stack_trace t(1);` | 构造点的调用者 |
| `print_stack_trace(0);` | `print_stack_trace` 的调用者 |
| `print_stack_trace(2);` | 调用者再往上两帧 |

`skip_frames + 1` 大于实际捕获到的帧数时（仅 POSIX 分支显式判断），帧列表清空，`to_string()` 返回空串。

### 5.2 平台捕获差异

| 平台 | 后端 | 帧数组上限 | `max_frames` 超上限时 | 其他 |
|---|---|---|---|---|
| Windows（MSVC、MinGW） | `CaptureStackBackTrace` | 64 | 截到 64 | 捕获阶段不做符号解析 |
| Linux、macOS | `backtrace()` | 128 | 截到 128 | `count <= 0` 或跳帧越界时清空返回 |

| 构建模式 | 捕获行为 |
|---|---|
| 未定义 `NDEBUG`（Debug） | 真实捕获 |
| 定义 `NDEBUG`（Release） | 空实现，`m_frames` 清空，`to_string()` 返回空串，`print()` 无输出 |

### 5.3 并发与内存

| 项目 | 行为 |
|---|---|
| 同一 `stack_trace` 对象跨线程读 | `frames()`、`to_string()` 是只读操作，对象自身无共享状态 |
| `to_string()` 的分配 | 每帧构造 `symbol_info`，结果串预 `reserve(512)` 后追加 |
| `print()` | 走 `std::fprintf`，stdio 内部有锁 |
| `detail::crash_safe_*` | 无堆分配、无锁，Windows 写句柄、POSIX 写文件描述符 |

> ⚠️ Release 构建下栈回溯整体失效（§5.2），断言默认处理器的 `[STACKTRACE]` 段会是空的。要保留栈信息，用 Debug 构建，或者在 Release 下改用 [symbol.md](./symbol.md) 直接解析自己记录的地址。

> 💡 `max_frames` 默认 62。写崩溃报告时把 `max_frames` 和 `skip_frames` 一起显式传，读者才知道打印几层、从哪层起。

## 6. 旧版兼容接口

无。

## 7. 完整示例

打印调用栈（已编译运行）：

```cpp
#include <debug/stacktrace.hpp>

void level2() {
    debug::print_stack_trace(1);   // ① 跳过 level2，从 level1 开始
}

void level1() { level2(); }

int main() {
    level1();                      // ② 三层调用链
    return 0;
}
```

预期输出（Debug 构建；函数名需调试符号支持，未加载符号时逐帧打印地址）：

```text
  [0] level1
         (main.cpp:8)
  [1] main
         (main.cpp:11)
```

格式化后再加工（已编译运行）：

```cpp
#include <debug/stacktrace.hpp>
#include <debug/symbol.hpp>
#include <iostream>

int main() {
    // ① 捕获，跳过 main 自身
    debug::stack_trace trace(1);

    // ② 输出整段文本
    std::cout << trace.to_string();

    // ③ 只要第一帧的函数名，自己解析
    if (!trace.frames().empty()) {
        debug::symbol_info info;
        if (debug::resolve_symbol(trace.frames()[0].address, info)) {
            std::cout << "top: " << info.function_name << "\n";
        }
    }
    return 0;
}
```

预期输出（Debug 构建，示意）：

```text
  [0] __libc_start_main
         (/lib/x86_64-linux-gnu/libc.so.6:0)
top: __libc_start_main
```

## 8. 常见问题

**`frames()` 拿到了地址，函数名为什么是空的？** 捕获阶段只记地址，帧结构里的符号字段从不填充，见 §3.1。要么用 `to_string()`，要么自己 `resolve_symbol(frame.address, info)`。

**栈打印出来是空的？** 两种可能：定义了 `NDEBUG`，捕获在 Release 下是空实现；或者 `skip_frames` 比实际帧数还大，POSIX 分支直接清空。Debug 构建下传 `skip_frames = 0` 先验证。

**`crash_safe_vprintf` 能安全地用在信号处理器里吗？** 它自身不分配堆、不加锁，路径上只有 `vsnprintf` 与内核写调用。但格式化参数里的 `std::string::c_str()` 指向的内容可能已被破坏，参数准备仍要遵守信号安全约束。
