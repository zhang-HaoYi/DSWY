# symbol 开发手册

> 模块文件：`include/debug/symbol.hpp`（声明）+ `src/debug/symbol.cpp`（平台分发桩）、`src/debug/symbol_win.cpp`、`src/debug/symbol_posix.cpp`（实现）
> 职责：把栈帧地址解析为函数名、文件名、行号。
> 交叉链接：[README.md](./README.md)、[debug.md](./debug.md)、[stacktrace.md](./stacktrace.md)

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

本模块只有一个入口 `resolve_symbol`，按编译平台切换两套实现。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [stacktrace.md](./stacktrace.md) | 栈帧捕获与格式化 | `stack_trace::to_string()` 逐帧调用本模块 |
| [test/test_assertions.md](./test/test_assertions.md) | 失败现场堆栈 | 失败消息里的栈文本经本模块解析 |

设计要点：

1. Windows 实现基于 `dbghelp`，符号引擎（`SymInitialize`）只初始化一次，之后每次调用复用。
2. POSIX 实现基于 `dladdr`，函数名经 `__cxa_demangle` 还原成人可读形式，失败则保留原始符号。
3. 部分字段解析成功也算成功（Windows 返回 `sym_ok || line_ok`），调用方按字段判空使用。

## 2. 引入方式与依赖

```cpp
#include <debug/symbol.hpp>
```

头文件内部相对引入：

```text
symbol.hpp
├── <string>  → std::string
└── <cstddef> → std::size_t 相关
```

实现文件的引入：

```text
src/debug/symbol.cpp        → 空桩（注释标明平台分发，仅用于 CMake 统一源文件列表）
src/debug/symbol_win.cpp    → <windows.h>、<dbghelp.h>，另有 pragma comment(lib, "dbghelp.lib")
src/debug/symbol_posix.cpp  → <dlfcn.h>、<cxxabi.h>、<cstdlib>、<cstring>、<algorithm>
```

链接目标 `mylib_debug`。Windows 需要 `dbghelp`（CMake 显式链接，MSVC 另有 pragma 注释）；POSIX 需要 `dl`（CMake 用 `${CMAKE_DL_LIBS}`）。`__cxa_demangle` 来自 C++ 运行库（libstdc++ 或 libc++）。

## 3. 类型定义

### 3.1 struct symbol_info

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `function_name` | `std::string` | 空 | 函数名，POSIX 下已 demangle |
| `file_name` | `std::string` | 空 | Windows 是源文件路径；POSIX 是共享库路径，见 §5.3 |
| `line` | `unsigned` | `0` | 行号，POSIX 下恒为 `0` |

## 4. API 参考

### 4.1 resolve_symbol

```cpp
bool resolve_symbol(void* address, symbol_info& info);
```

| 参数 | 说明 |
|---|---|
| `address` | 待解析的代码地址，通常取 `stack_frame::address` |
| `info` | 输出参数，只覆盖解析成功的字段，未成功的字段保留原值 |

返回值：`true` 表示解析成功（至少一项有用信息），`false` 表示失败。各平台的失败点见 §5.2。

处理流程（Windows，`symbol_win.cpp`，与实现一致）：

1. `ensure_symbol_engine()`：首次调用时设 `SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES)` 并 `SymInitialize(GetCurrentProcess(), NULL, TRUE)`，结果缓存；初始化失败直接返回 `false`。
2. `SymFromAddr` 解析函数名，成功则写 `info.function_name`（`MaxNameLen` 255，超出截断）。
3. `SymGetLineFromAddr64` 解析源码位置，成功则写 `info.file_name` 与 `info.line`。
4. 返回 `sym_ok || line_ok`。

处理流程（POSIX，`symbol_posix.cpp`，与实现一致）：

1. `address` 为空返回 `false`。
2. `dladdr` 失败返回 `false`。
3. `dli_sname` 非空时经 `__cxa_demangle` 还原函数名，失败就写原始 `dli_sname`。
4. `dli_fname` 非空时写 `info.file_name`。
5. `info.line` 置 `0`（`dladdr` 不提供行号），返回 `true`。

## 5. 行为详解

### 5.1 返回值与填充对照

| 平台 | 场景 | 返回 | `info` 填充情况 |
|---|---|---|---|
| Windows | 符号引擎初始化失败 | `false` | 不动 |
| Windows | 只有函数名 | `true` | 仅 `function_name` |
| Windows | 只有源码位置 | `true` | 仅 `file_name`、`line` |
| Windows | 两者都有 | `true` | 全部字段 |
| POSIX | `address == nullptr` | `false` | 不动 |
| POSIX | `dladdr` 失败 | `false` | 不动 |
| POSIX | `dladdr` 成功但无符号名 | `true` | 仅 `file_name`（模块路径） |
| POSIX | 正常 | `true` | `function_name`、`file_name`，`line = 0` |

### 5.2 字段语义的平台差异

| 字段 | Windows（dbghelp） | POSIX（dladdr） |
|---|---|---|
| `function_name` | 修饰名已按 `SYMOPT_UNDNAME` 还原 | `__cxa_demangle` 还原，失败用原始符号 |
| `file_name` | 源文件路径（需 PDB） | 所属共享库或可执行文件路径 |
| `line` | 源码行号（需 PDB 且加载行信息） | 恒 `0` |

### 5.3 并发与内存

| 项目 | 行为 |
|---|---|
| Windows 符号引擎初始化 | 静态布尔标志加一次性初始化，多线程首次并发调用存在竞态（与实现一致） |
| 每次调用的分配 | `info` 的字符串赋值可能分配堆；Windows 侧符号缓冲是 256 字节栈上数组加 `SYMBOL_INFO` |
| 跨线程调用 | 除首次初始化外，`SymFromAddr`、`dladdr` 自身可并发使用 |

> ⚠️ POSIX 的 `info.file_name` 是 `dl_fname`，也就是 `libfoo.so` 这类模块路径，不是源文件路径。要拿源文件行号，POSIX 侧需另接 `addr2line` 或 `libbfd`，当前实现没有（源码注释里的扩展点）。

> ⚠️ 返回 `true` 不代表三个字段都有效。按字段判空使用，别假设有行号。

> ⚠️ Windows 想要 `file_name` 与 `line`，构建时必须生成 PDB（`/Zi` 或 `/Z7` 加链接器调试信息），否则只剩函数名。

## 6. 旧版兼容接口

无。

## 7. 完整示例

解析栈顶地址（已编译运行）：

```cpp
#include <debug/stacktrace.hpp>
#include <debug/symbol.hpp>
#include <iostream>

int main() {
    // ① 捕获一帧，跳过 main
    debug::stack_trace trace(1);

    // ② 取原始地址
    if (trace.frames().empty()) {
        std::cout << "no frame\n";
        return 0;
    }

    // ③ 解析并输出
    debug::symbol_info info;
    if (debug::resolve_symbol(trace.frames()[0].address, info)) {
        std::cout << "fn=" << info.function_name
                  << " file=" << info.file_name
                  << " line=" << info.line << "\n";
    } else {
        std::cout << "resolve failed\n";
    }
    return 0;
}
```

预期输出（带调试符号的构建示意，POSIX 侧 `line` 恒为 0；无符号构建实测走 `resolve failed` 分支）：

```text
fn=main file=/usr/bin/app line=0
```

错误处理范式：解析失败时回退到裸地址。

```cpp
void print_frame(const debug::stack_frame& f) {
    debug::symbol_info info;
    if (!debug::resolve_symbol(f.address, info)) {
        std::cout << f.address << " (unresolved)\n";
        return;
    }
    std::cout << (info.function_name.empty() ? "??" : info.function_name);
    if (!info.file_name.empty()) {
        std::cout << " @ " << info.file_name << ":" << info.line;
    }
    std::cout << "\n";
}
```

## 8. 常见问题

**为什么 POSIX 下行号全是 0？** `dladdr` 本身不提供行号，实现里显式写 `info.line = 0`。这是现状而不是解析失败，见 §5.2。

**Windows 下函数名有了，文件和行号没有？** 符号来自导出表或延迟加载，行信息需要 PDB。确认构建产出 PDB 并与二进制放在一起。

**demangle 失败会报错吗？** 不会。`__cxa_demangle` 返回空指针时直接用原始符号名，`resolve_symbol` 仍返回成功（只要 `dladdr` 成功）。
