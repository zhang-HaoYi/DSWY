# Debug 模块开发手册

> **版本**: v1.2.0 | **最后更新**: 2026-07-09 | **状态**: 生产就绪

## 概述

debug 模块提供跨编译器的调试工具集：断言钩子框架、栈回溯捕获、符号解析、崩溃安全输出，以及 **debug::test 单元测试框架**。

**核心特性**：
- 跨编译器统一 API（MSVC / MinGW / GCC / Clang）
- Debug 下完整功能，Release 下无开销（空实现）
- 断言钩子框架：拦截标准 `assert()`，自定义处理器
- `stack_trace` 惰性符号解析：只存地址，使用时按需解析
- 崩溃安全输出：raw `WriteFile` / `write(2)`，无堆分配
- 易用的 `crash_safe_print` / `crash_safe_vprintf` 工具
- **debug::test 测试框架**：自动注册、`EXPECT_*` / `ASSERT_*` 宏族、断言失败自动附带调用栈、全局崩溃拦截、死亡测试

## 目录结构

```
include/debug/
├── debug.hpp                # 胖接口：include 全部
├── assert.hpp               # 断言钩子框架
├── stacktrace.hpp           # 栈回溯捕获 + crash-safe 输出
├── symbol.hpp               # 符号解析
└── test/                    # debug::test 单元测试框架
    ├── test_assertions.h    # 断言宏与测试用例注册
    ├── test_case.h          # 测试用例结构
    ├── test_registry.h      # 全局测试注册表
    ├── test_runner.h        # 运行器与结果汇总
    ├── test_death.h         # 死亡测试支持
    └── test_crash_handler.h # 崩溃拦截支持

src/debug/
├── CMakeLists.txt           # 模块构建配置
├── assert.cpp               # 断言钩子（MSVC _CrtSetReportHook2）
├── stacktrace.cpp           # 平台无关：stack_trace + crash_safe_write
├── stacktrace_win.cpp       # Win32: CaptureStackBackTrace
├── stacktrace_posix.cpp     # POSIX: backtrace()
├── symbol.cpp               # 平台分发桩
├── symbol_win.cpp           # Win32: SymFromAddr / SymGetLineFromAddr64 (dbghelp)
├── symbol_posix.cpp         # POSIX: dladdr + __cxa_demangle
└── test/
    ├── test_macros.cpp      # 宏实现与断言失败输出
    ├── test_registry.cpp    # 注册表实现
    ├── test_runner.cpp      # 运行器实现
    └── test_death.cpp       # 死亡测试实现

docs/debug/
├── README.md                            # ← 本文件（完整开发手册）
├── 01_architecture_and_design.md        # 架构设计与跨编译器策略
├── 02_api_reference.md                  # API 参考与使用示例
└── 03_crash_safety_and_ndebug.md        # 崩溃安全 & 条件编译行为
```

## 构建配置

```cmake
# 自动集成到 mylib 伞状目标
# 通过 MYLIB_MODULES_BASE 注册，cmake 自动处理：

mylib_add_library(
    NAME debug
    SOURCES
        assert.cpp
        stacktrace.cpp  stacktrace_win.cpp   # 或 stacktrace_posix.cpp
        symbol.cpp      symbol_win.cpp       # 或 symbol_posix.cpp
    DEPENDS
        message
)

if(WIN32)
    target_link_libraries(mylib_debug PRIVATE dbghelp)
endif()
if(UNIX)
    target_link_libraries(mylib_debug PRIVATE ${CMAKE_DL_LIBS})
endif()
```

用户项目只需 `target_link_libraries(my_app PRIVATE mylib)` 即可使用。

## 快速开始

```cpp
#include <debug/debug.hpp>

int main() {
    // 安装默认断言处理器（拦截 assert，打印栈回溯到 stderr，继续执行）
    debug::install_default_assert_handler();

    // 触发 assert 时将打印完整调用栈
    assert(1 == 2);

    // 手动打印调用栈
    debug::print_stack_trace(1); // 跳过本函数

    // 使用 DEBUG_ASSERT 宏（Release 下展开为空）
    DEBUG_ASSERT(ptr != nullptr, "null pointer");

    return 0;
}
```

### debug::test 快速开始

```cpp
#include <debug/test.hpp>

DEBUG_TEST(math, add) {
    EXPECT_EQ(1 + 1, 2);
    EXPECT_TRUE(true);
}

DEBUG_TEST(math, death) {
    EXPECT_DEATH([] { int* p = nullptr; *p = 42; }, "");
}

int main(int argc, char* argv[]) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
```

## API 一览

### 断言钩子

| 函数 | 说明 |
|------|------|
| `install_default_assert_handler()` | 安装默认处理器：打印栈回溯 + 继续执行 |
| `set_assert_handler(callback*)` | 安装自定义处理器，返回旧处理器用于链式调用 |
| `debug_assertion_failed(expr, file, line, msg)` | 手动触发断言检查 |
| `DEBUG_ASSERT(expr, msg)` | 仅在 Debug 下生效的便捷宏 |

处理器签名：

```cpp
using assert_callback = bool(const char* expression,
                              const char* file,
                              int         line,
                              const char* message);
// 返回 true  → 继续执行
// 返回 false → __debugbreak() / std::abort()
```

### 栈回溯

| 类 / 函数 | 说明 |
|------------|------|
| `stack_trace(skip, max)` | 构造调用栈快照 |
| `frames()` | 获取帧列表（`vector<stack_frame>`） |
| `to_string()` | 惰性解析符号并格式化为文本 |
| `print()` | 输出到 stderr |
| `print_stack_trace(skip)` | 单行便利函数 |

帧结构：

```cpp
struct stack_frame {
    void*       address;        // 返回地址
    std::string function_name;  // 惰性填充
    std::string file_name;      // 惰性填充
    unsigned    line;           // 惰性填充
};
```

### 符号解析

| 函数 | 说明 |
|------|------|
| `resolve_symbol(addr, info)` | 解析地址到 `symbol_info`（函数名 / 文件 / 行号） |
| `resolve_symbol(frame)` | 直接填充 `stack_frame` 的字符串字段 |

### 崩溃安全输出

| 函数 | 说明 |
|------|------|
| `detail::crash_safe_print(msg)` | raw 写 stderr，无堆分配 |
| `detail::crash_safe_vprintf(fmt, ...)` | 格式化 + crash-safe 输出 |

### debug::test 测试框架

| 宏 / 函数 | 说明 |
|-----------|------|
| `DEBUG_TEST(套件, 用例)` | 自动注册测试用例 |
| `EXPECT_EQ(a, b)` | 非致命相等断言 |
| `EXPECT_TRUE(expr)` | 非致命真值断言 |
| `EXPECT_FALSE(expr)` | 非致命假值断言 |
| `EXPECT_NE(a, b)` / `EXPECT_LT` / `EXPECT_LE` / `EXPECT_GT` / `EXPECT_GE` | 比较断言 |
| `ASSERT_EQ(a, b)` | 致命相等断言，失败立即终止当前用例 |
| `ASSERT_TRUE(expr)` / `ASSERT_FALSE(expr)` | 致命真值/假值断言 |
| `EXPECT_DEATH(stmt, regex)` | 死亡测试：期望语句以特定崩溃信息退出 |
| `debug::test::init(&argc, argv)` | 初始化运行器，解析命令行参数 |
| `debug::test::run_all_tests()` | 执行所有已注册测试 |

### 测试报告生成（v1.2 新增）

`test_report_generator` 位于 `tests/misc/test_report_generator.h`，支持生成文本和 HTML 格式的测试报告：

```cpp
#include "test_report_generator.h"

debug::test::report_generator rpt;

// 添加测试结果
report_entry e;
e.suite_name = "math";
e.test_name = "add";
e.passed = true;
e.elapsed_ms = 1.5;
rpt.add_entry(e);

// 生成报告
std::string text = rpt.generate_text();  // 文本格式
std::string html = rpt.generate_html();  // HTML 格式

// 写入文件
rpt.write_text("report.txt");
rpt.write_html("report.html");

// 打印到控制台
rpt.print();

// 统计信息
auto stats = rpt.get_stats();
// stats.total, stats.passed, stats.failed, stats.crashed
```

## 平台 / 编译器支持

| 编译器 | 栈捕获 | 符号解析 | 断言钩子 |
|--------|--------|----------|----------|
| MSVC (Windows) | `CaptureStackBackTrace` | `SymFromAddr` / `SymGetLineFromAddr64` | `_CrtSetReportHook2` |
| MinGW GCC (Windows) | `CaptureStackBackTrace` (WinAPI) | `SymFromAddr` / `SymGetLineFromAddr64` | — |
| GCC (Linux) | `backtrace()` | `dladdr` + `__cxa_demangle` | — |
| Clang (Linux) | `backtrace()` | `dladdr` + `__cxa_demangle` | — |
| Apple Clang (macOS) | `backtrace()` | `dladdr` + `__cxa_demangle` | — |

> MinGW / POSIX 平台的 `_CrtSetReportHook2` 钩子暂未实现，`DEBUG_ASSERT` 和 `debug_assertion_failed()` 可正常使用。

## NDEBUG 条件编译

| 层面 | Debug（无 NDEBUG） | Release（有 NDEBUG） |
|------|-------------------|---------------------|
| 头文件声明 | 完整暴露 | 完整暴露（不变） |
| 符号导出 | 可链接 | 可链接 |
| 栈捕获 | 真实捕获 | 空向量 |
| 符号解析 | 真实解析 | 返回 false |
| 断言钩子 | 安装 OS 钩子 | 不安装 |
| `to_string()` | 格式化含帧 | 返回空字符串 |
| `print()` | 输出到 stderr | 无输出 |

实现方式：所有平台实现文件使用 `#ifdef NDEBUG` / `#endif` 包裹真实逻辑，Release 下编译为空。

## 依赖

| 依赖 | 类型 | 说明 |
|------|------|------|
| `message` (mylib) | 公开 | 断言处理器正常路径使用 `print` |
| `dbghelp.lib` (Windows) | 外部 | `SymFromAddr` / `SymGetLineFromAddr64` |
| `libdl` (POSIX) | 外部 | `dladdr` 动态符号解析 |

## 扩展指南

- **支持 MinGW 断言钩子**：包装 `_CrtSetReportHook2`（MinGW-w64 可通过 `ucrtbase.dll` 使用）
- **POSIX 行号解析**：通过 `addr2line` 子进程或 `libbfd` / `libdwfl` 添加行号支持
- **Android NDK**：使用 `libunwind` 或 `__libc_get_stack` 添加 Android 支持
- **SEH 信号集成**：将 `crash_safe_print` 注册为 `SIGSEGV` / `SIGABRT` 处理器

## 版本历史

| 版本 | 日期 | 主要变更 |
|------|------|----------|
| **v1.2** | 2026-07-09 | 新增 test_report_generator（文本/HTML格式测试报告），补充 debug::test 断言宏说明 |
| **v1.1** | 2026-07-07 | 新增 debug::test 单元测试框架：自动注册、`EXPECT_*` / `ASSERT_*` 宏族、断言失败自动附带调用栈、全局崩溃拦截、死亡测试 |
| **v1.0** | 2026-06-18 | 初始版本：跨编译器栈回溯 / 符号解析 / 断言钩子 / 崩溃安全输出 / 惰性解析 / NDEBUG 条件编译 |

---

> 详细参考：
> - [架构设计与跨编译器策略](01_architecture_and_design.md)
> - [API 参考与使用示例](02_api_reference.md)
> - [崩溃安全 & 条件编译行为](03_crash_safety_and_ndebug.md)
