# debug 分支开发手册

> 适用范围：`My_lib/include/debug/`（声明）与 `My_lib/src/debug/`（实现）。本手册树以源码为唯一事实来源整理。本次交付范围收窄为 debug 分支，`message` 等依赖模块不在范围内。示例代码经 MinGW g++ 15.2（-std=c++17）编译核对，测试框架示例的运行输出按源码推导（原因见 [test/test_runner.md §5.4](test/test_runner.md)）。文中路径自仓库根相对。

**目录**

1. [分支职责](#1-分支职责)
2. [文件清单](#2-文件清单)
3. [引入关系](#3-引入关系)
4. [公共约定](#4-公共约定)
5. [最小开始](#5-最小开始)
6. [模块分工速查](#6-模块分工速查)
7. [依赖与平台](#7-依赖与平台)
8. [手册使用建议](#8-手册使用建议)

## 1 分支职责

debug 分支提供两组能力。第一组是运行期调试设施：断言钩子注册与拦截、调用栈捕获与打印、地址符号解析，以及断言、信号处理器可用的崩溃安全输出。第二组是 `debug::test` 单元测试框架：用例定义与自动注册、夹具、EXPECT 与 ASSERT 两档断言、命令行过滤与结果汇总、Windows 下的 SEH 崩溃拦截。T3 另提供两个跨模块共享原语：统一 env 解析 [env.md](env.md) 与退出期安全写 [exit_io.md](exit_io.md)。T5 新增进程内崩溃语境诊断 [crash_context.md](crash_context.md)：VEH 现场报告、可选符号服务器、栈内存启发式兜底与 POSIX 两处留白补全；13 份诊断日志结论沉淀于该手册第 7 节。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 命名空间 | 类型与函数在 `debug`，测试框架在 `debug::test`，崩溃安全输出在 `debug::detail` |
| Release 行为 | `DEBUG_ASSERT` 与栈捕获在 `NDEBUG` 下为空实现，其余 API 照常工作 |
| 输出目标 | 断言现场与失败详情写 `stderr`，用例状态与汇总行写 `stdout` |
| 断言处理器 | 全局单槽位，返回 `true` 继续执行、`false` 中断 |
| 失败档位 | `DEBUG_EXPECT_*` 记录后继续，`DEBUG_ASSERT_*` 抛 `fatal_exception` 终止用例体 |
| 崩溃语境 | 进程内监视器保持原崩溃语义（Windows 返回 `EXCEPTION_CONTINUE_SEARCH`，POSIX 重抛信号），符号服务器默认关闭 |

## 2 文件清单

### 2.1 声明文件（include/debug）

| 源文件 | 手册 | 说明 |
|---|---|---|
| `debug.hpp` | [debug.md](debug.md) | 调试设施胖接口，聚合 assert、stacktrace、symbol |
| `assert.hpp` + `src/debug/assert.cpp` | [assert.md](assert.md) | 断言处理器、`debug_assertion_failed`、`DEBUG_ASSERT` |
| `stacktrace.hpp` + `src/debug/stacktrace*.cpp` | [stacktrace.md](stacktrace.md) | 调用栈捕获、格式化、崩溃安全输出 |
| `symbol.hpp` + `src/debug/symbol*.cpp` | [symbol.md](symbol.md) | 地址到函数名、文件、行号的解析 |
| `test.hpp` | [test.md](test.md) | 测试框架胖接口，聚合 `debug/test/` 四件套 |
| `test/test_case.h` + `src/debug/test/test_registry.cpp` | [test/test_case.md](test/test_case.md) | 用例基类、注册表、`DEBUG_TEST` |
| `test/test_fixture.h` | [test/test_fixture.md](test/test_fixture.md) | 夹具基类、`DEBUG_TEST_F`（header-only） |
| `test/test_assertions.h` + `src/debug/test/test_macros.cpp` | [test/test_assertions.md](test/test_assertions.md) | 断言宏族、失败记录、异常与死亡断言 |
| `test/test_runner.h` + `src/debug/test/test_runner.cpp` | [test/test_runner.md](test/test_runner.md) | 命令行解析、运行循环、崩溃拦截 |
| `env.hpp` | [env.md](env.md) | 统一 env 解析：真值表、原始值与规范化读取 |
| `exit_io.hpp` | [exit_io.md](exit_io.md) | 退出期安全写共享原语：一次性闸门 + 文件句柄 |
| `crash_context.hpp` + `src/debug/crash_context*.cpp` | [crash_context.md](crash_context.md) | 崩溃语境报告：VEH 现场、可选符号服务器、栈兜底扫描、POSIX 留白补全 |

`include/debug/README.md` 是源码自带说明文档，属背景资料，不生成模块手册。它与实现曾有两处出入（"Release 下内部逻辑自动为空"的过宽表述、指向 `docs/debug/` 的失效路径），现已与本手册同轮对齐：Release 行为按 §4 对照表口径写明（仅 `DEBUG_ASSERT` 与栈捕获为空实现，其余 API 照常工作），手册路径改指 `docs/开发手册/debug/`。以本手册为准的口径不变。

### 2.2 实现与构建（src/debug）

| 源文件 | 归属 |
|---|---|
| `assert.cpp` | 并入 [assert.md](assert.md) |
| `stacktrace.cpp`、`stacktrace_win.cpp`、`stacktrace_posix.cpp` | 并入 [stacktrace.md](stacktrace.md)（平台捕获分文件） |
| `symbol.cpp`（空桩）、`symbol_win.cpp`、`symbol_posix.cpp` | 并入 [symbol.md](symbol.md) |
| `crash_context.cpp`、`crash_context_win.cpp`、`crash_context_posix.cpp` | 并入 [crash_context.md](crash_context.md)（平台处理器分文件） |
| `test/test_registry.cpp` | 并入 [test/test_case.md](test/test_case.md) |
| `test/test_macros.cpp` | 并入 [test/test_assertions.md](test/test_assertions.md) |
| `test/test_runner.cpp` | 并入 [test/test_runner.md](test/test_runner.md) |
| `src/debug/CMakeLists.txt` | 目标 `dswy_debug`，平台源选择与链接配置 |
| `src/debug/test/CMakeLists.txt` | 目标 `dswy_debug_test`，测试框架可选组件 |

`src/debug/CMakeLists.txt` 用 `dswy_add_library(NAME debug ...)` 建目标 `dswy_debug`（`mylib_add_library` 为别名区转发旧名），`DEPENDS message`，Windows 加链 `dbghelp`，UNIX 加链 `${CMAKE_DL_LIBS}`。测试框架由规范选项 `DSWY_BUILD_TESTING`（默认 `OFF`，与历史入口 `DEBUG_BUILD_TESTING` 双向同步）或 `DSWY_BUILD_TESTS` 控制是否 `add_subdirectory(test)`；统合入口为 `cmake/DSWYDebugConfig.cmake` 与 `include/debug/debug_config.hpp`，`cmake/Variables.cmake` 末尾追加 DSWY_* 派生别名。rhi 侧调试层唯一入口与全部调试/性能旁路开关的统一映射表见 [rhi/debug 统一映射表](../rhi/debug/README.md)。

### 2.3 手册文件

共 13 个文件：本 README 加 12 本模块手册，目录树与源码树同构（`debug/` 根加 `debug/test/` 子目录）。

### 2.4 测试目标（tests/debug）

测试层级镜像源码树放在 `tests/debug/`（STANDARDS §4.3），全部经 `dswy_add_simple_test` 注册 CTest（STANDARDS §4.5），输出到 `build/tests/<构建类型>/debug/`；聚合目标 `test_debug`（STANDARDS §4.6）覆盖本目录全部目标：

| 目标 | 源文件 | 覆盖 |
|---|---|---|
| `test_debug_test_sample` | `tests/debug/test_debug_test_sample.cpp` | 框架样例：断言、夹具、异常、死亡测试（自 `tests/misc/` 迁入） |
| `test_assert` | `tests/debug/test_assert.cpp` | 断言处理器注册/卸载/字段传递、`DEBUG_ASSERT` 宏（仅未定义 `NDEBUG` 时注册该用例） |
| `test_stacktrace` | `tests/debug/test_stacktrace.cpp` | 栈捕获帧、`to_string` 格式、`print` 冒烟（Debug / Release 两态分支） |
| `test_symbol` | `tests/debug/test_symbol.cpp` | 空地址解析失败、有效地址解析自洽（成功须有字段、失败不写脏）、Windows 系统 DLL 导出符号正向路径、重复调用结果稳定 |
| `test_env_primitives` | `tests/debug/test_env_primitives.cpp` | 统一真值表、原始值与规范化读取、`DSWY_DEBUG_LOG_LEVEL` 生效（兼容旧键 `MYLIB_DEBUG_LOG_LEVEL`）、级别到 print_type 映射（后两项仅调试层开启态） |
| `test_joint_debug_layer` | `tests/debug/test_joint_debug_layer.cpp` | T4 两层同开不变量：三宏相等（静态＋运行时）、开态 RHI 分配点栈／NN 回退发生点栈／profile 产出同时成立、关闭态零输出反证 |
| `test_crash_context` | `tests/debug/test_crash_context.cpp` | T5 崩溃语境：类别名映射、合成 AV 现场字段断言、故障页查询、栈兜底扫描、符号服务器可选、监视器生命周期与合成现场注入 |
| `test_asan_pipeline` | `tests/debug/test_asan_pipeline.cpp` | T6 ASAN 自拉起管道：`ASAN-TEST-<测试项目>` 指令解析与报告检测（两态），启用态另以 `test_asan_pipeline_injected` 验证 comm::ProcessPipe 自拉起与注入故障检出 |

回归构建：`cmake --build build --target test_debug`；聚焦运行：`ctest --test-dir build -C Debug -R "test_debug|test_assert|test_stacktrace|test_symbol"`。条件式基线：`test_debug_test_sample` 仅在**显式定义 `NDEBUG`** 的构建（如手工加 `/DNDEBUG`）下因死亡测试依赖 `DEBUG_ASSERT` 必失败；本仓 Release 配置并不定义 `NDEBUG`（`cmake/Variables.cmake` 未下发该宏，2026-12-17 实测 Release 7/7 通过），Debug 下绿（见 CHANGELOG 挂账口径）。

## 3 引入关系

```text
assert.hpp / stacktrace.hpp / symbol.hpp     运行期调试设施：断言、栈、符号
        ↓
debug.hpp                                    调试设施胖接口

test/test_case.h ─→ test/test_fixture.h      用例与夹具
test/test_assertions.h ─→ <debug/assert.hpp> 断言宏族（依赖断言钩子）
test/test_runner.h                           运行器
        ↓
test.hpp                                     测试框架胖接口
```

用户侧引入（`include/` 需在包含路径上）：

```cpp
#include <debug/debug.hpp>   // 断言 + 栈回溯 + 符号解析
#include <debug/test.hpp>    // 单元测试框架（内部已带 <debug/assert.hpp>）
```

## 4 公共约定

断言处理器签名与返回语义（定义位置 `include/debug/assert.hpp`）：

| 项 | 取值 | 说明 |
|---|---|---|
| `assert_callback` | `bool(const char*, const char*, int, const char*)` | 参数依次为表达式、文件、行号、消息 |
| 返回 `true` | 继续执行 | 默认处理器返回此值 |
| 返回 `false` | 中断 | MSVC `__debugbreak()`，其他平台 `std::abort()` |

构建模式对照（跨模块一致）：

| API | Debug（无 `NDEBUG`） | Release（`NDEBUG`） |
|---|---|---|
| `DEBUG_ASSERT` | 失败进处理器 | 编译为空 |
| `debug_assertion_failed` | 进处理器 | 照常进处理器 |
| `stack_trace` 捕获 | 真实帧 | 0 帧，输出为空 |
| `resolve_symbol` | 正常 | 正常 |
| `DEBUG_EXPECT_*` 等测试宏 | 正常 | 正常（无 `NDEBUG` 分支） |

输出目标：

| 输出 | 目标 | 时机 |
|---|---|---|
| 断言默认处理器的现场与堆栈 | `stderr` | 断言触发时 |
| 测试失败消息与堆栈 | `stderr` | 记录时与汇总时各一次 |
| `[ RUN      ]`、`[       OK ]` 等状态行 | `stdout` | 用例执行各阶段 |
| 汇总行 `[==========]` | `stdout` | 运行结束 |

线程约定：测试结果上下文与堆栈开关是 thread_local；断言处理器槽位是无锁全局指针；崩溃安全输出不加锁不分配堆。env 解析真值表统一为 1/on/enable/true/yes（见 [env.md §5.1](env.md)）；退出期写只走 [exit_io.md](exit_io.md) 共享原语，不走 message。

## 5 最小开始

CMake（目标名以 `src/debug/CMakeLists.txt` 为准）：

```cmake
target_link_libraries(your_app PRIVATE
    dswy_debug)           # 断言、栈回溯、符号解析（旧名 mylib_debug 由别名区保留）

# 测试框架需 DSWY_BUILD_TESTING（兼容 DEBUG_BUILD_TESTING）或 DSWY_BUILD_TESTS 打开构建
target_link_libraries(your_test PRIVATE
    dswy_debug_test)      # 内部依赖 dswy_debug
```

语言标准：源码使用嵌套命名空间 `namespace debug::test`（C++17 起），`dswy_add_library` 实际设定的标准未核对（见待确认清单）。

最小示例（已编译运行）：

```cpp
#include <debug/debug.hpp>
#include <iostream>

int main() {
    // ① 安装默认断言处理器，失败时打印现场与调用栈
    debug::install_default_assert_handler();

    // ② 业务检查失败时触发断言，程序继续执行
    int fd = -1;
    DEBUG_ASSERT(fd >= 0, "open failed");

    // ③ 随时打印调用栈
    debug::print_stack_trace(1);
    std::cout << "still running\n";
    return 0;
}
```

预期输出（Debug 构建，栈内容随环境变化）：

```text
[ASSERT] open failed (fd >= 0)
         at main.cpp:9
[STACKTRACE]
  ...
still running
```

易错点：

- 不装处理器直接调 `debug_assertion_failed` 不会打印也不会中断，处理器槽位为空时函数直接返回。
- Release 构建下第 ③ 步无输出，`DEBUG_ASSERT` 也消失；要保留的检查显式调 `debug_assertion_failed`。
- POSIX 上标准 `assert()` 不经过本框架，拦截点是留白的扩展点。

## 6 模块分工速查

| 需求 | 去哪 |
|---|---|
| 断言拦截、自定义断言处理 | [assert.md](assert.md) |
| 打印或格式化调用栈 | [stacktrace.md](stacktrace.md) |
| 地址解析成函数名、源码位置 | [symbol.md](symbol.md) |
| 断言或信号处理器里的安全输出 | [stacktrace.md §4.4](stacktrace.md) |
| 写单元测试用例 | [test/test_case.md](test/test_case.md) |
| 多用例共享准备清理逻辑 | [test/test_fixture.md](test/test_fixture.md) |
| 断言、异常与死亡断言 | [test/test_assertions.md](test/test_assertions.md) |
| 测试入口、命令行过滤、结果汇总 | [test/test_runner.md](test/test_runner.md) |

## 7 依赖与平台

依赖树：

```text
dswy_debug_test ──── dswy_debug ──── dswy_message（CMake DEPENDS）
    │                     │
    │                     ├─ Windows：dbghelp（符号解析）
    │                     └─ POSIX：dl（dladdr）
    └─ Windows：dbghelp
```

平台差异：

| 能力 | Windows | Linux / macOS |
|---|---|---|
| 栈捕获 | `CaptureStackBackTrace`，上限 64 帧 | `backtrace()`，上限 128 帧 |
| 符号解析 | `SymFromAddr` 加 `SymGetLineFromAddr64`，有 PDB 时给源码行号 | `dladdr` 加 `__cxa_demangle`，行号恒 0，文件名是模块路径 |
| 标准 `assert()` 拦截 | MSVC CRT 报告钩子（`_CRT_ASSERT`） | 未实现，扩展点 |
| 测试崩溃拦截 | SEH，崩溃记为 `CRASHED` 后进程继续 | 无拦截，信号直接终止进程 |
| 测试崩溃拦截的编译器要求 | MSVC（`__try` / `__except`），MinGW g++ 编译报错 | 不适用 |
| 崩溃安全输出 | `WriteFile(STD_ERROR_HANDLE)` | `write(STDERR_FILENO)` |
| 崩溃安全输出的链接 | 无额外依赖 | 无额外依赖 |

## 8 手册使用建议

- 写业务调试代码：第 5 节起步，断言细节看 [assert.md §4](assert.md)，栈与符号看 [stacktrace.md §4](stacktrace.md) 与 [symbol.md §4](symbol.md)。
- 写单元测试：[test/test_case.md §4](test/test_case.md) 定义用例，[test/test_assertions.md §4](test/test_assertions.md) 查断言宏，[test/test_runner.md §4](test/test_runner.md) 配置入口。
- 排查测试与断言的怪行为：各手册第 5 章是行为矩阵与易错点，`> ⚠️` 是实现核对过的坑，`> 💡` 是用法提示。手册签名逐字取自源码，改源码后以源码为准。

交付说明：按用户最高约束，本次以"无既有样例手册"为前提，采用默认体例编写，体例与 `docs/开发手册/ui` 下既有手册一致。事实来源为 `include/debug/`（只读）与其衍生实现、构建文件 `src/debug/`。手册树未覆盖范围为 `message` 等分支与 `dswy_add_library` 的定义。

> 待确认清单（全分支汇总）：
> 1. `dswy_add_library` 的实现、产物类型与语言标准未核对（不在授权读取范围）；目标名 `dswy_debug`、`dswy_debug_test` 取自构建文件中的显式引用。
> 2. CMake `DEPENDS message` 指向的 `message` 模块交叉行为未核对。
> 3. 示例已用 MinGW g++ 15.2 编译核对；assert、stacktrace、symbol、test_case、debug 的示例已运行验证。test、test_assertions、test_runner 与 test_fixture 的示例因 `test_runner.cpp` 的 MSVC SEH 语法在 MinGW 下无法链接运行，输出按源码推导。
> 4. `include/debug/README.md` 与实现的差异（Release 行为描述、手册路径）已修复，现状与本手册一致，见 §2.1。
> 5. POSIX 的 `__assert_fail` 拦截与信号级崩溃拦截是源码注释中的扩展点，现状不生效。