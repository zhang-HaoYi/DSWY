# API 参考与使用示例

## 1. 断言钩子框架

### `install_default_assert_handler()`

安装默认断言处理器。行为：
1. 捕获标准 `assert()` 触发
2. 打印栈回溯到 stderr
3. 继续执行（不弹对话框）

```cpp
#include <debug/debug.hpp>

int main() {
    debug::install_default_assert_handler();

    // 触发 assert 时将打印调用栈，不会弹窗
    assert(1 == 2);
}
```

**实现细节**（MSVC）：
- 通过 `_CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, msvc_hook)` 安装
- `msvc_hook` 解析 CRT 报告消息，提取断言表达式、文件、行号
- `returnValue = 0` 使程序继续执行
- 仅在 `#ifndef NDEBUG` 下安装钩子

### `set_assert_handler(callback*)`

安装自定义断言处理器。返回旧处理器（可用于链式调用）。

```cpp
bool my_handler(const char* expr, const char* file, int line, const char* msg) {
    fprintf(stderr, "[MY_ASSERT] %s (%s:%d)\n",
            msg ? msg : expr, file, line);
    debug::print_stack_trace(1);
    return true; // 继续执行
}

int main() {
    debug::set_assert_handler(my_handler);
    // ...
}
```

### `debug_assertion_failed(expr, file, line, msg)`

手动触发断言检查。无论在 Debug 还是 Release 下都会调用已注册的处理器。

```cpp
if (ptr == nullptr) {
    debug::debug_assertion_failed("ptr != nullptr", __FILE__, __LINE__,
                                  "null pointer detected");
}
```

**处理器返回 false 时的行为**：
- MSVC：触发 `__debugbreak()`
- POSIX：调用 `std::abort()`

### `DEBUG_ASSERT(expr, msg)` 宏

仅在 `#ifndef NDEBUG` 下生效的便捷宏。Release 下展开为 `((void)0)`。

```cpp
DEBUG_ASSERT(index < size, "index out of bounds");
```

## 2. 栈回溯

### `stack_trace(skip_frames, max_frames)`

捕获调用栈快照。

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `skip_frames` | 0 | 跳过栈顶 N 帧（0=当前函数） |
| `max_frames` | 62 | 最大捕获帧数（Win 上限 64，POSIX 上限 128） |

```cpp
void foo() {
    debug::stack_trace trace(1); // 跳过 foo() 自身
    trace.print();
}
```

### `print_stack_trace(skip)`

便利函数：构造 `stack_trace` 并立即打印。

```cpp
void bar() {
    debug::print_stack_trace(1); // 跳过 bar() 自身
}
```

### `to_string()`

惰性解析所有地址的符号信息并格式化为多行文本。

```
  [0] some_function
       (/path/to/source.cpp:42)
  [1] another_function
       (/path/to/other.cpp:123)
  [2] 0x7ff812345678
```

### 帧结构

```cpp
struct stack_frame {
    void*       address;        // 返回地址
    std::string function_name;  // 惰性填充
    std::string file_name;      // 惰性填充
    unsigned    line;           // 惰性填充
};
```

## 3. 符号解析

### `resolve_symbol(address, info)`

将地址解析为符号信息。

```cpp
debug::symbol_info info;
if (debug::resolve_symbol((void*)0x7ff712345678, info)) {
    printf("Function: %s (%s:%u)\n",
           info.function_name.c_str(),
           info.file_name.c_str(),
           info.line);
}
```

**返回值**：`true` 表示成功解析到至少一项信息。

**跨平台差异**：
| 平台 | function_name | file_name | line |
|------|--------------|-----------|------|
| Windows | ✓ (demangled) | ✓ (完整路径) | ✓ |
| Linux | ✓ (demangled) | ✓ (共享库路径) | ✗ (暂不支持) |
| macOS | ✓ (demangled) | ✓ (共享库路径) | ✗ (暂不支持) |

## 4. 崩溃安全输出

### `detail::crash_safe_print(msg)`

直接写 stderr，不进行任何堆分配、加锁或虚函数调用。

```cpp
debug::detail::crash_safe_print("fatal error occurred\n");
```

### `detail::crash_safe_vprintf(fmt, ...)`

格式化版本的 crash-safe 输出。内部使用栈上缓冲区（4096 字节）。

```cpp
debug::detail::crash_safe_vprintf("[FATAL] error code: %d\n", code);
```

**实现**：
- Windows：`WriteFile(GetStdHandle(STD_ERROR_HANDLE), ...)`
- POSIX：`write(STDERR_FILENO, ...)`

## 5. 完整示例

```cpp
#include <debug/debug.hpp>
#include <cassert>

bool custom_handler(const char* expr, const char* file, int line,
                    const char* msg) {
    debug::detail::crash_safe_vprintf(
        "\n[ASSERT] %s (%s:%d)\n",
        msg ? msg : expr, file, line);
    debug::print_stack_trace(2);
    return true;
}

void risky_function(int* p) {
    assert(p != nullptr); // 会被自定义 handler 拦截
}

int main() {
    // 1. 安装自定义断言处理器
    debug::set_assert_handler(custom_handler);

    // 2. 主动触发断言检查
    risky_function(nullptr);

    // 3. 手动打印调用栈
    debug::print_stack_trace(1);

    return 0;
}
```
