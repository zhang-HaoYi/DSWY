# format_engine 模块手册

> 模块文件：`src/message/format_engine.cpp`（纯实现文件，无同名头文件；对外声明在 `include/message/fmt/message_fmt.h`）
> 职责：内置占位符（`{EXE_PATH}` 等）的注册表管理与替换实现，即格式化的"阶段 1"。
> 相关：[README.md](./README.md) · [fmt/message_fmt.md](./fmt/message_fmt.md)（声明与阶段 2 的 `{}` 格式化）· [print.md](./print.md)（`{EXE_PATH}` 依赖 `MES::detail::get_executable_path`）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

- 职责边界：只做"占位符 → 实际值"的全局注册与字符串替换；`{}` 位置参数格式化在 [fmt/message_fmt.md](./fmt/message_fmt.md)（头文件内模板）。
- 设计要点：
  1. 注册表是进程级 `std::map<std::string, PlaceholderResolver>`（函数内静态），`register_placeholder` / `replace_placeholders` 用同一把互斥锁。
  2. 内置占位符通过 `ensure_initialized()` 的静态一次性 lambda 注册，首次 `replace_placeholders` 时惰性完成。
  3. 替换是全量扫描循环：找到 `{NAME}` 就求值并替换，从替换结果之后继续（值里再含同名占位符不会无限展开）。

## 2. 引入方式与依赖

```cpp
// 本模块无头文件；需要 API 时引声明头：
#include "message/fmt/message_fmt.h"
```

实现文件引入：`message/fmt/message_fmt.h`、`message/print.hpp`、`<mutex>/<chrono>/<ctime>/<filesystem>`；平台头 Windows `<windows.h>/<versionhelpers.h>`、macOS `<unistd.h>/<mach-o/dyld.h>/<pthread.h>/<climits>`、Linux `<unistd.h>/<sys/utsname.h>/<sys/syscall.h>/<climits>`。参与 `message` 库构建（`src/message/CMakeLists.txt` SOURCES）。

## 3. API 参考

声明（逐字见 [fmt/message_fmt.md §4.1](./fmt/message_fmt.md)），本文件给出实现行为：

### 3.1 `register_placeholder`

```cpp
void MES::fmt::register_placeholder(const std::string& name, PlaceholderResolver resolver);
```

| 参数 | 说明 |
|---|---|
| `name` | 占位符名（不含花括号，如 `"MY_VAR"`） |
| `resolver` | `std::function<std::string()>`，每次替换时调用求值 |

流程：加锁 → `get_resolver_map()[name] = std::move(resolver)`（同名**覆盖**旧注册）。

### 3.2 `get_placeholders`

```cpp
const std::map<std::string, PlaceholderResolver>& MES::fmt::get_placeholders();
```

返回注册表的**只读引用**；⚠️ 不加锁、返回引用，与并发注册存在竞态，仅供调试/枚举。

### 3.3 `replace_placeholders`

```cpp
std::string MES::fmt::replace_placeholders(const std::string& input);
```

流程（与实现一致）：
1. `ensure_initialized()` 注册内置占位符（一次性）。
2. 加锁，对注册表逐项构造 `"{" + name + "}"`，在结果串中循环 `find`/`replace`，替换后从 `pos += value.length()` 继续。
3. 未注册的 `{XXX}` **原样保留**。

### 3.4 内置占位符（`ensure_initialized` 注册）

| 占位符 | 值 | 平台实现 |
|---|---|---|
| `{EXE_PATH}` | 可执行文件**所在目录**（绝对路径；取不到则空串） | `MES::detail::get_executable_path().parent_path()` |
| `{SYSTEM_TYPE}` | `"Windows 10+"`/`"Windows"`；Linux/macOS 为 `uts.sysname + " " + uts.release`；其他 `"Unknown"` | Windows `IsWindows10OrGreater`，POSIX `uname` |
| `{DATE}` | `YYYY-MM-DD`（本地时间） | `strftime("%Y-%m-%d")` |
| `{TIME}` | `HH:MM:SS`（本地时间） | `strftime("%H:%M:%S")` |
| `{TIMESTAMP}` | `YYYY-MM-DD HH:MM:SS`（本地时间） | `strftime` |
| `{PID}` | 进程 ID | Windows `GetCurrentProcessId` / POSIX `getpid` |
| `{TID}` | 线程 ID | Windows `GetCurrentThreadId` / macOS `pthread_threadid_np` / Linux `syscall(SYS_gettid)` |

## 4. 行为详解

| 事项 | 事实 |
|---|---|
| 求值时机 | 每次替换命中时**现场调用** resolver（`{DATE}` 等取当次时间） |
| 同名覆盖 | `register_placeholder("DATE", …)` 会覆盖内置解析器 |
| 未识别占位符 | 原样保留（如 `{NOT_EXIST}` 不报错） |
| `{}` 与 `{NAME}` 混排 | 本模块只动 `{NAME}`；`{}` 留给阶段 2 的 `format()` 处理 |
| 线程安全 | 注册与替换互斥；resolver 内部的线程安全由提供方负责 |

## 5. 完整示例

```cpp
#include "message/fmt/message_fmt.h"
#include <iostream>

int main() {
    // ① 自定义占位符
    MES::fmt::register_placeholder("BUILD", []() { return std::string("v1.2.3"); });

    // ② 阶段 1：内置 + 自定义占位符替换
    std::string s = MES::fmt::replace_placeholders("{BUILD} @ {TIMESTAMP} exe={EXE_PATH}");
    std::cout << s << "\n";

    // ③ 两阶段：占位符 + {} 参数
    std::cout << MES::fmt::format_with_placeholders("{BUILD} n={}", 42) << "\n";
}
```

预期输出（时间/路径随环境变化）：

```text
v1.2.3 @ 2026-12-24 10:00:00 exe=C:\app\bin
v1.2.3 n=42
```

## 6. 常见问题

**`{EXE_PATH}` 为什么是空的？**
结论：`MES::detail::get_executable_path()` 返回空路径时 resolver 返回空串（不报错）。Windows 取 `GetModuleFileNameW`，Linux 取 `readlink("/proc/self/exe")`，宿主环境取不到（部分沙箱/插件宿主）就是空。
