# Debug 模块开发记录

> **整合日期**: 2026-07-07
> **来源**: `debug` 模块扩展为单元测试框架的设计讨论
> **状态**: 规划中 🟡

---

## 一、debug::test 单元测试框架（规划中 🟡）

### 设计目标

复用 `debug` 模块现有的 `stacktrace`/`symbol`/`assert` 底层设施，构建一个现代化的 C++ 单元测试框架，提供**比原生 gtest 更强的调试体验**——核心差异化：断言失败自动附带完整调用堆栈。

### 设计原则

1. **复用现有设施**：不重复实现栈回溯、符号解析、崩溃安全输出、断言钩子
2. **API 对齐 gtest**：降低学习成本，添加 `DEBUG_` 前缀避免命名冲突
3. **自动注册**：利用 C++ 静态变量初始化，无需手动管理测试列表
4. **Failure with Context**：断言失败自动输出调用栈，这是与 gtest 的核心差异点
5. **崩溃容错**：单个用例崩溃不影响后续用例执行

---

## 二、核心 API 设计

### 2.1 测试用例定义

```cpp
// 基础测试用例 — 自动注册到 TestRegistry
DEBUG_TEST(MathSuite, AdditionTest) {
    DEBUG_EXPECT_EQ(1 + 1, 2);
}

// 测试夹具 (Fixture)，支持 SetUp / TearDown
class MyFixture : public debug::test::TestFixture {
protected:
    void SetUp() override { /* 初始化资源 */ }
    void TearDown() override { /* 清理资源 */ }
    int shared_data_ = 42;
};

DEBUG_TEST_F(MyFixture, SharedDataTest) {
    DEBUG_ASSERT_GT(shared_data_, 0);
}
```

### 2.2 断言宏

| 分类 | 非致命 (EXPECT_) | 致命 (ASSERT_) |
|------|-------------------|----------------|
| 布尔 | `DEBUG_EXPECT_TRUE(cond)` | `DEBUG_ASSERT_TRUE(cond)` |
| 比较 | `DEBUG_EXPECT_EQ(a, b)` | `DEBUG_ASSERT_EQ(a, b)` |
| 不等 | `DEBUG_EXPECT_NE(a, b)` | `DEBUG_ASSERT_NE(a, b)` |
| 小于 | `DEBUG_EXPECT_LT(a, b)` | `DEBUG_ASSERT_LT(a, b)` |
| 浮点 | `DEBUG_EXPECT_FLOAT_EQ(a, b, eps)` | `DEBUG_ASSERT_FLOAT_EQ(a, b, eps)` |
| 字符串 | `DEBUG_EXPECT_STREQ(s1, s2)` | `DEBUG_ASSERT_STREQ(s1, s2)` |
| 异常抛出 | `DEBUG_EXPECT_THROW(stmt, ex_type)` | — |
| 无异常 | `DEBUG_EXPECT_NO_THROW(stmt)` | — |
| 预期崩溃 | `DEBUG_EXPECT_DEATH(stmt, msg)` | — |

### 2.3 运行器

```cpp
int main(int argc, char** argv) {
    debug::test::Init(&argc, &argv);          // 解析 --debug_filter=Suite.* 等
    return debug::test::RunAllTests();        // 0=成功, 1=失败
}
```

支持的命令行参数：
- `--debug_filter=<pattern>`：按通配符过滤测试
- `--debug_list_tests`：列出所有测试名
- `--debug_no_stacktrace`：禁用堆栈附加（减少输出量）

---

## 三、🚀 杀手锏特性

### 3.1 断言失败自动附带调用堆栈

这是与 gtest 的核心差异点。当 `DEBUG_EXPECT_EQ(a, b)` 失败时，框架自动调用 `debug::stack_trace` 和 `debug::resolve_symbol`。

**输出对比：**

原生 gtest：
```
[ FAILED ] MathSuite.ComplexCalcTest (line 42)
Expected: result == 100
  Actual: 99
```

debug::test：
```
[ FAILED ] MathSuite.ComplexCalcTest (line 42)
Expected: result == 100
  Actual: 99

--- Call Stack at Failure ---
#0 0x004a2f10 in debug::test::ExpectEqImpl() at test_macros.hpp:120
#1 0x004a2b00 in MathSuite_ComplexCalcTest::TestBody() at math_test.cpp:42
#2 0x004a1050 in MathEngine::CalculateFinalScore() at engine.cpp:892
#3 0x004a0e20 in MathEngine::ProcessData() at engine.cpp:450
```

**实现方案**：断言宏内部条件不成立时，构造 `debug::stack_trace` 对象（跳过宏展开帧），`to_string()` 后附加到失败报告中。

### 3.2 全局崩溃拦截

利用 POSIX 信号处理器 / Windows SEH，在 `RunAllTests()` 初始化时注册：

| 平台 | 机制 | 拦截信号 |
|------|------|----------|
| POSIX | `sigaction` | `SIGSEGV`, `SIGABRT`, `SIGFPE` |
| Windows | `SetUnhandledExceptionFilter` / `__try/__except` | EXCEPTION_ACCESS_VIOLATION 等 |

**行为**：捕获崩溃 → 打印崩溃前完整堆栈 → 标记用例为 `[ CRASHED ]` → 通过 `sigsetjmp/longjmp` 或 SEH 恢复执行下一个用例。

### 3.3 死亡测试

复用 `debug::assert` 模块的 `set_assert_handler` 钩子，无需 fork 子进程即可检测预期崩溃：

```cpp
DEBUG_TEST(DeathSuite, NullPointerTest) {
    int* ptr = nullptr;
    DEBUG_EXPECT_DEATH(*ptr = 10, "null");
}
```

**实现方案**：`EXPECT_DEATH` 内部安装临时 assert_handler，执行语句后检查是否触发了预期的断言/崩溃。

---

## 四、底层架构设计

### 4.1 自动注册机制

```cpp
namespace debug::test {

class TestCase {
public:
    virtual ~TestCase() = default;
    virtual void SetUp() {}
    virtual void TearDown() {}
    virtual void TestBody() = 0;
    std::string suite_name_;
    std::string test_name_;
};

class TestRegistry {
public:
    static TestRegistry& Instance();
    void RegisterTest(const std::string& suite, const std::string& name, TestCase* tc);
    const std::vector<TestCase*>& GetTests() const;
};

} // namespace debug::test

// 宏定义：利用静态变量初始化触发注册
#define DEBUG_TEST(suite, name) \
    class suite##_##name##_Test : public debug::test::TestCase { \
    public: \
        void TestBody() override; \
    }; \
    static bool _reg_##suite##_##name = []() { \
        debug::test::TestRegistry::Instance().RegisterTest( \
            #suite, #name, new suite##_##name##_Test()); \
        return true; \
    }(); \
    void suite##_##name##_Test::TestBody()
```

### 4.2 断言结果管理

```cpp
namespace debug::test {

struct AssertionResult {
    bool success;
    std::string message;
    std::string stacktrace;   // 失败时通过 stack_trace 自动填充
};

// 底层实现 — 失败时自动捕获堆栈
template<typename T1, typename T2>
AssertionResult ExpectEqImpl(const T1& v1, const T2& v2,
                             const char* expr1, const char* expr2,
                             const char* file, int line) {
    if (v1 == v2) return {true, "", ""};
    debug::stack_trace st(2);
    std::string trace = st.to_string();
    std::string msg = format("Expected: {} == {}\n  Actual: {} vs {}\nAt {}:{}",
                             expr1, expr2, v1, v2, file, line);
    return {false, msg, trace};
}

} // namespace debug::test
```

### 4.3 致命断言流程

- `DEBUG_EXPECT_*`：记录失败到当前 `TestResult`，继续执行
- `DEBUG_ASSERT_*`：记录失败后抛出 `debug::test::FatalException`，在 TestRunner 的 try-catch 中捕获，安全终止当前用例并执行 `TearDown`

### 4.4 崩溃安全路径

断言失败时的堆栈捕获完全继承现有 `debug::stack_trace` 的 crash-safe 设计：
- Default handler 全程使用 `crash_safe_print` / `crash_safe_vprintf`
- 无堆分配路径用于崩溃上下文
- 正常路径使用 `StackWalker` 的惰性解析

---

## 五、CMake 构建

```cmake
option(DEBUG_BUILD_TESTING "Build the debug::test framework" OFF)

if(DEBUG_BUILD_TESTING OR BUILD_TESTING)
    mylib_add_library(
        NAME debug_test
        SOURCES
            test_registry.cpp
            test_runner.cpp
            test_macros.cpp
    )
    target_link_libraries(mylib_debug_test PUBLIC mylib_debug)

    # 便捷 CMake 函数：类似 gtest_add_tests
    function(debug_add_test TARGET_NAME)
        add_executable(${TARGET_NAME} ${ARGN})
        target_link_libraries(${TARGET_NAME} PRIVATE mylib_debug_test)
        add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
    endfunction()
endif()
```

建议作为 `debug` 库的可选组件，Release 构建默认不包含。

---

## 六、文件规划

```
include/debug/
├── test.hpp              # 胖接口：include 全部测试组件
├── test/
│   ├── test_case.h       # TestCase 基类、TestRegistry
│   ├── test_assertions.h # 断言宏与 ExpectEqImpl 等底层实现
│   ├── test_runner.h     # Init / RunAllTests / 命令行解析
│   └── test_fixture.h    # TestFixture 基类

src/debug/
├── test_registry.cpp     # TestRegistry 单例实现
├── test_runner.cpp       # 运行器、崩溃拦截器注册
└── test_macros.cpp       # 断言宏底层、格式化输出
```

---

## 七、实施检查清单

| # | 任务 | 状态 |
|---|------|------|
| 1 | `test_case.h` — `TestCase` 基类 + `TestRegistry` + 自动注册宏 | ⏳ |
| 2 | `test_fixture.h` — `TestFixture` 基类 + `DEBUG_TEST_F` 宏 | ⏳ |
| 3 | `test_assertions.h` — EXPECT_* / ASSERT_* 宏族 + 堆栈自动附加 | ⏳ |
| 4 | `test_runner.h/cpp` — `Init()` + `RunAllTests()` + 命令行过滤 | ⏳ |
| 5 | 全局崩溃拦截 — POSIX sigaction + Windows SEH | ⏳ |
| 6 | 死亡测试 — `DEBUG_EXPECT_DEATH` 复用 assert_handler 钩子 | ⏳ |
| 7 | CMake 集成 — `debug_add_test()` 函数 + 可选组件 | ⏳ |
| 8 | 示例测试程序 — 演示所有特性 | ⏳ |
| 9 | 与现有 gtest 测试的共存策略 | ⏳ |

---

## 八、与现有设施的复用关系

```
debug::test
    │
    ├── debug::stack_trace      ← 断言失败自动捕获调用栈 (§3.1)
    ├── debug::resolve_symbol   ← 惰性符号解析 (stacktrace 内部)
    ├── debug::crash_safe_*     ← 崩溃拦截器的安全输出路径 (§3.2)
    ├── debug::set_assert_handler  ← 死亡测试的崩溃检测钩子 (§3.3)
    │
    └── [新增] TestRegistry     ← 自动注册机制 (§4.1)
    └── [新增] TestRunner       ← 测试调度与崩溃容错 (§4.3)
```

所有现有 debug 模块的设施保持不动，测试框架作为上层扩展，不修改现有 API。
