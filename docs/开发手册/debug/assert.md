# assert 开发手册

> 模块文件：`include/debug/assert.hpp`（声明）+ `src/debug/assert.cpp`（实现）
> 职责：断言处理器注册与拦截、手动触发断言失败、`DEBUG_ASSERT` 便捷宏。
> 交叉链接：[README.md](./README.md)、[debug.md](./debug.md)、[stacktrace.md](./stacktrace.md)、[test/test_assertions.md](./test/test_assertions.md)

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

本模块只管一件事：断言失败后由谁来处理。处理器签名统一为 `assert_callback`，返回 `true` 继续执行，返回 `false` 中断进程。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [stacktrace.md](./stacktrace.md) | 调用栈打印 | 默认处理器用 `stack_trace` 输出失败现场 |
| [test/test_assertions.md](./test/test_assertions.md) | 测试断言宏族 | `DEBUG_EXPECT_DEATH` 临时替换本模块的处理器做死亡判定 |

设计要点：

1. 处理器是全局单指针 `s_handler`，注册、替换、卸载都走 `set_assert_handler`，返回旧指针支持链式恢复。
2. `debug_assertion_failed` 与处理器是否存在、是否 Release 构建无关，只要调用就走处理器；`DEBUG_ASSERT` 宏才受 `NDEBUG` 控制。
3. 默认处理器的输出走 `detail::crash_safe_vprintf`，断言现场不依赖 `iostream` 一类可能已损坏的设施。

## 2. 引入方式与依赖

```cpp
#include <debug/assert.hpp>
```

头文件内部无引入。实现文件的引入：

```text
src/debug/assert.cpp
├── <debug/assert.hpp>    → include/debug/assert.hpp（本模块声明）
├── <debug/stacktrace.hpp> → include/debug/stacktrace.hpp（默认处理器打印栈）
├── <cstdio> / <cstdlib> / <cstring> → CRT 文本解析（strstr、atoi）
└── <windows.h>           → 仅 _WIN32：MSVC CRT 报告钩子所需
```

链接目标：`mylib_debug`。MSVC 下 `set_assert_handler` 还依赖 Debug CRT 的 `_CrtSetReportHook2`（`<cstdlib>` 提供）。

## 3. 类型定义

### 3.1 assert_callback（函数类型）

```cpp
using assert_callback = bool(const char* expression,
                              const char* file,
                              int         line,
                              const char* message);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `expression` | `const char*` | 断言表达式文本，可能为空串或 `nullptr` |
| `file` | `const char*` | 源文件名，通常 `__FILE__`，可能为 `nullptr` |
| `line` | `int` | 行号，通常 `__LINE__` |
| `message` | `const char*` | 附加描述，可为 `nullptr` |

返回值：`true` 继续执行；`false` 触发中断，方式见 §5。

## 4. API 参考

### 4.1 处理器管理与触发

```cpp
assert_callback* set_assert_handler(assert_callback* handler);

void install_default_assert_handler();

void debug_assertion_failed(const char* expression,
                            const char* file,
                            int         line,
                            const char* message = nullptr);
```

| API | 参数 | 返回 / 效果 |
|---|---|---|
| `set_assert_handler` | `handler`：新处理器，`nullptr` 表示卸载 | 返回被替换的旧处理器；同时保存为当前处理器 |
| `install_default_assert_handler` | 无 | 等价于 `set_assert_handler(default_handler)`，默认处理器行为见 §5.1 |
| `debug_assertion_failed` | 四个字段直接透传给当前处理器，`message` 默认 `nullptr` | 无返回值；处理器返回 `false` 时按 §5.2 中断 |

处理流程（`debug_assertion_failed`，与实现一致）：

1. 读取全局 `s_handler`，非空则调用它，得到 `cont`；未注册处理器时 `cont` 保持 `true`。
2. `cont` 为假时中断：`_MSC_VER` 下执行 `__debugbreak()`，其余平台执行 `std::abort()`。
3. `cont` 为真时函数返回，调用方继续执行。

处理流程（`set_assert_handler`，与实现一致）：

1. 保存旧指针 `s_handler`，把全局指针换成 `handler`。
2. 非 `NDEBUG` 且 `_MSC_VER` 时，调用 `_CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, msvc_hook)` 注册 CRT 报告钩子（每次调用都会再注册一次）。
3. 返回旧指针。

> 💡 替换处理器后想恢复原状，用返回值原样传回：`auto* old = debug::set_assert_handler(mine); /* ... */ debug::set_assert_handler(old);`。`DEBUG_EXPECT_DEATH` 内部就是这么做的。

### 4.2 DEBUG_ASSERT 宏

```cpp
#ifndef NDEBUG
#define DEBUG_ASSERT(expr, msg) \
    do { \
        if (!(expr)) { \
            ::debug::debug_assertion_failed(#expr, __FILE__, __LINE__, msg); \
        } \
    } while (false)
#else
#define DEBUG_ASSERT(expr, msg) ((void)0)
#endif
```

| 参数 | 说明 |
|---|---|
| `expr` | 被检查的表达式，失败时以字符串字面量 `#expr` 传给处理器 |
| `msg` | 直接透传给 `debug_assertion_failed` 的 `message`，可传 `nullptr` 或字符串 |

展开行为：`NDEBUG` 未定义时，`expr` 为假则触发断言失败；定义了 `NDEBUG` 时整条语句编译为 `((void)0)`，`expr` 与 `msg` 都不求值。宏体是 `do { ... } while (false)`，可安全用在 `if` 分支后。

## 5. 行为详解

### 5.1 默认处理器输出格式

`install_default_assert_handler` 注册的处理器按下列顺序写 `stderr`（全部走 `detail::crash_safe_vprintf`，格式与实现一致）：

| 步骤 | 输出 | 条件 |
|---|---|---|
| 1 | `[ASSERT] ` 加 `message` | `message` 为 `nullptr` 时输出 `assertion failed` |
| 2 | ` (` 加 `expression` 加 `)` | `expression` 非空且首字符非 `'\0'` |
| 3 | 换行缩进 `         at ` 加 `file:` 加 `line` | `file` 非 `nullptr` |
| 4 | `\n[STACKTRACE]\n` | 总是 |
| 5 | `stack_trace(2).print()` 的结果 | Debug 构建有内容；Release 构建为空 |

默认处理器最后返回 `true`，断言失败后程序继续执行。

### 5.2 各触发路径对照

| 触发路径 | 构建模式 | 是否进处理器 | 处理器返回 `false` 时 |
|---|---|---|---|
| `DEBUG_ASSERT(expr, msg)` | 未定义 `NDEBUG` | 是 | MSVC `__debugbreak()`，其他 `std::abort()` |
| `DEBUG_ASSERT(expr, msg)` | 定义 `NDEBUG` | 不编译，无任何行为 | 不适用 |
| `debug_assertion_failed(...)` | 任意 | 是（已注册时） | 同上 |
| MSVC `assert()`（CRT `_CRT_ASSERT`） | 未定义 `NDEBUG` | 是，见 §5.3 | `*returnValue = 1`，按 CRT 约定终止 |
| POSIX `assert()` | 任意 | 否 | 不适用 |
| 未注册处理器时手动触发 | 任意 | 否，函数直接返回 | 不中断 |

### 5.3 MSVC CRT 拦截细节

`msvc_hook` 只处理 `_CRT_ASSERT` 报告，其余类型置 `*returnValue = 0` 并返回 `TRUE`。命中时从 CRT 消息文本里按分隔符提取字段（解析规则与实现一致）：

| 字段 | 解析方式 | 解析失败时的取值 |
|---|---|---|
| `expression` | `failed: ` 之后到行尾 | 空串 |
| `file` | `\nFile: ` 之后 | 空串 |
| `line` | `\nLine: ` 之后按 `atoi` 取整 | `0` |
| `message` | `\n\n` 之后的正文，非空才替换 | 原始 CRT 消息全文 |

提取后调用当前处理器，`*returnValue = cont ? 0 : 1`，并返回 `TRUE` 阻止 CRT 弹默认对话框。POSIX 侧的 `__assert_fail` 拦截在实现里是留白的扩展点，现状不拦截。

### 5.4 并发与内存行为

| 项目 | 行为 |
|---|---|
| `s_handler` 的读写 | 普通全局指针，无锁无原子（与实现一致） |
| 处理器上下文 | 任意线程触发就调用注册的函数，处理器内部的线程安全由实现者负责 |
| 堆分配 | `debug_assertion_failed` 本身不分配；默认处理器在打印栈时会分配（`stack_trace` 内部） |

> ⚠️ 没注册处理器就调 `debug_assertion_failed`，什么都不会发生：不打印、不中断。要断言语义生效，先 `install_default_assert_handler()` 或注册自己的处理器。

> ⚠️ Release 构建（定义 `NDEBUG`）下 `DEBUG_ASSERT` 整体消失，但 `debug_assertion_failed` 和 `set_assert_handler` 照常工作。想让检查在 Release 下保留，直接调 `debug_assertion_failed`，不要依赖宏。

> ⚠️ `DEBUG_ASSERT` 的 `msg` 是原样透传的裸指针。传局部缓冲区时，处理器必须在本次调用内用完；默认处理器立即打印，不保留指针。

## 6. 旧版兼容接口

无。

## 7. 完整示例

典型用法（已编译运行）：

```cpp
#include <debug/assert.hpp>
#include <cstdio>

// ① 自定义处理器：只报告，不中断
bool report_only(const char* expr, const char* file, int line, const char* msg) {
    std::printf("[custom] %s (%s) at %s:%d\n",
                msg ? msg : "-", expr ? expr : "-", file ? file : "?", line);
    return true;
}

int main() {
    // ② 注册处理器，保存旧指针备用
    auto* old = debug::set_assert_handler(report_only);

    int* p = nullptr;
    DEBUG_ASSERT(p != nullptr, "pointer must be valid");   // 触发一次

    // ③ 恢复现场
    debug::set_assert_handler(old);
    std::printf("done\n");
    return 0;
}
```

预期输出：

```text
[custom] pointer must be valid (p != nullptr) at main.cpp:18
done
```

错误处理范式：用返回值中断进程。

```cpp
bool strict_handler(const char* expr, const char* file, int line, const char*) {
    std::fprintf(stderr, "fatal: %s at %s:%d\n", expr, file, line);
    return false;   // debug_assertion_failed 将执行 __debugbreak() 或 abort()
}

int main() {
    debug::set_assert_handler(strict_handler);
    debug::debug_assertion_failed("state == ready", __FILE__, __LINE__);
    return 0;   // 走不到这里
}
```

## 8. 常见问题

**Release 版里 `DEBUG_ASSERT` 一行都不执行，怎么保留检查？** `DEBUG_ASSERT` 在 `NDEBUG` 下编译为空。把必须保留的检查改成显式调用：

```cpp
if (!ok) {
    debug::debug_assertion_failed("ok", __FILE__, __LINE__, "check kept in release");
}
```

**Linux 上标准 `assert()` 没走我的处理器？** POSIX 的 `__assert_fail` 拦截在 `src/debug/assert.cpp` 里是留白的扩展点，标准 `assert()` 不经过本框架。用 `DEBUG_ASSERT` 或手动调 `debug_assertion_failed`。

**两个处理器怎么共存？** 全局只有一个槽位。后注册的顶掉先前的，`set_assert_handler` 返回旧指针用于恢复，链式结构见 §4.1 的提示。
