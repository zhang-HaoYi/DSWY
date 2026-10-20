# 架构设计与跨编译器策略

## 1. 设计目标

1. **跨编译器兼容**：MSVC / MinGW GCC / Linux GCC / Apple Clang 统一 API
2. **无条件暴露**：头文件始终完整声明，Release 可链接但逻辑为空
3. **惰性解析**：栈回溯只捕获地址，符号解析推迟到 `to_string()` / `print()` 调用时
4. **崩溃安全**：断言 / 信号处理器内部不使用堆分配、互斥锁等不稳定设施
5. **零开销 Release**：`NDEBUG` 定义时栈捕获和符号解析编译为空

## 2. 层次架构

```
用户代码 (myflow / other apps)
        │
        ▼
┌─────────────────────────────┐
│   debug::install_default_   │
│   assert_handler()          │
├─────────────────────────────┤
│  assert.hpp / assert.cpp     │  ← MSVC: _CrtSetReportHook2
│                              │     POSIX: 扩展预留
├─────────────────────────────┤
│  stacktrace.hpp / .cpp       │  ← 平台无关分发
├─────────────────────────────┤
│  stacktrace_win.cpp          │  ← CaptureStackBackTrace
│  stacktrace_posix.cpp        │  ← backtrace()
├─────────────────────────────┤
│  symbol_win.cpp              │  ← dbghelp (SymFromAddr)
│  symbol_posix.cpp            │  ← dladdr + __cxa_demangle
└─────────────────────────────┘
        │
        ▼
  Platform APIs (Win32 / POSIX)
```

## 3. 跨编译器实现矩阵

### 3.1 栈回溯

| 编译器 | 实现 | 头文件 | 函数 |
|--------|------|--------|------|
| MSVC | `CaptureStackBackTrace` | `<windows.h>` | `USHORT CaptureStackBackTrace(DWORD,F SkipCount, DWORD FramesToSkip, PVOID\** BackTrace, PDWORD BackTraceHash)` |
| MinGW (Win) | `CaptureStackBackTrace` | `<windows.h>` (WinAPI) | 同上（Win32 API） |
| GCC / Clang (Linux) | `backtrace()` | `<execinfo.h>` | `int backtrace(void\** buffer, int size)` |
| Apple Clang | `backtrace()` | `<execinfo.h>` | 同上 |

### 3.2 符号解析

| 编译器 | 实现 | 链接库 | 特性 |
|--------|------|--------|------|
| MSVC | `SymFromAddr` + `SymGetLineFromAddr64` | `dbghelp.lib` | 函数名 + 源文件 + 行号 |
| MinGW (Win) | `SymFromAddr` + `SymGetLineFromAddr64` | `-ldbghelp` | 同上 |
| GCC / Clang (Linux) | `dladdr()` + `__cxa_demangle` | `-ldl` | 函数名 + 共享库路径，无行号 |
| Apple Clang | `dladdr()` + `__cxa_demangle` | `-ldl` | 同上 |

**注意**：POSIX 平台暂不提供行号解析。可通过 `addr2line` 子进程或 `libbfd` 扩展。

### 3.3 断言钩子

| 编译器 | 实现 | 说明 |
|--------|------|------|
| MSVC | `_CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, hook)` | Debug 模式下安装，拦截 `_CRT_ASSERT` 报告 |
| MinGW | 暂不支持 `_CrtSetReportHook2` | `debug_assertion_failed()` 可手动调用 |
| GCC / Clang | 暂未实现 `__assert_fail` 拦截 | `debug_assertion_failed()` 可手动调用 |

## 4. 平台分发策略

平台相关代码通过源文件隔离实现：

```cmake
# CMakeLists.txt
if(WIN32)
    list(APPEND PLATFORM_SOURCES stacktrace_win.cpp symbol_win.cpp)
else()
    list(APPEND PLATFORM_SOURCES stacktrace_posix.cpp symbol_posix.cpp)
endif()
```

每个平台文件内部不再用 `#ifdef` 守卫——CMake 已确保只编译当前平台的文件。

## 5. 惰性解析机制

```
stack_trace 构造
    ▼
CaptureStackBackTrace / backtrace()
    ▼
m_frames 中存储: { address = 0x1234, function_name = "", file_name = "", line = 0 }
    ▼
to_string() 调用时
    ▼
对每帧调用 resolve_symbol(address → info)
    ▼
填充 function_name / file_name / line
    ▼
格式化为文本
```

这样设计的好处：
- 构造快照极其轻量（只捕获地址）
- 符号解析在调试场景下才触发（`print()` / `to_string()`）
- 如果用户只关心地址（如日志），可跳过解析

## 6. 模块依赖关系

```
mylib_debug
    │
    ├── mylib_message  (公共依赖)
    │
    ├── [Windows] dbghelp.lib  (外部)
    │
    └── [POSIX]   libdl         (外部)
```

`mylib_message` 是公开依赖，但 debug 模块的 crash-safe 路径**不依赖** `message::print()`，直接使用 raw `WriteFile` / `write(2)` 输出，确保崩溃时的可用性。

## 7. debug::test 测试框架架构

### 7.1 设计目标

1. **轻量无依赖**：核心框架仅依赖标准 C++ 与 debug 模块栈回溯
2. **自动注册**：测试用例通过宏在全局对象构造期自动注册，无需手动维护列表
3. **断言失败带栈**：`EXPECT_*` / `ASSERT_*` 失败时自动捕获并打印调用栈，快速定位问题
4. **崩溃拦截**：集成 SEH（Windows）/ 信号（POSIX），支持死亡测试与崩溃恢复
5. **兼容既有测试**：可作为独立头文件使用，也可逐步迁移旧测试程序

### 7.2 层次架构

```
用户测试代码
        │
        ▼
┌─────────────────────────────┐
│  DEBUG_TEST / EXPECT_*      │  ← include/debug/test/test_assertions.h
│  / ASSERT_* / EXPECT_DEATH  │
├─────────────────────────────┤
│  test_case / test_registry  │  ← include/debug/test/test_case.h
│                             │     include/debug/test/test_registry.h
├─────────────────────────────┤
│  test_runner                │  ← include/debug/test/test_runner.h
├─────────────────────────────┤
│  test_death / crash_handler │  ← include/debug/test/test_death.h
│                             │     include/debug/test/test_crash_handler.h
├─────────────────────────────┤
│  debug::stack_trace         │  ← include/debug/stacktrace.hpp
├─────────────────────────────┤
│  stacktrace_win / _posix    │
└─────────────────────────────┘
```

### 7.3 自动注册机制

`DEBUG_TEST(套件, 用例)` 展开后生成一个静态匿名命名空间中的测试函数与一个全局 `test_case_register` 对象。该对象在程序启动时构造函数内将用例注册到全局 `test_registry`：

```cpp
#define DEBUG_TEST(suite, name) \
    static void debug_test_##suite##_##name(); \
    static const ::debug::test::test_case_register \
        debug_test_reg_##suite##_##name( \
            #suite, #name, &debug_test_##suite##_##name); \
    static void debug_test_##suite##_##name()
```

运行器 `run_all_tests()` 遍历注册表，逐个执行测试函数并汇总结果。

### 7.4 崩溃拦截与死亡测试

- **Windows**：使用 `__try` / `__except(SEH)` 拦截访问违规、除零等结构化异常
- **POSIX**：注册 `SIGSEGV`、`SIGABRT`、`SIGFPE`、`SIGILL` 信号处理器，通过 `siglongjmp` 恢复
- **死亡测试**：在子线程（或受保护上下文）中执行被测语句，若发生崩溃则视为符合预期；崩溃信息通过正则匹配验证

### 7.5 断言失败处理流程

```
EXPECT_EQ(a, b) 失败
        │
        ▼
打印失败信息（表达式、实际值、源文件行号）
        │
        ▼
捕获当前栈回溯
        │
        ▼
调用 debug::stack_trace::to_string() 惰性解析符号
        │
        ▼
输出到 stderr
        │
        ▼
记录失败（非致命：继续执行；致命：抛出测试异常终止当前用例）
```

### 7.6 模块依赖

```
mylib_debug_test
    │
    ├── mylib_debug  (栈回溯 / 符号解析)
    │
    └── [Windows] dbghelp.lib  (外部)
        [POSIX]   libdl        (外部)
```
