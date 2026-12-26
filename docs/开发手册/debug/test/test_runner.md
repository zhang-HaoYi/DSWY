# test_runner 开发手册

> 模块文件：`include/debug/test/test_runner.h`（声明）+ `src/debug/test/test_runner.cpp`（实现）
> 职责：测试命令行解析、用例执行循环、结果汇总与 Windows 崩溃拦截。
> 交叉链接：[../README.md](../README.md)、[../test.md](../test.md)、[./test_case.md](./test_case.md)、[./test_assertions.md](./test_assertions.md)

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

本模块是测试框架的驱动层：把注册表里的用例跑一遍，输出逐条结果和汇总行。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./test_case.md](./test_case.md) | 用例与注册表 | 本模块遍历 `test_registry::get_tests()` 并创建实例 |
| [./test_assertions.md](./test_assertions.md) | 失败记录 | 本模块持有 `test_result`，事后按列表汇总 |
| [../assert.md](../assert.md) | 断言钩子 | 开跑前安装默认处理器 |
| [../stacktrace.md](../stacktrace.md) | 崩溃现场 | 崩溃与失败的堆栈输出 |

设计要点：

1. `init` 只做命令行，识别到的参数从 `argv` 移除，业务代码拿到的参数是干净的。
2. 执行循环不复用用例对象，每个用例从工厂 `new` 一个，跑完释放。
3. Windows 侧用 SEH 包住用例执行，崩溃记为 `crashed` 而不是让进程直接死；POSIX 侧没有等价拦截。

## 2. 引入方式与依赖

```cpp
#include <debug/test/test_runner.h>
```

头文件内部相对引入：

```text
test_runner.h
├── <string> → runner_config::filter
└── <vector> → 保留引入
```

实现文件 `src/debug/test/test_runner.cpp` 引入五个框架与调试头（`test_runner.h`、`test_assertions.h`、`test_case.h`、`<debug/assert.hpp>`、`<debug/stacktrace.hpp>`）以及 `<algorithm>`、`<cctype>`、`<csetjmp>`、`<csignal>`、`<cstdlib>`、`<cstring>`、`<iostream>`、`<memory>`、`<regex>`、`<sstream>`；`_WIN32` 下再引入 `<windows.h>`。链接目标 `mylib_debug_test`。

T6 ASAN 自拉起管道另由独立目标 `mylib_debug_test_asan`（源 `src/debug/test/asan/asan_pipeline.cpp`、头 `include/debug/test/asan_pipeline.hpp`）提供，仅 `MYLIB_ENABLE_ASAN=ON` 时构建，链接 `mylib_debug_test` 与 `mylib_communication`（`comm::ProcessPipe`）；`mylib_debug` 核心与 `mylib_debug_test` 均不新增 comm 依赖。

## 3. 类型定义

### 3.1 struct runner_config

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `filter` | `std::string` | 空 | 用例全名的通配符过滤，空表示不过滤 |
| `list_tests` | `bool` | `false` | 只列出用例名不执行 |
| `no_stacktrace` | `bool` | `false` | 关闭失败堆栈输出 |
| `asan_test_target` | `std::string` | 空 | `ASAN-TEST-<测试项目>` 的项目名；空表示非 ASAN 子实例 |

## 4. API 参考

### 4.1 命令行解析

```cpp
runner_config init(int* argc, char** argv);
```

| 参数 | 说明 |
|---|---|
| `argc` | `main` 的 `argc` 引用，识别后被改写为剩余参数个数 |
| `argv` | `main` 的 `argv`，识别到的参数就地移除，其余参数前移保持顺序 |

返回值：解析出的 `runner_config`。任一参数为空指针时返回默认配置。

| 命令行参数 | 效果 |
|---|---|
| `--debug_filter=<pattern>` | `config.filter = pattern` |
| `--debug_filter_msg=<pattern>` | 同上（旧参数名，见 §6） |
| `--debug_list_tests` | `config.list_tests = true` |
| `--debug_no_stacktrace` | `config.no_stacktrace = true` |
| `ASAN-TEST-<测试项目>` | `config.asan_test_target = <测试项目>`（项目名非空才识别；从业务 `argv` 移除并透传给 ASAN 子实例） |

处理流程（与实现一致）：从下标 1 起线性扫描 `argv`，逐个与五个前缀比对；命中就把值写进配置，未命中的参数写回 `argv` 的紧凑位置；最后 `*argc` 置为剩余个数。`init` 同时缓存解析结果、自身项目名与透传参数，供 ASAN 父实例拉起钩子使用。

### 4.2 运行

```cpp
int run_all_tests();
int run_all_tests(const runner_config& config);
```

| API | 说明 |
|---|---|
| `run_all_tests()` | 等价于 `run_all_tests(runner_config{})`，跑全部用例并开堆栈 |
| `run_all_tests(config)` | 按配置过滤、列表或执行 |

返回值：`0` 表示没有失败也没有崩溃（含零个用例被执行的情形），`1` 表示存在失败或崩溃。

处理流程（`run_all_tests(config)`，与实现一致）：

0. 仅 `DSWY_ASAN_ACTIVE` 启用态：若 `config.asan_test_target` 与 `init` 缓存值均为空（父实例）且已注册拉起钩子，则直接返回父实例 ASAN 管道结果，不再执行本地用例，详见 §5.6；收到指令的子实例与关闭态不进入本步。
1. Windows 下 `SetUnhandledExceptionFilter(global_exception_filter)`，进程级兜底见 §5.4。
2. `install_default_assert_handler()` 覆盖当前断言处理器。
3. `set_stacktrace_enabled(!config.no_stacktrace)`。
4. `list_tests` 为真时打印全部用例全名（不应用过滤），返回 `0`。
5. 遍历注册表：`wildcard_match(config.filter, 全名)` 不匹配则跳过；匹配则计数、工厂创建实例、回填套件名与用例名、打印 `[ RUN      ]` 行。
6. Windows 用 `run_test_with_seh_raw` 包住执行，SEH 异常置 `result.crashed`；POSIX 直接调 `run_test_case`。
7. 按结果打 `[       OK ]`、`[  FAILED  ]` 或 `[  CRASHED ]` 行。
8. 打印汇总行，按 §5.5 返回。

## 5. 行为详解

### 5.1 过滤规则

匹配对象是用例全名 `suite_name + "." + test_name`，通配符语义（`wildcard_match`，与实现一致）：

| 字符 | 含义 | 示例 |
|---|---|---|
| `*` | 任意长度任意字符 | `math.*`、`*.adds` |
| `?` | 单个字符 | `mat?.adds` |
| 其他 | 字面匹配 | `math.adds` |

匹配是带回溯的单遍算法，模式尾部多余的 `*` 合法。`list_tests` 模式不应用过滤，列出全部用例。

### 5.2 用例执行序列

`run_test_case` 的调用序列与异常路径（与实现一致）：

| 阶段 | 正常 | `fatal_exception` | `std::exception` | 其他异常 |
|---|---|---|---|---|
| `set_up()` | 执行 | 落入对应捕获分支 | 同左 | 同左 |
| `test_body()` | 执行 | 已由断言记入 `failures` | 记 `Unexpected exception: <what>` | 记 `Unexpected non-standard exception` |
| `tear_down()` | 执行一次 | 捕获分支里补调一次 | 补调一次 | 补调一次 |
| `tear_down()` 自身抛异常 | 不适用 | 记 `TearDown threw exception` | 被内层 `catch (...)` 吞掉 | 同左 |

进入时 `set_current_test_result(&result)`，离开时置回 `nullptr`。

> ⚠️ `test_body` 或 `set_up` 抛标准异常时，运行器会在捕获分支里补调 `tear_down`；如果第一次 `tear_down` 自己抛了 `std::exception`，外层捕获会再调一次 `tear_down`。夹具清理要写成可重复执行（与实现一致）。

> ⚠️ Windows 下 SEH 崩溃让 `run_test_case` 中途跳出，函数末尾的 `set_current_test_result(nullptr)` 不会执行，指针在下一个用例开始时才被覆盖。崩溃之后、下一个用例之前不要在别的线程里触发断言（与实现一致）。

### 5.3 输出格式

| 行 | 写到 | 时机 |
|---|---|---|
| `[ RUN      ] <全名>` | `stdout` | 执行前 |
| `[       OK ] <全名>` | `stdout` | 无失败无崩溃 |
| `[  FAILED  ] <全名> (N failures)` | `stdout` | `failures` 非空 |
| `[  CRASHED ] <全名>` | `stdout` | `result.crashed` |
| `CRASH: <消息>` | `stderr` | 崩溃时 |
| 失败消息加堆栈 | `stderr` | 汇总时逐条再打印一次 |
| `[==========] N tests ran` | `stdout` | 结束 |
| `[  PASSED  ] n` | `stdout` | 结束 |
| `[  FAILED  ] n` / `[  CRASHED ] n` | `stdout` | 对应计数大于 0 才打印 |

失败消息的第一次打印发生在 [./test_assertions.md §5.2](./test_assertions.md)，汇总时的第二次与之重复，以汇总那次为准。

### 5.4 崩溃拦截

| 平台 | 机制 | 崩溃后 |
|---|---|---|
| Windows | `run_test_with_seh_raw` 的 `__try` / `__except` 捕获 SEH 异常，过滤函数 `capture_exception_message` 按异常码写线程局部 256 字节缓冲 | 记 `crashed`，用例继续判定为 `[  CRASHED ]`，进程继续 |
| Windows（进程级） | `global_exception_filter`（未处理异常过滤器） | 打印 `[ UNHANDLED EXCEPTION ]` 加栈后按 `EXCEPTION_EXECUTE_HANDLER` 终止进程 |
| POSIX | `run_test_with_signal` 直接调 `run_test_case` | 无信号拦截，段错误等直接终止进程，源码留有 `sigsetjmp` 扩展点 |

崩溃消息映射（`capture_exception_message`，与实现一致）：

| 异常码 | 消息 |
|---|---|
| `EXCEPTION_ACCESS_VIOLATION` | `access violation` |
| `EXCEPTION_ARRAY_BOUNDS_EXCEEDED` | `array bounds exceeded` |
| `EXCEPTION_BREAKPOINT` | `breakpoint` |
| `EXCEPTION_DATATYPE_MISALIGNMENT` | `datatype misalignment` |
| `EXCEPTION_FLT_DIVIDE_BY_ZERO`、`EXCEPTION_INT_DIVIDE_BY_ZERO` | `divide by zero` |
| `EXCEPTION_ILLEGAL_INSTRUCTION` | `illegal instruction` |
| `EXCEPTION_IN_PAGE_ERROR` | `in page error` |
| `EXCEPTION_INVALID_DISPOSITION` | `invalid disposition` |
| `EXCEPTION_NONCONTINUABLE_EXCEPTION` | `noncontinuable exception` |
| `EXCEPTION_PRIV_INSTRUCTION` | `privileged instruction` |
| `EXCEPTION_STACK_OVERFLOW` | `stack overflow` |
| 其他 | `unknown exception` |

汇总时该消息加 `CRASH: ` 前缀写入 `crash_message` 并打印。

> ⚠️ Windows 的崩溃拦截用 MSVC 的 `__try` / `__except` 语法（`run_test_with_seh_raw`），MinGW g++ 编译 `test_runner.cpp` 直接报错（g++ 15.2 实测）。Windows 下构建 `mylib_debug_test` 需用 MSVC；`mylib_debug` 的断言、栈、符号部分 MinGW 可编译。

### 5.5 返回值与计数

| 场景 | 返回 |
|---|---|
| 全部用例通过 | `0` |
| 存在失败（`failed > 0`） | `1` |
| 存在崩溃（`crashed > 0`） | `1` |
| 过滤后零个用例被执行 | `0` |
| `list_tests` | `0` |

> ⚠️ `run_all_tests` 第 2 步无条件安装默认断言处理器，业务代码先前注册的钩子被顶掉。要在测试里用自定义钩子，在 `run_all_tests` 之后再注册。

> ⚠️ 过滤写错时一个用例都不会跑，退出码仍是 `0`。CI 里先用 `--debug_list_tests` 核对匹配范围，或在脚本里断言 `[==========]` 行的计数。

> 💡 要在程序里按条件跑子集，自己填 `runner_config` 传给重载，不必走命令行，见 §7。

### 5.6 ASAN 自拉起管道（T6）

`DSWY_ENABLE_ASAN` 是规范入口（别名 `MYLIB_ENABLE_ASAN`，`cmake/Variables.cmake` 登记并全局下发 `MYLIB_ASAN_ACTIVE=1`，规范名 `DSWY_ASAN_ACTIVE`；根 `CMakeLists.txt` 按编译器分别下发 MSVC `/fsanitize=address` 与 `/RTC1`、`/INCREMENTAL` 摘除，或 GCC/Clang `-fsanitize=address -fno-omit-frame-pointer`）。判定多配置感知，不再依赖 `CMAKE_BUILD_TYPE STREQUAL "Debug"`，因此 VS 多配置与 Ninja 单配置下开关均生效。

按 C10 用户裁定，拉起自身复用库的 ipc 通讯分支 `communication/comm`（`comm::ProcessPipe` 三管道），不做裸 `CreateProcessW` 拼装。因 debug 引入 comm 构建依赖，ASAN 功能经独立 cmake 目标与 debug 核心分离：框架目标名核实为 `mylib_debug_test`（`src/debug/test/CMakeLists.txt`），ASAN 目标定名 `mylib_debug_test_asan`，仅在启用态构建；`mylib_debug` 核心与 `mylib_debug_test` 不新增 comm 依赖，关闭态链接集与现状一致。

执行链路：

1. `tests/CMakeLists.txt` 在启用态以 `WHOLE_ARCHIVE` 挂入 `mylib_debug_test_asan`，其静态初始化调用 `set_asan_launch_handler` 注册父实例钩子，并在 `init`/`run_all_tests` 既有 argv 通道上识别 `ASAN-TEST-<测试项目>`。既有测试 `main`（init + run_all_tests 骨架）零修改兼容。
2. 子实例（收到指令）：走原逻辑跑真测试，`--debug_filter` 等既有参数行为不变。
3. 父实例（未收到指令、启用态、钩子已注册）：经 `comm::ProcessPipe` 拉起自身可执行路径，透传原参数并追加 `ASAN-TEST-<自身测试项目>`；不执行本地用例。
4. `ProcessPipe::read_output`/`read_error` 为消费型接口且读线程在子进程退出后冲刷管道，因此等待退出（有界超时）后留 50ms flush 窗口，再循环排空 stdout 与 stderr；stdout 转发到父进程标准输出；stderr 仅在未检出 ASAN 报告时透传，避免报告原文污染外层父实例判定。
5. 解析 stderr 含 `ERROR: AddressSanitizer` 即判失败返回 1；未检出时按子实例退出码返回。超时同样返回 1，`pipe.stop()` 负责回收残留进程与句柄。

开态注入验证：`tests/debug/test_asan_pipeline.cpp` 注册 `test_asan_pipeline`（两态：指令解析与报告检测单元测试），启用态另注册 `test_asan_pipeline_injected`（环境变量 `DSWY_ASAN_PIPELINE_TEST_LIVE=1`（兼容旧键 `MYLIB_ASAN_PIPELINE_TEST_LIVE`）门控，避免普通运行递归自拉起）。该用例先以 `DSWY_ASAN_TEST_INJECT_REPORT=0`（兼容旧键 `MYLIB_ASAN_TEST_INJECT_REPORT`） 验证正常自拉起返回 0，再置 `1` 令子实例向 stderr 写一条 `ERROR: AddressSanitizer: injected report for pipeline test` 并以 1 退出，断言父实例检出并返回 1。此注入开关仅存在于 `mylib_debug_test_asan` 目标，关闭态不编译。

## 6. 旧版兼容接口

`--debug_filter_msg=<pattern>` 是保留的旧参数名，效果与 `--debug_filter=` 相同，写入同一个 `config.filter` 字段。同时出现时，命令行里靠后的那个生效。新代码统一用 `--debug_filter=`。

## 7. 完整示例

带过滤与列表的测试入口（已编译核对；运行输出按源码推导）：

```cpp
#include <debug/test.hpp>

DEBUG_TEST(sample, one) { DEBUG_EXPECT_TRUE(true); }
DEBUG_TEST(sample, two) { DEBUG_EXPECT_TRUE(true); }

int main(int argc, char** argv) {
    // ① 解析命令行，识别到的参数已从 argv 移除
    auto config = debug::test::init(&argc, argv);

    // ② 程序化收窄：只跑 sample.two
    if (config.filter.empty()) {
        config.filter = "sample.two";
    }

    // ③ 运行并返回退出码
    return debug::test::run_all_tests(config);
}
```

命令行用法：

```bash
./test_app --debug_filter="sample.*"          # 只跑 sample 套件
./test_app --debug_list_tests                 # 只列用例名
./test_app --debug_filter="sample.two" --debug_no_stacktrace
```

预期输出（第一种调用）：

```text
[ RUN      ] sample.two
[       OK ] sample.two

[==========] 1 test ran
[  PASSED  ] 1
```

## 8. 常见问题

**想按名字跑一个用例，参数怎么写？** 用全名 `suite.test` 配 `--debug_filter=`，例如 `--debug_filter="math.adds"`。注意 `list_tests` 模式会忽略过滤，列出的是全部用例。

**POSIX 下测试段错误，为什么没有 `[  CRASHED ]`？** POSIX 分支没有信号拦截，进程直接终止，见 §5.4。当前要捕获得自己接信号，源码里 `sigsetjmp` 是留白的扩展点。

**失败的堆栈怎么关？** `--debug_no_stacktrace`，或代码里设 `runner_config config; config.no_stacktrace = true;` 后传给重载。注意这只影响 `debug::test` 的失败堆栈字段，`debug::print_stack_trace` 等独立接口不受影响。

**为什么 ASAN 启用态下运行一次测试会多一个子进程？** 启用态的无指令实例作为父实例，经 `comm::ProcessPipe` 拉起自身并传 `ASAN-TEST-<测试项目>`，由子实例跑真测试、父实例解析 stderr 的 AddressSanitizer 报告；`DSWY_ENABLE_ASAN=OFF` 时无此行为，见 §5.6。