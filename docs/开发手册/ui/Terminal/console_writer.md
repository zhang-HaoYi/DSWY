# console_writer 开发手册

> 模块文件：声明 `include/UI/Terminal/console_writer.h` + 实现 `src/UI/Terminal/console_writer.cpp`
> 职责：跨平台控制台写入器，把整帧 UTF-8 数据经一次系统调用写到 stdout，绕开 iostream。
> 交叉链接：[README.md](README.md)、[canvas.md](./canvas.md)、[ansi_optimizer.md](./ansi_optimizer.md)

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

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [canvas.md](./canvas.md) | 组装整帧输出 | 经 `get_writer().write_frame(...)` 提交 |
| [ansi_optimizer.md](./ansi_optimizer.md) | 压缩帧内容 | `write_frame` 收到的是优化后的字符串 |

设计要点：

1. Win32 用 `WriteFile`，POSIX 用 `write()`，一次调用写一帧，减少画面撕裂。
2. 构造时在 Windows 上为 stdout 开启 `ENABLE_VIRTUAL_TERMINAL_PROCESSING`，让终端解释 ANSI 转义。
3. 句柄归 CRT / OS 所有，本类只借用，析构不关闭。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/console_writer.h"
```

头文件内部无相对引入。平台头：

| 平台 | 引入 | 用途 |
|---|---|---|
| `_WIN32` | `<Windows.h>`（先定 `WIN32_LEAN_AND_MEAN`、`NOMINMAX`） | 句柄、`WriteFile`、控制台模式 |
| 其他 | `<unistd.h>` | `STDOUT_FILENO`、`write()` |

标准库依赖：`<cstddef>`、`<cstdint>`、`<string>`；实现文件另用 `<cstring>`。链接目标：`mylib_ui_terminal`（`src/UI/CMakeLists.txt` 中的静态库，含 `console_writer.cpp` 与 `ansi_optimizer.cpp`，MSVC 下加 `/FS`，定义 `MYLIB_EXPORTS` 并开启隐藏可见性）。

## 3. 类型定义

### 3.1 class console_writer（私有字段）

| 字段 | 平台 | 类型 | 默认值 | 说明 |
|---|---|---|---|---|
| `handle_` | Windows | `HANDLE` | `INVALID_HANDLE_VALUE` | stdout 句柄 |
| `owns_handle_` | Windows | `bool` | `false` | 预留的归属标志，当前实现恒为 `false` |
| `fd_` | POSIX | `int` | `-1` | stdout 文件描述符 |

## 4. API 参考

```cpp
console_writer();
console_writer(const console_writer&) = delete;
console_writer& operator=(const console_writer&) = delete;
console_writer(console_writer&& other) noexcept;
console_writer& operator=(console_writer&& other) noexcept;
~console_writer();

std::ptrdiff_t write_frame(const char* data, std::size_t len);
std::ptrdiff_t write_frame(const std::string& frame);
bool is_valid() const noexcept;
```

| 参数 | 说明 |
|---|---|
| `data` / `len` | UTF-8 帧数据指针与字节数 |
| `frame` | 帧内容字符串 |

| 返回值 | 含义 |
|---|---|
| `write_frame` | 实际写入字节数；参数为空、句柄无效或系统调用失败返回 `-1` |
| `is_valid` | Windows：句柄非 `INVALID_HANDLE_VALUE` 且非空；POSIX：`fd_ >= 0` |

处理流程（`write_frame(const char*, std::size_t)`，与实现一致）：

1. `data` 为空或 `len == 0` 返回 `-1`。
2. `is_valid()` 为假返回 `-1`。
3. Windows 走 `WriteFile(handle_, data, len, &written, nullptr)`，失败返回 `-1`；POSIX 走 `write(fd_, data, len)`，返回值 `< 0` 时返回 `-1`。
4. 返回本次写入的字节数。

构造流程：Windows 下取 `GetStdHandle(STD_OUTPUT_HANDLE)`，无效则保持 `INVALID_HANDLE_VALUE`；有效时读控制台模式并打开 `ENABLE_VIRTUAL_TERMINAL_PROCESSING`，`SetConsoleMode` 失败不报错，继续以纯文本模式可用（与实现一致）。POSIX 下直接记 `STDOUT_FILENO`。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| `write_frame(nullptr, 10)` / 空串 | 返回 `-1` | 入口判空 |
| 旧 Windows 终端不支持 VT 处理 | 构造成功，`is_valid()` 为 `true`，ANSI 序列原样输出 | `SetConsoleMode` 失败被忽略 |
| 系统调用只写出部分字节 | 返回实际字节数（可能小于 `len`），不重试补写 | 实现无短写重试（与实现一致） |
| 析构 / 移动 | 不关闭 stdout；移动后源对象 `is_valid()` 为 `false` | 句柄归系统所有 |
| POSIX `write` 超过 `PIPE_BUF` | 单次写入仍发出，原子性仅对管道 `<= 4096` 字节成立 | 实现注释与实现一致 |

> ⚠️ `write_frame` 返回值可能小于帧长度。需要确认整帧落盘时检查返回值并与 `len` 比较；`canvas::render()` 当前忽略返回值，写入失败只体现为画面不动。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/console_writer.h"
#include <iostream>

int main() {
    ui::terminal::console_writer writer;
    std::cout << writer.is_valid() << "\n";

    std::ptrdiff_t n = writer.write_frame("\033[2J", 4);
    std::cout << (n == 4) << "\n";

    std::cout << (writer.write_frame(std::string{}) == -1) << "\n";
    return 0;
}
```

预期输出（在可写的 stdout 环境）：

```text
1
1
1
```

## 8. 常见问题

**为什么要绕开 `std::cout`？** `cout` 带缓冲与锁，逐格输出时开销大且容易出现半帧撕裂。本类一次系统调用写整帧，配合 [ansi_optimizer.md](./ansi_optimizer.md) 的序列去重。

**Windows 10 以下输出乱码怎么办？** 构造时开启 VT 处理失败不会报错，转义序列会原样打印。老终端要么降级为纯文本输出，要么换用支持 ANSI 的宿主。
