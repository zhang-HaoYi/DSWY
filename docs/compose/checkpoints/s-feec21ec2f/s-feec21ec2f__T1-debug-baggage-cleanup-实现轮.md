# T1-debug-baggage-cleanup-实现轮

生成时间：2026-12-17T08:39:37.893Z
> 会话：s-feec21ec2f

## 本轮目标
清除 debug 层机械违规历史包袱（m_frames/大驼峰自由函数/s_全局/_debug_小写宏/README死链与过宽表述），补 tests/debug 目录层级与 test_debug 聚合目标，补 assert/stacktrace/symbol 行为测试并注册 CTest，手册同轮同步；蛇形类名按 §1.4 不动。

## 变更文件
- include/debug/stacktrace.hpp + src/debug/stacktrace.cpp — 私有成员 m_frames 改蛇形尾下划线 frames_（6 处），符合 §1.1 成员变量规则
- src/debug/test/test_runner.cpp — 9 个大驼峰自由函数改蛇形：wildcard_match/full_name/format_crash_message/run_test_case/global_exception_filter/capture_exception_message/run_test_seh_body_raw/run_test_with_seh_raw/run_test_with_signal；thread_local 全局 s_crash_buffer → g_crash_buffer（GetExceptionCode/SetUnhandledExceptionFilter 为外部 API 不动）
- src/debug/assert.cpp — 全局 s_handler → g_handler（6 处）
- src/debug/test/test_macros.cpp — thread_local 命名空间级全局 s_current_result/s_stacktrace_enabled/s_death_state → g_current_result/g_stacktrace_enabled/g_death_state（replace_all 曾误伤 is_stacktrace_enabled 为 ig_stacktrace_enabled，已当场发现并修复）
- include/debug/test/test_assertions.h — 内部小写宏 _debug_test_record_expect/_debug_test_record_assert/_debug_expect_binary/_debug_assert_binary → 全大写 DEBUG_TEST_RECORD_EXPECT/DEBUG_TEST_RECORD_ASSERT/DEBUG_EXPECT_BINARY/DEBUG_ASSERT_BINARY；宏内局部变量 _debug_a/_debug_b/_debug_res/_debug_lambda → debug_a/debug_b/debug_res/debug_lambda（保证 grep _debug_ 零命中）
- include/debug/test/test_case.h + test_fixture.h — 宏生成标识符 _debug_factory_ → debug_test_factory_、静态注册变量 _debug_reg_ → g_test_reg_（命名空间级静态 bool 按 g_ 口径）
- include/debug/README.md — 修复 docs/debug/ 死链 → docs/开发手册/debug/；「Release 下内部逻辑自动为空」过宽表述改为「仅 DEBUG_ASSERT 与栈捕获为空实现，其余 API 照常工作」（与手册 §4 对照表同口径）
- tests/debug/（新建）— 目录层级镜像 include/src/debug；迁移 tests/misc/test_debug_test_sample.cpp → tests/debug/；新增 test_assert/test_stacktrace/test_symbol 行为测试（debug::test 框架 + main(init/run_all_tests) + mylib_add_simple_test 注册 CTest，两态分支设计保证 Debug/Release 均绿）；add_custom_target(test_debug) 聚合 4 目标
- tests/misc/CMakeLists.txt — 移除已迁移 sample 的目标与 add_test 块（迁移的必要配套，范围清单未列此文件，属完成迁移不可省的增量；仅删该块，未触碰其它内容）
- tests/CMakeLists.txt — 仅增量追加一行 add_subdirectory(debug)（该行已被并行会话提交 2b89a46e 卷入 HEAD，本人未 add/commit）
- docs/开发手册/debug/** 同轮同步 — stacktrace.md m_frames→frames_（4处）、assert.md s_handler→g_handler（4处）、test_case.md/test_fixture.md 宏引用改名（各5处）、test_runner.md 9个函数名全量改名（11处）、README.md §2.1 出入说明改「已对齐」+ 待确认清单第4条 + 新增 §2.4 测试目标清单表、debug.md:82 警示改「已修正」

## 关键决策
（无）

## 验证方式与结果
1) 构建：build 工具执行 cmake --build build --target test_debug --config Debug → 配置期输出「tests/debug: 聚合目标 test_debug 覆盖 4 个测试目标」，编译链接全过，产出 build/tests/Debug/debug/{test_assert,test_debug_test_sample,test_stacktrace,test_symbol}.exe（仅 C4530 未开 /EHsc 既有类型告警，非本轮引入）。2) 消费者回归构建：cmake --build build --target test_report_generator --config Debug → exit 0。3) CTest：ctest --test-dir build -C Debug -R \"test_report_generator|test_debug_test_sample|^test_assert$|^test_stacktrace$|^test_symbol$\" → 100% tests passed, 0 tests failed out of 5（#360/#363/#364/#365/#366），EXIT=0。4) T1 质量门 grep：include/debug 与 src/debug 对 m_frames/s_handler/s_current_result/s_crash_buffer/_debug_小写 全零命中（src 仅存 CMake 目标名 mylib_debug_test，非宏）；test_runner.cpp 旧大驼峰函数名计数=0。5) 注释禁令 grep：src/debug 与 include/debug 的 .h/.cpp 中 `/** 仅命中 char** argv 代码内容（§3.2 明确代码不受限），注释零命中。6) git status 确认：本人改动仅限范围清单路径 + tests/misc/CMakeLists.txt（迁移配套），未 git add/commit，未触碰 examples/数据集标注、src/AI、tests/ai、include/parser 等基线文件。

## 未完成项
- Release 配置未构建/未跑 CTest（本轮仅 -C Debug；新测试已按 NDEBUG 两态分支设计，建议质量轮补 Release 复跑验证）
- 根 README.md:879-888 仍有 docs/debug/ 旧手册死链（README.md 不在 T1 授权范围，未改）
- examples 聚合目标未构建（CHANGELOG 记载 --target examples 存在既有 LNK1181 挂账失败面；T1 改动为 debug 内部改名，未新增 examples 依赖）
- test_rhi/test_ai 聚合目标未构建（方案 C8 全文列三聚合+examples；父任务派发的 T1 命令形如 --target test_debug，本轮按派发口径执行，建议最终质量轮统一覆盖）
- CHANGELOG/CONTEXT 收尾条目未写（不在 T1 涉及范围，留父会话收尾）

## 遗留风险
- 并行竞争：本轮期间 HEAD 从 17083837 被用户并行提交推进到 2b89a46e，tests/CMakeLists.txt 的增量行被卷入该提交；其余 T1 改动仍为未暂存工作区改动，收尾暂存时按路径白名单操作即可
- test_symbol 正向路径依赖 kernel32 导出符号可解析（本机实测通过：BaseThreadInitThunk 等系统符号可解析、本仓测试 exe 无 PDB 自身地址不可解析——Debug 构建未产 PDB 属环境事实，测试已改为自洽口径+导出符号正向钉住）；POSIX 分支（dladdr 口径）本机未实跑
- 框架头内部标识符改名（DEBUG_TEST 展开的 debug_test_factory_/g_test_reg_、断言宏内部 DEBUG_*_BINARY）对 250+ 既有测试文件为透明变更，本轮只由 5 个测试 exe 编译验证，未全量编译既有测试
- tests/debug 四个新目标经目录级 link_libraries(mylib_rhi_vulkan) 兜底段连带（tests/CMakeLists.txt 既有机制），与其它子目录同口径，非本轮引入

## 下一步建议
建议质量轮：1) 独立复跑 build+ctest（Debug 全 5 项）并补 Release 两态验证；2) 按 T1 质量门五条逐项 grep 复核；3) 决定是否把根 README.md:879-888 死链与 examples/test_rhi/test_ai 聚合构建纳入收尾轮；4) 通过后进入 T2 debug-switch-aggregation。
