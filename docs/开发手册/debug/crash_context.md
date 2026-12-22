# crash_context 开发手册

> 适用范围：`include/debug/crash_context.hpp`（声明）与 `src/debug/crash_context.cpp`、`src/debug/crash_context_win.cpp`、`src/debug/crash_context_posix.cpp`（实现）。
> 职责：进程内崩溃语境诊断——VEH 现场报告、可选符号服务器、栈内存启发式兜底、POSIX 信号与断言拦截留白补全。外部调试器工具形态不进库 API，其诊断结论沉淀于第 7 节。
> 交叉链接：[README.md](./README.md)、[stacktrace.md](./stacktrace.md)、[symbol.md](./symbol.md)、[exit_io.md](./exit_io.md)、测试 [test_crash_context.cpp](../../../tests/debug/test_crash_context.cpp)。

目录

1. [模块定位](#1-模块定位)
2. [类型定义](#2-类型定义)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [符号服务器可选机制](#5-符号服务器可选机制)
6. [POSIX 两处留白补全](#6-posix-两处留白补全)
7. [13 份诊断日志结论沉淀](#7-13-份诊断日志结论沉淀)
8. [测试与验证](#8-测试与验证)
9. [易错点](#9-易错点)

## 1. 模块定位

本模块把原先仓库内 `include/debug/diag后期增强参考/` 中的进程内崩溃诊断能力吸收进 debug 主分支。吸收范围与排除范围如下：

| 吸收项 | 落地位置 | 说明 |
|---|---|---|
| VEH 进程内现场报告 | `crash_context_win.cpp` | AV 读/写/DEP、故障地址页状态、故障模块加 RVA、Rip/Rsp/Rbp、带行号栈、不吞异常 |
| 栈证据复用 | `crash_context.cpp` | 统一复用 `debug::stack_trace`，不另起栈回溯实现；行号来自 `debug::symbol` 的符号解析 |
| 符号服务器接入 | `crash_context_win.cpp` | `srv*` 微软公开符号服务器与 `SymRefreshModuleList`，默认关闭 |
| 栈内存启发式兜底 | `crash_context_win.cpp` | 常规栈回溯无帧时从 Rsp 扫描可执行页候选返回地址 |
| POSIX 两处留白 | `crash_context_posix.cpp` | 信号崩溃拦截与 `__assert_fail` 拦截 |
| 外部调试器工具形态 | 不进库 API | dbgmon.exe 属工具源码，只沉淀第 7 节结论，不吸收为库接口 |

崩溃栈复用 [stacktrace.md](./stacktrace.md) 的捕获与 [symbol.md](./symbol.md) 的行号解析；报告文本经 [exit_io.md](./exit_io.md) 所述的崩溃安全输出通道写出，不在处理器内走 message 日志子系统。

## 2. 类型定义

| 类型 | 字段或取值 | 说明 |
|---|---|---|
| `AccessKind` | `none`、`read`、`write`、`dep`、`other` | 访问违例类别，与 Windows `ExceptionInformation[0]` 的 0/1/8 对齐 |
| `CrashSymbolOptions` | `enable_symbol_server`、`cache_dir`、`server_url` | 缺省 `enable_symbol_server=false`，不触网 |
| `CrashReport` | `exception_code_`、`access_kind_`、`fault_address_` | 异常码、类别、故障地址 |
| `CrashReport` | `page_query_ok_`、`page_state_`、`page_protect_`、`page_base_`、`page_region_size_` | 页状态查询结果，POSIX 恒 `false` |
| `CrashReport` | `faulting_module_`、`faulting_rva_` | 故障模块名与模块内偏移 |
| `CrashReport` | `rip_`、`rsp_`、`rbp_` | 故障线程上下文，x86 对应 Eip/Esp/Ebp |
| `CrashReport` | `stack_text_`、`scenario_` | 栈证据文本与场景标签 |

成员一律蛇形加尾下划线；类大驼峰；枚举值蛇形小写；无新增宏。

## 3. API 参考

| 函数或方法 | 签名要点 | 语义 |
|---|---|---|
| `access_kind_name` | `const char*(AccessKind)` | 类别到稳定可读名，报告与断言共用 |
| `build_crash_report` | 由异常码、类别码、故障地址、Rip/Rsp/Rbp、异常地址、场景标签构建 `CrashReport` | VEH 与单测共用同一入口，保证字段口径一致；栈证据内部复用 `debug::stack_trace` |
| `query_fault_page` | `bool(const void*, CrashReport&)` | Windows 走 `VirtualQueryEx` 填页状态；POSIX 无等价接口返回 `false` |
| `scan_stack_memory` | `std::string(const void*, std::size_t=160)` | 从合法栈指针扫描可执行页候选返回地址，上限 24 条；非法栈区直接返回空串 |
| `initialize_symbol_server` | `bool(const CrashSymbolOptions&)` | 关闭态直接返回 `false`；开启态设置 `srv*` 服务器并刷新模块列表 |
| `CrashContextMonitor::install` | `bool()` | Windows 挂 VEH；POSIX 挂信号处理器；重复调用幂等 |
| `CrashContextMonitor::uninstall` | `void()` | 撤销处理器，析构自动调用 |
| `CrashContextMonitor::last_report` | `const CrashReport&()` | 最近一次现场报告；未捕获时为空报告 |
| `CrashContextMonitor::capture_synthetic` | `void(const CrashReport&)` | 测试注入口，不经真实崩溃即可断言字段 |

最小示例：

```cpp
#include <debug/crash_context.hpp>

int main() {
    debug::CrashContextMonitor monitor;   // 默认不启用符号服务器
    monitor.install();
    // ... 业务代码；若发生 AV，报告自动写 stderr 并存入 last_report()
    monitor.uninstall();
    return 0;
}
```

## 4. 行为详解

| 行为 | Windows | POSIX |
|---|---|---|
| 触发面 | `AddVectoredExceptionHandler` 捕获 AV、栈溢出、页内错误、非法指令 | `sigaction` 捕获 SIGSEGV、SIGBUS、SIGFPE、SIGILL、SIGABRT |
| AV 分类 | 0=读、1=写、8=DEP，其余 other | 信号无 AV 参数，类别为 none |
| 故障页状态 | `VirtualQueryEx` 成功则填 State/Protect/Base/RegionSize | 返回 `false`，报告不含页字段 |
| 故障模块加 RVA | `GetModuleHandleExA` 按地址反查，模块名加模块内偏移 | `dladdr` 反查，模块名加 `dli_fbase` 偏移 |
| 栈证据 | `debug::stack_trace` 捕获并经 `debug::symbol` 解析行号 | 同左，行号由 dladdr 提供模块路径 |
| 兜底扫描 | 栈证据为空时从 Rsp 扫可执行页 | 返回空串 |
| 异常语义 | 返回 `EXCEPTION_CONTINUE_SEARCH`，不吞异常 | 恢复默认处置后重抛信号，不改变退出码 |
| 递归故障 | 原子闸门，二次进入直接交还系统 | 原子闸门，二次进入直接交还系统 |

监视器槽位为进程级单例指针；报告写入是非致命诊断，处理器内不分配新线程、不拉起外部进程。

## 5. 符号服务器可选机制

`CrashSymbolOptions` 的 `enable_symbol_server` 缺省为 `false`。开启时 `initialize_symbol_server` 组装 `srv*[缓存目录*]https://msdl.microsoft.com/download/symbols`，设置 `SYMOPT_LOAD_LINES`、`SYMOPT_UNDNAME`、`SYMOPT_DEFERRED_LOADS`、`SYMOPT_FAIL_CRITICAL_ERRORS`、`SYMOPT_NO_PROMPTS`，调用 `SymInitialize` 后 `SymRefreshModuleList`。

无网环境不调用该函数即零阻断：不解析网络符号、不弹窗、不等待超时。缓存目录留空时仅指定服务器，由 dbghelp 自行决定缓存位置。`CrashContextMonitor::install` 仅在选项显式开启时才初始化符号服务器。

## 6. POSIX 两处留白补全

1. 信号崩溃拦截：`sigaction` 以 `SA_SIGINFO` 注册五个致命信号，处理器从 `siginfo_t` 取故障地址、从 ucontext 取 Rip/Rsp/Rbp（x86-64 Linux），写出报告后恢复默认处置并重抛信号，保持原崩溃语义。
2. `__assert_fail` 拦截：glibc 平台上定义同名 C 符号，先把断言表达式、文件、行号、函数写进崩溃安全输出，再经 `dlsym(RTLD_NEXT)` 转发给真实实现，不改写断言失败语义。

运行环境说明：本仓开发构建为 Windows，POSIX 分支在本轮未做运行时验证，属已披露的限制；其字段构建与报告文本走跨平台共用实现，已在 Windows 侧单测中覆盖。`__assert_fail` 转发依赖 glibc 的 `RTLD_NEXT`，非 glibc 平台不编译该拦截器。

## 7. 13 份诊断日志结论沉淀

以下为 13 份诊断运行日志的结论摘要，只记录因果与验证事实，不搬运日志正文、反汇编、PDB、dll 或可执行文件等产物本体。原参考目录已在结论落盘后删除。

| 序号 | 日志 | 结论 |
|---|---|---|
| 1 | run1_fix.log | 外部调试器第一次取证：捕获 0xC0000005，故障地址为全 1，页查询失败，停在系统 DLL 内且栈只有两帧，无法定位库内成因，判定为启动期系统组件噪声。 |
| 2 | run2_fix.log | 同命令复跑得到同一系统 DLL 故障点与同类浅栈，确认第一次取证不可作为库内根因证据。 |
| 3 | run3_nodbg.log | 不挂调试器跑完整 bench，real 与 latency 两档 V1/V2 均完成并产出对拍与吞吐数据，说明常规基准流程本身不崩。 |
| 4 | run4_fix.log | 另一次外部取证：故障点落在被测 exe 内，调用栈多为外部或未知地址，符号不足，仍不能定位根因。 |
| 5 | run5_fix.log | 进程内取证首次给出关键线索：故障地址为 0x8，调用栈出现 C 运行库退出期的一次性函数表执行链，指向静态析构阶段而非推理阶段。 |
| 6 | probe_direct.log | 直连推理 60 次全部成功，随后在退出期触发 AV；栈显示 binding_state 哈希查找、dispatcher::shutdown、dispatcher 析构、compute_context 析构、C 运行库退出链，锁定根因。 |
| 7 | probe_bench.log | 完整 bench 场景复现同一退出期崩溃链，带行号栈把顶层帧定位到 C 运行库启动退出文件，与直连场景同源。 |
| 8 | probe_v1only.log | 只跑 V1 计时臂正常结束，显存缓冲池与上下文按序销毁，无 AV，排除 V1 路径。 |
| 9 | probe_warmup.log | 连续十次 V2 预热全部成功并正常收尾，排除预热阶段。 |
| 10 | probe_shutdown.log | 在退出前显式调用 `compute_context::shutdown()`，上下文先按序关闭，进程正常退出、无 AV，修复方案验证有效。 |
| 11 | probe_v2only.log | 只跑 V2 计时臂，real 与 latency 均完成并正常收尾，证明 V2 推理本身不崩。 |
| 12 | probe_directmt.log | 多线程直连并发预测四十次全部成功并正常收尾，排除并发预测阶段。 |
| 13 | probe_direct_min.log | 把直连场景压到单帧仍复现同一退出期 AV，证明崩溃与帧数无关，只由退出期析构顺序决定。 |

根因结论：退出期静态析构 `compute_context` 时访问了已先被销毁的 thread_local binding 表，继而在 `compute_shader_dispatcher::shutdown` 中对悬垂的哈希容器做查找，触发读违例。修复结论：在退出前显式调用 `compute_context::shutdown()` 控制析构顺序，验证有效。范围结论：V2 推理本体、预热、并发预测与 V1 路径均不崩，问题只在退出期静态析构顺序。

## 8. 测试与验证

`tests/debug/test_crash_context.cpp` 用 debug::test 框架注册 CTest，目标 `test_crash_context` 已加入 `test_debug` 聚合目标：

| 用例 | 断言要点 |
|---|---|
| `access_kind_names` | 五种类别名稳定映射 |
| `av_scene_fields` | 合成 AV 现场：异常码、读/写/DEP 类别、故障地址、Rip/Rsp/Rbp、模块非空、报告文本含关键字段 |
| `fault_page_query` | Windows 对 0x8 查询返回 MEM_FREE，POSIX 返回 false |
| `stack_scan_smoke` | 合法栈区扫描不崩溃，空指针返回空串 |
| `symbol_server_is_optional` | 缺省关闭且不触网，显式开启不阻断 |
| `monitor_lifecycle_and_capture` | 安装、卸载、合成现场注入、清空报告闭环 |

## 9. 易错点

- 故障地址为全 1 或极小值时 `VirtualQueryEx` 可能失败，报告只记录查询失败，不臆测页状态。
- 常规栈回溯为空并不等于无栈，启发式兜底只作候选地址提示，不能替代符号化栈。
- 符号服务器默认关闭是硬性口径，不要在无网 CI 里默认开启。
- 监视器不吞异常，返回 `EXCEPTION_CONTINUE_SEARCH` 或重抛信号是刻意设计，不要改成吞掉后继续运行。
- 诊断结论只保留因果与验证事实，产物本体不得回写进手册或仓库。
