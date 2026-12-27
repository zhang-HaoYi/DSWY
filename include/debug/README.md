# Debug 调试模块

## 模块概述

debug 模块提供跨编译器的调试工具集：断言钩子框架、栈回溯捕获、符号解析与崩溃安全输出。设计遵循**无条件 API / Debug 下零开销**原则——头文件完整暴露；Release（`NDEBUG`）下仅 `DEBUG_ASSERT` 宏与栈捕获为空实现，其余 API（`debug_assertion_failed`、`resolve_symbol`、测试断言宏等）照常工作。

### 主要功能

- **断言框架**：跨编译器的 `assert` 拦截 / 自定义断言处理器，`debug_assertion_failed()` 手动触发
- **栈回溯**：`stack_trace` 类捕获调用栈快照，`print_stack_trace()` 单行打印
- **符号解析**：`resolve_symbol()` 将地址解析为函数名 / 源文件 / 行号
- **崩溃安全输出**：raw `write` 底层输出，不依赖堆分配，适用于断言 / 信号处理器

### 支持编译器

| 编译器 | 栈捕获 | 符号解析 |
|--------|--------|----------|
| MSVC (Windows) | `CaptureStackBackTrace` | SymFromAddr / SymGetLineFromAddr64 (dbghelp) |
| MinGW GCC (Windows) | `CaptureStackBackTrace` (WinAPI) | SymFromAddr / SymGetLineFromAddr64 (dbghelp) |
| GCC / Clang (Linux) | `backtrace()` | `dladdr` + `__cxa_demangle` |
| Apple Clang (macOS) | `backtrace()` | `dladdr` + `__cxa_demangle` |

---

## 快速开始

```cpp
#include <debug/debug.hpp>

int main() {
    // 安装默认断言处理器（拦截 assert，打印栈回溯）
    debug::install_default_assert_handler();

    // 随时打印调用栈
    debug::print_stack_trace(1); // 跳过本函数
}
```

---

## 核心类/函数

| 类 / 函数 | 说明 |
|------------|------|
| `install_default_assert_handler()` | 安装默认断言处理器（打印栈回溯 + 继续执行） |
| `set_assert_handler(callback*)` | 安装自定义断言处理器 |
| `debug_assertion_failed(expr, file, line, msg)` | 手动触发断言检查 |
| `stack_trace(skip, max)` | 调用栈快照类 |
| `print_stack_trace(skip)` | 单行打印栈回溯 |
| `resolve_symbol(addr, info)` | 解析地址到符号信息 |
| `detail::crash_safe_print(msg)` | 崩溃安全输出（无堆分配） |

## 调试与条件变量统合层

`include/debug/debug_config.hpp` 与 `cmake/DSWYDebugConfig.cmake` 统一声明 DSWY_* 规范变量（含 MYLIB_* / DEBUG_BUILD_TESTING 双向兼容别名），供 debug、runtime、id、file、message 五个模块共同引用；正文区只使用 DSWY_*，旧名仅在兼容区保留。运行期环境变量读取经 `dswy::debug::env_on` / `env_canonical` 优先取 DSWY_ 键并回退 MYLIB_ 键（`mylib::debug` 旧命名空间经 include/debug/env.hpp 别名区转发）。

详细开发手册见 `docs/开发手册/debug/`。