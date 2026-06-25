# 崩溃安全 & 条件编译行为

## 1. 崩溃安全设计

### 1.1 问题背景

在以下危险上下文中，常规日志输出（如 `print()`, `fprintf` 隐含的堆操作）不可用：

- **断言触发**：heap 可能损坏
- **信号处理**：SIGSEGV / SIGABRT 等中断上下文
- **栈溢出**：栈空间不足
- **全局析构**：全局对象不可靠

在这些场景中，任何堆分配、互斥锁、虚函数调用、甚至 `dynamic_cast` 都可能导致双重崩溃（double fault）。

### 1.2 解决策略

debug 模块提供两层输出：

| 层级 | 函数 | 适用场景 | 实现 |
|------|------|----------|------|
| 安全层 | `detail::crash_safe_print()` | 任何崩溃上下文 | raw `WriteFile` / `write(2)` |
| 正常层 | `stack_trace::print()` | 正常调试 | `std::vector` + heap 分配 |

#### `crash_safe_print` 实现规范

```cpp
// Windows
WriteFile(GetStdHandle(STD_ERROR_HANDLE), msg, len, &written, nullptr);

// POSIX
write(STDERR_FILENO, msg, len);
```

保证：
- 无堆分配：全部使用栈上缓冲区或直接传入 C 字符串
- 无锁：不获取任何互斥量
- 无系统调用（除 `WriteFile` / `write` 本身）
- async-signal-safe

#### `crash_safe_vprintf` 实现规范

```cpp
char buf[4096];
va_list args;
va_start(args, fmt);
vsnprintf(buf, sizeof(buf), fmt, args);  // 格式化为栈缓冲区
va_end(args);
crash_safe_print(buf);                   // 安全输出
```

### 1.3 断言默认处理器中的使用

默认断言处理器全程使用 crash-safe 路径：

```cpp
bool default_handler(const char* expr, const char* file, int line,
                     const char* msg) {
    // 1. crash-safe 输出断言消息
    detail::crash_safe_vprintf("[ASSERT] %s", msg ? msg : "assertion failed");
    if (expr) detail::crash_safe_vprintf(" (%s)", expr);

    // 2. 使用 stack_trace 打印调用栈
    //    此处的 std::vector 分配在 heap 正常时是安全的
    //    若 heap 已损坏，print() 可能双重崩溃，风险可接受
    stack_trace trace(2);
    trace.print();

    return true;
}
```

**注**：`stack_trace::print()` 内部虽然使用 `std::vector`（可能触发堆分配），但在断言触发后的常见场景中 heap 仍然是完好的。如果 heap 确实损坏，Double Fault 的风险属于已知的限制。

## 2. NDEBUG 条件编译行为

### 2.1 总体策略

| 层面 | Debug (无 NDEBUG) | Release (有 NDEBUG) |
|------|-------------------|---------------------|
| 头文件声明 | 完整暴露 | 相同（不变） |
| 符号导出 | 可链接 | 可链接 |
| 栈捕获 | 真实捕获 | 空向量 |
| 符号解析 | 真实解析 | 返回 false |
| 断言钩子 | 安装 OS 钩子 | 不安装 |
| 栈回溯 to_string() | 格式化含帧 | 返回空字符串 |
| stack_trace::print() | 输出到 stderr | 无输出 |

### 2.2 实现方式

在 `.cpp` 文件内部使用 `#ifdef NDEBUG` / `#endif` 包裹真实逻辑：

```cpp
// stacktrace_win.cpp
void capture_stack_frames(...) {
#ifdef NDEBUG
    (void)skip; (void)max; out_frames.clear(); return;
#endif
    // 只有 Debug 下才到达此处
    ULONG count = CaptureStackBackTrace(...);
    for (...) out_frames.push_back({addresses[i]});
}
```

```cpp
// assert.cpp
assert_callback* set_assert_handler(assert_callback* handler) {
    auto old = s_handler;
    s_handler = handler;
#ifndef NDEBUG
    #ifdef _MSC_VER
        _CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, msvc_hook);
    #endif
#endif
    return old;
}
```

```cpp
// symbol_win.cpp
bool resolve_symbol(void* address, symbol_info& info) {
#ifdef NDEBUG
    (void)address; return false;
#endif
    // Debug: 调用 SymFromAddr / SymGetLineFromAddr64
}
```

### 2.3 编译器行为验证

| 编译器 | Debug 定义 | Release 定义 | 对比方法 |
|--------|-----------|-------------|----------|
| MSVC | `_DEBUG` | `NDEBUG` | 链接 `mylib_debug.lib` |
| GCC | `-UNDEBUG` | `-DNDEBUG` | `-DCMAKE_BUILD_TYPE=Debug/Release` |
| Clang | `-UNDEBUG` | `-DNDEBUG` | 同上 |

CMake 的 `CMAKE_BUILD_TYPE` 自动处理 `NDEBUG` 的开关。

### 2.4 使用注意事项

#### 栈帧跳过计数

Release 下 `capture_stack_frames` 是空操作，但 `stack_trace` 构造函数仍然会被调用。由于 `m_frames` 为空，任何后续操作都自动安全：

```cpp
// Release 下仍然可以编译通过
stack_trace trace(5);
trace.print(); // 输出空字符串

// 等价于：
std::vector<stack_frame> empty;
// 无操作
```

#### 依赖反转：Release 下的 assert_handler

Release 下 `set_assert_handler` 仍然存储 handler，但**不安装 OS 钩子**。因此标准 `assert()` 不会走自定义处理器。但手动调用的 `debug_assertion_failed()` 仍然会触发处理器判断。

## 3. 调试器集成建议

### 3.1 设置异常断点

在 Visual Studio 中，可以在 `debug_assertion_failed` 处设置断点，或使用 `条件断点` 过滤特定断言。

### 3.2 信号处理集成（POSIX）

在 Linux/macOS 上，可将 `crash_safe_print` 注册为 `SIGSEGV` 处理器的输出后端：

```cpp
#include <csignal>

extern "C" void sigsegv_handler(int) {
    const char* msg = "[SIGSEGV] segmentation fault\n";
    debug::detail::crash_safe_print(msg);
    _exit(128 + SIGSEGV);
}

int main() {
    signal(SIGSEGV, sigsegv_handler);
    // ...
}
```

## 4. 已知限制

1. **POSIX 行号解析**：`dladdr` 不提供行号信息，需外部扩展（`addr2line` / `libbfd` / `libdwfl`）
2. **MinGW 断言钩子**：`_CrtSetReportHook2` 在 MinGW-w64 中可用性取决于 UCRT 版本，目前标记为暂不支持
3. **双重崩溃**：heap 严重损坏时 `stack_trace::print()` 可能触发 double fault
4. **栈溢出场景**：`stack_trace` 需要栈空间（`stacktrace_win.cpp` 中 64 个地址 ≈ 512 字节），严重栈溢出时可能不足
