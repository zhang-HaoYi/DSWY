# test 开发手册

> 模块文件：`include/debug/test.hpp`（胖接口头，自身无声明无实现，聚合 `debug::test` 四件套）
> 职责：一次引入测试用例、夹具、断言宏族与运行器。
> 交叉链接：[README.md](./README.md)、[debug.md](./debug.md)、[test/test_case.md](./test/test_case.md)、[test/test_fixture.md](./test/test_fixture.md)、[test/test_assertions.md](./test/test_assertions.md)、[test/test_runner.md](./test/test_runner.md)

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

`test.hpp` 是 `debug::test` 测试框架的聚合头，对应源码内 README 所称的测试框架胖接口。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [test/test_case.md](./test/test_case.md) | 用例基类、注册表、`DEBUG_TEST` | 被本头文件引入 |
| [test/test_fixture.md](./test/test_fixture.md) | 夹具基类、`DEBUG_TEST_F` | 被本头文件引入 |
| [test/test_assertions.md](./test/test_assertions.md) | 断言宏族与失败记录 | 被本头文件引入 |
| [test/test_runner.md](./test/test_runner.md) | 参数解析与运行循环 | 被本头文件引入 |
| [debug.md](./debug.md) | 运行期调试设施 | 不被本头文件引入 |

设计要点：

1. 聚合范围是完整测试框架，四个头缺一不可：用例定义、断言、运行互为依赖。
2. 引入路径统一写成 `debug/test/...`，要求 `include/` 在编译器的包含路径上。
3. 框架自带的 `DEBUG_*` 宏进入全局宏空间，宏族清单见 [test/test_assertions.md §4](./test/test_assertions.md)。

## 2. 引入方式与依赖

```cpp
#include <debug/test.hpp>
```

头文件内部引入（全部走 `debug/test/` 前缀，解析后落在 `include/debug/test/`）：

```text
test.hpp
├── "debug/test/test_case.h"        → include/debug/test/test_case.h（用例与注册表）
├── "debug/test/test_fixture.h"     → include/debug/test/test_fixture.h（夹具）
├── "debug/test/test_assertions.h"  → include/debug/test/test_assertions.h（断言宏族）
└── "debug/test/test_runner.h"      → include/debug/test/test_runner.h（运行器）
```

传递依赖：`test_assertions.h` 内部又引入 `<debug/assert.hpp>`，所以 `test.hpp` 自带断言钩子声明。标准库合计 `<memory>`、`<string>`、`<vector>`、`<sstream>`、`<stdexcept>`、`<typeinfo>`。链接目标 `mylib_debug_test`（内部依赖 `mylib_debug`）。

## 3. 类型定义

无自有类型，全部定义在四个子模块：

| 类型 | 定义位置 | 详见 |
|---|---|---|
| `test_case`、`test_factory`、`test_info`、`test_registry` | `include/debug/test/test_case.h` | [test/test_case.md §3](./test/test_case.md) |
| `test_fixture` | `include/debug/test/test_fixture.h` | [test/test_fixture.md §3](./test/test_fixture.md) |
| `assertion_result`、`fatal_exception`、`test_result` | `include/debug/test/test_assertions.h` | [test/test_assertions.md §3](./test/test_assertions.md) |
| `runner_config` | `include/debug/test/test_runner.h` | [test/test_runner.md §3](./test/test_runner.md) |

## 4. API 参考

无自有 API。引入后可用的入口按来源列在下表。

| 符号 | 来源 | 详见 |
|---|---|---|
| `DEBUG_TEST(suite, name)` | `test_case.h` | [test/test_case.md §4.2](./test/test_case.md) |
| `DEBUG_TEST_F(fixture, name)` | `test_fixture.h` | [test/test_fixture.md §4](./test/test_fixture.md) |
| `DEBUG_EXPECT_*`、`DEBUG_ASSERT_*`、`DEBUG_EXPECT_THROW`、`DEBUG_EXPECT_NO_THROW`、`DEBUG_EXPECT_DEATH` | `test_assertions.h` | [test/test_assertions.md §4](./test/test_assertions.md) |
| `debug::test::init` | `test_runner.h` | [test/test_runner.md §4.1](./test/test_runner.md) |
| `debug::test::run_all_tests` | `test_runner.h` | [test/test_runner.md §4.2](./test/test_runner.md) |

## 5. 行为详解

| 项目 | 行为 |
|---|---|
| 宏族与 `NDEBUG` | `test_assertions.h` 的宏没有 `NDEBUG` 分支，Debug、Release 都编译执行；`assert.hpp` 的 `DEBUG_ASSERT` 才随 `NDEBUG` 消失 |
| 注册时机 | `DEBUG_TEST`、`DEBUG_TEST_F` 在静态初始化阶段注册，`main` 之前完成 |
| 执行模型 | `run_all_tests` 逐个 `new` 用例对象，跑完即删，用例间不共享对象状态 |
| 命名空间 | 类型函数在 `debug::test`，宏在全局 |

> ⚠️ 用例顺序是静态注册顺序，跨编译单元的静态初始化顺序没有保证。别写依赖前序用例副作用的测试。

> 💡 一个测试文件的最小结构就是 `#include <debug/test.hpp>`、若干 `DEBUG_TEST` 函数体、一个 `main` 调 `debug::test::init` 加 `run_all_tests`，完整骨架见 §7。

## 6. 旧版兼容接口

无。`init` 支持的 `--debug_filter_msg=` 是命令行旧参数名，见 [test/test_runner.md §5.1](./test/test_runner.md)。

## 7. 完整示例

完整测试文件（已编译核对；`test_runner` 的 SEH 语法在 MinGW 下无法编译，运行输出按源码推导）：

```cpp
#include <debug/test.hpp>

// ① 定义用例，suite 名 math，用例名 adds
DEBUG_TEST(math, adds) {
    DEBUG_EXPECT_EQ(2 + 2, 4);
    DEBUG_ASSERT_TRUE(2 * 2 == 4);
}

// ② 定义带失败的用例，验证失败输出
DEBUG_TEST(math, fails) {
    DEBUG_EXPECT_EQ(1, 2);
}

int main(int argc, char** argv) {
    // ③ 解析命令行并运行全部用例
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
```

预期输出（失败详情的堆栈部分省略）：

```text
[ RUN      ] math.adds
[       OK ] math.adds
[ RUN      ] math.fails
Expected: 1 == 2
  Actual: 1 vs 2
         at main.cpp:12
Expected: 1 == 2
  Actual: 1 vs 2
         at main.cpp:12
[  FAILED  ] math.fails (1 failure)

[==========] 2 tests ran
[  PASSED  ] 1
[  FAILED  ] 1
```

失败消息出现两次：记录时写一次 `stderr`，汇总时再写一次（[test/test_assertions.md §5.2](./test/test_assertions.md)）。

## 8. 常见问题

**`test.hpp` 和 `debug.hpp` 同时引入会不会冲突？** 不会。两者都有 `#pragma once`，`test_assertions.h` 对 `assert.hpp` 的引入是幂等的。实际效果是断言、栈、符号、测试框架全部可用。

**Release 构建下还要跑测试吗？** 断言宏族不受 `NDEBUG` 影响，测试照常执行。但 [stacktrace.md §5.2](./stacktrace.md) 的栈捕获在 Release 下是空实现，失败消息里的堆栈段为空。
