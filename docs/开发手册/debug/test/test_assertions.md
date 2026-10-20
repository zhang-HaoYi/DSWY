# test_assertions 开发手册

> 模块文件：`include/debug/test/test_assertions.h`（声明 + 宏）+ `src/debug/test/test_macros.cpp`（实现）
> 职责：测试断言宏族（EXPECT 与 ASSERT 两档）、失败结果记录、异常断言与死亡断言。
> 交叉链接：[../README.md](../README.md)、[../test.md](../test.md)、[./test_case.md](./test_case.md)、[./test_runner.md](./test_runner.md)、[../assert.md](../assert.md)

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

本模块回答两个问题：断言失败怎么记录，失败要不要终止用例。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./test_runner.md](./test_runner.md) | 持有 `test_result` 并汇总 | 每个用例开始前 `set_current_test_result`，结束后清空 |
| [./test_case.md](./test_case.md) | 用例生命周期 | `fatal_exception` 由运行器捕获并补 `tear_down` |
| [../assert.md](../assert.md) | 进程级断言钩子 | `DEBUG_EXPECT_DEATH` 临时替换钩子判定"死亡" |
| [../stacktrace.md](../stacktrace.md) | 失败现场堆栈 | 失败结果的 `stacktrace` 字段由 `stack_trace(3)` 生成 |

设计要点：

1. 所有断言先生成 `assertion_result`，再按档位分发：EXPECT 档记入失败列表继续跑，ASSERT 档抛 `fatal_exception` 终止用例体。
2. 比较断言只拿到两个操作数的字符串化结果，先比字符串再做数值回退，规则见 §4.3。
3. 结果上下文是 thread_local 指针，运行器只在用例线程设置，子线程里的失败只打印不入账，见 §5.4。

## 2. 引入方式与依赖

```cpp
#include <debug/test/test_assertions.h>
```

头文件内部相对引入：

```text
test_assertions.h
├── <debug/assert.hpp> → include/debug/assert.hpp（死亡测试换钩子用）
├── <sstream>          → 失败消息拼装、debug_test_to_string
├── <stdexcept>        → fatal_exception 基类 std::runtime_error
├── <string> / <typeinfo> / <vector> → 字符串、异常类型名、failures 列表
```

实现文件 `src/debug/test/test_macros.cpp` 另引入 `<debug/stacktrace.hpp>`、`<cmath>`、`<cstdlib>`、`<cstring>`、`<iostream>`、`<regex>`、`<sstream>`、`<typeinfo>`。链接目标 `mylib_debug_test`。

## 3. 类型定义

### 3.1 struct assertion_result

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `success` | `bool` | `true` | 是否通过 |
| `message` | `std::string` | 空 | 失败消息，含表达式与实际值 |
| `stacktrace` | `std::string` | 空 | 失败现场堆栈文本，堆栈关闭时为空 |

### 3.2 struct fatal_exception

```cpp
struct fatal_exception : public std::runtime_error {
    explicit fatal_exception(const std::string& msg);
};
```

ASSERT 档失败后抛出，`what()` 是失败消息（不含堆栈文本）。

### 3.3 struct test_result

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `failures` | `std::vector<assertion_result>` | 空 | 非致命失败列表，含 ASSERT 档被终止前记录的那条 |
| `crashed` | `bool` | `false` | 是否发生 SEH 崩溃（Windows） |
| `crash_message` | `std::string` | 空 | 崩溃描述，格式 `CRASH: ` 前缀 |

### 3.4 上下文与辅助函数

```cpp
test_result* current_test_result() noexcept;
void set_current_test_result(test_result* result) noexcept;
void record_failure(const assertion_result& result);
[[noreturn]] void record_fatal_failure(const assertion_result& result);
bool is_stacktrace_enabled() noexcept;
void set_stacktrace_enabled(bool enabled) noexcept;

template<typename T>
std::string debug_test_to_string(const T& value);
```

| API | 说明 |
|---|---|
| `current_test_result` / `set_current_test_result` | thread_local 当前用例结果指针，无用例时为 `nullptr` |
| `record_failure` | 记入 `failures` 并立即写 `stderr`，详见 §5.2 |
| `record_fatal_failure` | 先 `record_failure` 再抛 `fatal_exception`，不返回 |
| `is_stacktrace_enabled` / `set_stacktrace_enabled` | thread_local 堆栈开关，默认 `true` |
| `debug_test_to_string` | `std::ostringstream << value`，值必须有 `operator<<` |

## 4. API 参考

### 4.1 布尔断言

```cpp
DEBUG_EXPECT_TRUE(cond)     DEBUG_ASSERT_TRUE(cond)
DEBUG_EXPECT_FALSE(cond)    DEBUG_ASSERT_FALSE(cond)
```

| 参数 | 说明 |
|---|---|
| `cond` | 被 `static_cast<bool>` 后判定一次，表达式只求值一次 |

失败消息（格式与实现一致）：

```text
Expected: <cond 的文本> is true
  Actual: false
```

`DEBUG_EXPECT_FALSE`、`DEBUG_ASSERT_FALSE` 的消息镜像写法（`is false` 对 `Actual: true`）。

### 4.2 比较断言

```cpp
DEBUG_EXPECT_EQ(a, b)   DEBUG_EXPECT_NE(a, b)   DEBUG_EXPECT_LT(a, b)
DEBUG_EXPECT_LE(a, b)   DEBUG_EXPECT_GT(a, b)   DEBUG_EXPECT_GE(a, b)
DEBUG_ASSERT_EQ(a, b)   DEBUG_ASSERT_NE(a, b)   DEBUG_ASSERT_LT(a, b)
DEBUG_ASSERT_LE(a, b)   DEBUG_ASSERT_GT(a, b)   DEBUG_ASSERT_GE(a, b)
```

处理流程（与实现一致）：

1. `a`、`b` 各用 `const auto&` 绑定，只求值一次，再经 `debug_test_to_string` 字符串化。
2. 底层 `expect_*_impl` 先按字符串规则判定，见下表。
3. 字符串规则不满足且两侧文本都能整串解析成 `double` 时，做数值比较回退（`NE` 除外）。
4. 仍不满足则生成失败消息 `Expected: <a 文本> <op> <b 文本>\n  Actual: <a 值> vs <b 值>`，加 `at file:line` 与堆栈。

| 宏 | 通过条件 | 数值回退 |
|---|---|---|
| `EQ` | 字符串相等 | 有，两侧可解析为 `double` 且相等 |
| `NE` | 字符串不等 | 无 |
| `LT` / `LE` / `GT` / `GE` | 字符串字典序比较成立 | 有，数值比较成立 |

> ⚠️ 比较的是 `operator<<` 的输出文本。两个不同对象打印相同就算 `EQ` 通过；`NE` 没有数值回退，`DEBUG_EXPECT_NE(1000000, 1e6)` 这类字符串不同、数值相同的组合会判为通过。要比数值语义，自己显式转成同一类型再比，或用 `DEBUG_EXPECT_FLOAT_EQ`。

> ⚠️ 字符串化要求操作数支持 `operator<<`。枚举、裸结构体直接传会在编译期报错；指针按地址打印，比较的是地址文本。

### 4.3 字符串断言

```cpp
DEBUG_EXPECT_STREQ(a, b)    DEBUG_ASSERT_STREQ(a, b)
DEBUG_EXPECT_STRNE(a, b)    DEBUG_ASSERT_STRNE(a, b)
```

底层 `expect_str_eq_impl` / `expect_str_ne_impl` 用 `std::strcmp`，`nullptr` 一律当空串处理。失败消息把两侧值带引号打印。

### 4.4 浮点断言

```cpp
DEBUG_EXPECT_FLOAT_EQ(a, b, eps)    DEBUG_ASSERT_FLOAT_EQ(a, b, eps)
```

| 参数 | 说明 |
|---|---|
| `a`、`b` | `static_cast<double>` 后比较 |
| `eps` | 容差，同样转 `double` |

通过条件 `std::fabs(v1 - v2) <= eps`（含等号）。失败消息给出实际差值。

### 4.5 异常断言

```cpp
DEBUG_EXPECT_THROW(stmt, ex_type)    DEBUG_EXPECT_NO_THROW(stmt)
```

处理流程（`expect_throw_impl`，与实现一致）：

1. 把 `stmt` 包进无捕获 lambda 并转成函数指针调用。
2. 捕获 `std::exception` 时取 `typeid(e).name()`，用 `std::strstr` 判 `ex_type` 是否为其子串。
3. 子串命中算通过；不命中、抛出非标准异常、或没抛异常都生成失败消息。

`expect_no_throw_impl` 的规则：不抛通过；`std::exception` 失败消息含 `typeid(e).name()` 与 `e.what()`；其他异常记 `non-standard exception`。

> ⚠️ `ex_type` 与 `typeid().name()` 做子串匹配，而该名字是实现定义的。MSVC 输出 `class std::runtime_error`，写 `"std::runtime_error"` 能命中；GCC、Clang 输出 mangled 名 `St13runtime_error`，`"std::runtime_error"` 匹配不上。跨平台写法是只写类名主体：

```cpp
DEBUG_EXPECT_THROW(throw std::runtime_error("x"), runtime_error);
```

### 4.6 死亡测试

```cpp
DEBUG_EXPECT_DEATH(stmt, msg)
```

处理流程（`expect_death_impl`，与实现一致）：

1. `set_assert_handler(death_assert_handler)` 换钩子，清 thread_local 的触发标志与消息。
2. 执行 `stmt`；钩子被触发即记消息，任何未捕获异常也记为触发（消息 `unhandled exception`）。
3. 恢复旧钩子。未触发则失败 `Expected: <stmt> dies`。
4. `msg` 非空时，消息不含该子串则失败并打印实际消息。

`death_assert_handler` 只记录并返回 `true`，被测的断言不会真的中断进程。

> ⚠️ 这里的"死亡"是断言钩子被调用或抛出未捕获异常，不是进程终止。实现不 fork、不拦截 `abort()` 与段错误；`DEBUG_ASSERT` 失败会进钩子，标准 `assert()` 在 POSIX 上不进（见 [../assert.md §5.2](../assert.md)）。

## 5. 行为详解

### 5.1 两档断言的失败路径

| 档位 | 记录位置 | 记录后 | 用例体 | 运行器判定 |
|---|---|---|---|---|
| `DEBUG_EXPECT_*` | `failures` 追加 | 继续执行 | 跑完 | 有 `failures` 即失败 |
| `DEBUG_ASSERT_*` | `failures` 追加 | 抛 `fatal_exception` | 立即终止 | 同上，标 `FAILED` |
| 子线程里的断言 | 只写 `stderr` | 同左两档 | | 不入 `failures`，见 §5.4 |

### 5.2 失败记录与输出

`record_failure` 的行为（与实现一致）：上下文指针非空则 `failures.push_back`；随后无条件把 `message` 写 `stderr`；堆栈开关开启且 `stacktrace` 非空时再写堆栈。`record_fatal_failure` 在这之后抛 `fatal_exception(result.message)`。

`make_failure` 构造失败结果：消息追加 `\n         at <file>:<line>`；堆栈开关开启时用 `stack_trace(3)` 抓现场（跳过 `make_failure`、`expect_*_impl` 与宏内部帧）。

> ⚠️ 失败消息会打印两遍：`record_failure` 记录时写一次 `stderr`，运行器汇总时再逐条写一次（[./test_runner.md §5.3](./test_runner.md)）。以运行器汇总那次为准读取。

### 5.3 失败消息格式

| 断言组 | 消息模板 |
|---|---|
| 布尔 | `Expected: <expr> is true` 加 `Actual: false` |
| 比较 | `Expected: <a> <op> <b>` 加 `Actual: <a 值> vs <b 值>` |
| 字符串 | 同比较组，值带双引号 |
| 浮点 | `Expected: \|<a> - <b>\| <= <eps>` 加实际差值 |
| 异常 | `Expected: <stmt> throws <type>` 加 `Actual: threw <...>` 或 `no exception thrown` |
| 死亡 | `Expected: <stmt> dies` 或 `dies with message containing "<msg>"` |

### 5.4 并发与内存

| 项目 | 行为 |
|---|---|
| 结果上下文 | `thread_local`，运行器只在用例线程设置；子线程里的 `record_failure` 找不到上下文，只打印 |
| 堆栈开关 | `thread_local`，`set_stacktrace_enabled` 只影响调用线程，运行器开跑前按配置统一设置 |
| 消息构造 | 每次失败分配若干 `std::string` 与 `ostringstream`，不适合信号处理器上下文 |
| `debug_test_to_string` | 每次宏调用构造一个 `ostringstream` |

> ⚠️ 宏体是 `do { ... } while (false)`，但 `DEBUG_EXPECT_THROW`、`DEBUG_EXPECT_NO_THROW`、`DEBUG_EXPECT_DEATH` 把 `stmt` 放进无捕获 lambda，`stmt` 里不能引用局部变量，只能用全局、静态或字面量。需要局部变量就先封装成独立函数再调用。

> ⚠️ 宏参数里裸写含逗号的类型或初始化列表（如 `std::pair<int, int>{}`）会被预处理截断，用 `using` 或中间变量包一层。

## 6. 旧版兼容接口

无。

## 7. 完整示例

典型断言组合（已编译核对；运行输出按源码推导，MinGW 下无法链接运行器，见 [./test_runner.md §5.4](./test_runner.md)）：

```cpp
#include <debug/test.hpp>

DEBUG_TEST(assertions, typical) {
    // ① 布尔与比较
    DEBUG_EXPECT_TRUE(1 + 1 == 2);
    DEBUG_EXPECT_EQ(10, 10);
    DEBUG_EXPECT_FLOAT_EQ(0.1 + 0.2, 0.3, 1e-9);

    // ② 字符串
    DEBUG_EXPECT_STREQ("abc", "abc");

    // ③ 异常
    DEBUG_EXPECT_THROW(throw std::logic_error("bad"), logic_error);
    DEBUG_EXPECT_NO_THROW(int x = 1; (void)x);
}

int main() {
    auto config = debug::test::init(nullptr, nullptr);
    return debug::test::run_all_tests(config);
}
```

预期输出：

```text
[ RUN      ] assertions.typical
[       OK ] assertions.typical

[==========] 1 test ran
[  PASSED  ] 1
```

错误处理范式：EXPECT 与 ASSERT 的选择。

```cpp
DEBUG_TEST(assertions, fatal_stops_body) {
    // 非致命：记一笔继续，后续语句仍执行
    DEBUG_EXPECT_EQ(1, 2);

    // 致命：失败立即抛 fatal_exception，下面的语句不会跑
    DEBUG_ASSERT_TRUE(false);

    DEBUG_EXPECT_TRUE(false);   // 走不到
}
```

运行器输出 `[  FAILED  ] assertions.fatal_stops_body (2 failures)`，`failures` 里两条都在。

死亡断言范式：

```cpp
void trigger() {
    debug::debug_assertion_failed("dead", __FILE__, __LINE__, "boom");
}

DEBUG_TEST(assertions, death_message_matched) {
    DEBUG_EXPECT_DEATH(trigger(), "boom");
}
```

## 8. 常见问题

**`DEBUG_EXPECT_EQ` 对自定义类型报编译错误？** 值要先过 `operator<<` 字符串化，见 §4.2 的提醒。给类型加 `operator<<`，或改成比较其可打印字段。

**死亡测试没触发？** 三个常见原因：被测代码没走 `debug_assertion_failed` 或 `DEBUG_ASSERT`；`stmt` 抛的异常在内部被捕获；堆栈或钩子已被其他测试换成空。对照 §4.6 的流程逐步排查。

**失败消息在控制台出现两次？** 一次来自记录时的即时打印，一次来自运行器汇总，见 §5.2。汇总行 `[  FAILED  ]` 的计数以 `failures.size()` 为准。
