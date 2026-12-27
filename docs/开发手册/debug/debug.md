# debug 开发手册

> 模块文件：`include/debug/debug.hpp`（胖接口头，自身无声明无实现，仅聚合三个头文件）
> 职责：一次引入断言钩子、栈回溯、符号解析三件套；单元测试框架不在其内。
> 交叉链接：[README.md](./README.md)、[assert.md](./assert.md)、[stacktrace.md](./stacktrace.md)、[symbol.md](./symbol.md)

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

`debug.hpp` 是 debug 分支的聚合头，对应源码内 README 所称的"胖接口"。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [assert.md](./assert.md) | 断言钩子与 `DEBUG_ASSERT` | 被本头文件引入 |
| [stacktrace.md](./stacktrace.md) | 调用栈捕获与打印 | 被本头文件引入 |
| [symbol.md](./symbol.md) | 地址到符号的解析 | 被本头文件引入 |
| [test.md](./test.md) | 单元测试框架 | 不被本头文件引入，需单独 `#include <debug/test.hpp>` |

设计要点：

1. 头文件本身不定义任何类型、函数或宏，只做引入聚合，编译开销等于三个子头之和。T3 新增的 env 与 exit_io 是独立原语头，T5 新增的 crash_context 亦为独立头，均不进本聚合头。
2. 三个子头各自独立成册，单独引入任意一个也能编译，不依赖聚合头的存在。
3. 聚合范围固定为运行期调试设施；测试框架的四件套走 `test.hpp`，避免把宏族带进普通业务代码。

## 2. 引入方式与依赖

```cpp
#include <debug/debug.hpp>
```

头文件内部相对引入（全部为同目录引号引入）：

```text
debug.hpp
├── "assert.hpp"    → include/debug/assert.hpp（断言钩子与 DEBUG_ASSERT）
├── "stacktrace.hpp" → include/debug/stacktrace.hpp（调用栈快照）
└── "symbol.hpp"    → include/debug/symbol.hpp（地址符号解析）
```

标准库依赖：三个子头合计 `<vector>`、`<string>`、`<cstddef>`，本文件自身不引入标准库。链接目标：`dswy_debug`（构建细节见 [README.md §5](./README.md)）。

## 3. 类型定义

无。全部类型定义在子模块：`assert_callback` 见 [assert.md §3](./assert.md)，`stack_frame`/`stack_trace` 见 [stacktrace.md §3](./stacktrace.md)，`symbol_info` 见 [symbol.md §3](./symbol.md)。

## 4. API 参考

无自有 API。引入后可用的符号按来源列在下表，签名与语义以各模块手册为准。

| 符号 | 来源 | 详见 |
|---|---|---|
| `assert_callback` | `include/debug/assert.hpp` | [assert.md §3.1](./assert.md) |
| `set_assert_handler` | `include/debug/assert.hpp` | [assert.md §4.1](./assert.md) |
| `install_default_assert_handler` | `include/debug/assert.hpp` | [assert.md §4.1](./assert.md) |
| `debug_assertion_failed` | `include/debug/assert.hpp` | [assert.md §4.1](./assert.md) |
| `DEBUG_ASSERT` | `include/debug/assert.hpp` | [assert.md §4.2](./assert.md) |
| `stack_frame`、`stack_trace` | `include/debug/stacktrace.hpp` | [stacktrace.md §3](./stacktrace.md) |
| `print_stack_trace` | `include/debug/stacktrace.hpp` | [stacktrace.md §4.3](./stacktrace.md) |
| `detail::crash_safe_print`、`detail::crash_safe_vprintf` | `include/debug/stacktrace.hpp` | [stacktrace.md §4.4](./stacktrace.md) |
| `symbol_info`、`resolve_symbol` | `include/debug/symbol.hpp` | [symbol.md §3](./symbol.md)、[symbol.md §4](./symbol.md) |
| `dswy::debug::env_on`、`env_canonical` | `include/debug/env.hpp` | [env.md](./env.md)（独立原语，不被本头引入；`mylib::debug` 旧名由别名区转发） |
| `debug::detail::exit_write_file`、`exit_claim_once` | `include/debug/exit_io.hpp` | [exit_io.md](./exit_io.md)（独立原语，不被本头引入） |
| `CrashReport`、`CrashContextMonitor`、`build_crash_report` | `include/debug/crash_context.hpp` | [crash_context.md](./crash_context.md)（独立诊断头，不被本头引入） |

## 5. 行为详解

本文件没有条件编译分支。与构建模式相关的空实现在子模块内：

| 现象 | 发生条件 | 依据 |
|---|---|---|
| `stack_trace` 捕获 0 帧 | 定义了 `NDEBUG` | `capture_stack_frames` 在 Release 下清空返回，见 [stacktrace.md §5](./stacktrace.md) |
| `DEBUG_ASSERT` 编译为空 | 定义了 `NDEBUG` | 宏分支，见 [assert.md §5](./assert.md) |
| `debug_assertion_failed` 照常调用处理器 | 任意构建模式 | 与 `NDEBUG` 无关，见 [assert.md §5](./assert.md) |

> ⚠️ 源码内 `include/debug/README.md` 曾写"Release 下内部逻辑自动为空"（过宽），已修正为"仅 `DEBUG_ASSERT` 宏与栈捕获为空实现"，与本手册 §4 对照表一致。`set_assert_handler`、`debug_assertion_failed`、`resolve_symbol` 在 Release 构建里照常执行，以实现为准。

## 6. 旧版兼容接口

无。

## 7. 完整示例

最小示例（已编译运行）：

```cpp
#include <debug/debug.hpp>
#include <iostream>

int main() {
    // ① 安装默认断言处理器：失败时打印调用栈，然后继续执行
    debug::install_default_assert_handler();

    // ② 手动触发一次断言失败，观察处理器输出
    debug::debug_assertion_failed("ptr != nullptr", __FILE__, __LINE__, "null pointer");

    // ③ 打印当前调用栈，print_stack_trace 自身不计入，[0] 是 main
    debug::print_stack_trace(0);
    std::cout << "continue\n";
    return 0;
}
```

预期输出（Debug 构建，栈帧内容随编译器与构建配置变化）：

```text
[ASSERT] null pointer (ptr != nullptr)
         at main.cpp:9
[STACKTRACE]
  [0] main
         (main.cpp:10)
  ...
continue
```

栈帧内容随构建环境变化：未加载调试符号时逐帧退化为裸地址（[stacktrace.md §4.2](./stacktrace.md)）。Release 构建（定义 `NDEBUG`）下第 ③ 步无任何输出，`continue` 照常打印。

## 8. 常见问题

**什么时候用 `debug.hpp`，什么时候用子头？** 只用断言就引 `assert.hpp`，只要栈回溯就引 `stacktrace.hpp`。三个都要或者写调试入口代码时引 `debug.hpp`。注意 `debug.hpp` 不带测试框架。

**引了 `debug.hpp` 能直接写 `DEBUG_TEST` 吗？** 不能。`DEBUG_TEST` 在 `debug/test/test_case.h`，走 `#include <debug/test.hpp>`，见 [test.md §2](./test.md)。
