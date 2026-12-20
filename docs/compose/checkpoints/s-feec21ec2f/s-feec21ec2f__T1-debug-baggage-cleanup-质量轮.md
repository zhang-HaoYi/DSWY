# T1-debug-baggage-cleanup-质量轮

生成时间：2026-12-17T09:20:34.929Z
> 会话：s-feec21ec2f

## 本轮目标
独立验收 T1 五条质量门：grep 包袱清零、README 死链与口径、tests/debug 层级与 test_debug 聚合、assert/stacktrace/symbol 新测试绿（Debug+Release 独立复跑）、STANDARDS §7 逐项与手册同轮同步；并补跑 Release 配置、tests/misc 迁移回归、C8 抽查构建与 C1 基线隔离核查。

## 变更文件
- （只读轮，未改任何代码/文档）
- tests/debug/CMakeLists.txt 等文件仅读取；未执行 git add/commit
- 在 build/tests/ 下做过临时编译验证尝试（/DNDEBUG ad-hoc 编译，因缺工程宏定义失败后放弃，未留有效产物、未改工程文件）

## 关键决策
（无）

## 验证方式与结果
独立复跑证据（全部本会话现跑，未复用实现轮日志）：1) build（VS18 生成器，build/ 已存在）`cmake --build build --target test_debug --config Debug` → exit 0，配置期输出「tests/debug: 聚合目标 test_debug 覆盖 4 个测试目标」，产出 build/tests/Debug/debug/{test_assert,test_debug_test_sample,test_stacktrace,test_symbol}.exe。2) `ctest --test-dir build -C Debug -R "test_debug_test_sample|^test_assert$|^test_stacktrace$|^test_symbol$|test_report_generator" --output-on-failure` → 100% tests passed, 0 failed out of 5（#361/#364/#365/#366/#367），EXIT=0。3) `cmake --build build --target test_debug --config Release` → exit 0（4 exe 落 build/tests/Release/debug/）；`ctest --test-dir build -C Release -R "test_debug_test_sample|^test_assert$|^test_stacktrace$|^test_symbol$"` → 4/4 Passed，EXIT=0；另直接运行 Release 版 test_debug_test_sample.exe → 7 tests ran, PASSED 7（death_suite.assertion_death OK）。4) C8 抽查：`cmake --build build --target test_rhi --config Debug` → exit 0，29/29 测试 exe 全部生成（build/tests/Debug/rhi/*.exe 计数=29，最新 16:50）；`cmake --build build --target examples --config Debug` → exit 0，日志无 error/LNK1181，build/bin/Debug 下 13 个示例目录全刷新（数据集标注/dataset_annotator.exe 17:12:29、model、灵枢、Robot Control、yolov8_demo 17:17:00 等）——CHANGELOG.md:273 记载的 examples LNK1181 既有挂账本轮未复现。5) tests/misc 迁移回归：Debug `ctest -R "^test_report_generator$|^test_simple$|^test_concept_api$"` → 3/3 Passed；Release 同命令（test_report_generator 以 T1 头于 16:58 重建、test_simple/test_concept_api 于本轮 Release 重建）→ 3/3 Passed；tests/misc 仅存 3 个注册测试，sample 已迁出。6) 质量门1 grep（git grep，include/debug + src/debug）：m_frames=0、s_handler/s_current_result/s_crash_buffer=0、_debug_ 小写=0（唯一命中 src/debug/test/CMakeLists.txt:18 目标名 mylib_debug_test，非宏）；test_runner.cpp 大驼峰自由函数=0（仅 src/debug/test/test_runner.cpp:159 GetExceptionCode、:218 SetUnhandledExceptionFilter 外部 API，按口径豁免）；全仓 code 面旧名（WildcardMatch/RunTestCase/GlobalExceptionFilter/CaptureExceptionMessage/RunTestWithSehRaw/m_frames 等）在 include/src/tests 内仅剩 2 处 tests/ai 注释引用（见问题清单）。7) 质量门2：include/debug/README.md:53 → `docs/开发手册/debug/`（grep docs/debug/ 在 include/debug 零命中）；:5 过宽表述改为「仅 DEBUG_ASSERT 宏与栈捕获为空实现，其余 API…照常工作」，与 docs/开发手册/debug/README.md:25（§4 对照表）及 :46（§2.1 出入说明）同口径。8) 质量门3：tests/debug/ 含 CMakeLists.txt + 4 个 test_*.cpp，经 mylib_add_simple_test 注册 CTest（ctest -N 列出 #364-#367），add_custom_target(test_debug) 覆盖 4 目标。9) 质量门5：手册旧标识符残留 grep（m_frames/s_handler/_debug_factory_/WildcardMatch/RunTestWithSehRaw 等 9 个旧函数名）在 docs/开发手册/debug 全部零命中；assert.md 4 处 s_handler→g_handler、stacktrace.md 4 处 m_frames→frames_、test_case.md/test_fixture.md 宏名各 5 处、test_runner.md 11 处函数名，均与代码 diff 逐条对得上（含 test_case.h:64-71 / test_fixture.h:25-32 宏原文一致）。10) C1：`git status --porcelain -- include/debug src/debug tests/misc tests/debug tests/CMakeLists.txt docs/开发手册/debug` = 17 M + 1 D + ?? tests/debug，全部在 T1 范围清单内；examples/ 与 examples/数据集标注 的 5 个 M 时间戳 16:41:51–16:42:30（晚于实现轮检查点 16:39）、内容为标注工具视频扩展名支持，判为用户并行基线非 T1 触碰；tests/CMakeLists.txt 无工作区 diff，`git show HEAD:tests/CMakeLists.txt` 含 `add_subdirectory(debug)   # debug 分支测试（tests/debug/，聚合目标 test_debug）`，确被用户提交 2b89a46e（16:27）卷入；本轮未 add/commit。11) 首次配置曾因用户在途文件 tests/dataset_annotator/test_dataset_annotator_rescan.cpp（16:43:32 落盘）生成中报「Cannot find source file」，重试即过，与 T1 无关；一次 Release 构建遇 LNK1104（mylib_debug.lib 被并发构建占用），并发进程结束后重试成功。

## 未完成项
- 手册新增表述与实测不符待裁定：docs/开发手册/debug/README.md:78「已知基线：test_debug_test_sample 在 Release（NDEBUG）下因死亡测试依赖 DEBUG_ASSERT 必失败」——本仓 Release 配置不定义 NDEBUG（build/CMakeCache.txt CMAKE_CXX_FLAGS_RELEASE 为空、tests Release PreprocessorDefinitions 无 NDEBUG），实测 Release 7/7 通过；该句仅在显式 /DNDEBUG 构建下成立，建议收尾轮改为条件式表述（同源的 CHANGELOG.md:273「Release 必失败」为既有已提交文案，未在本任务范围）
- 根 README.md:879、885-888 仍指向 docs/debug/ 死链（不在 T1 授权范围，建议收尾轮处理）
- T1 改名在范围外测试注释留下 2 处过期引用：tests/ai/neural_network/test_async_parallel.cpp:118（引用已改名的 WildcardMatch）、tests/ai/neural_network/test_yolov8_e2e.cpp:308（引用 GlobalExceptionFilter 及 run_all_tests:205 行号）
- test_ai 聚合目标本轮未构建：tests/ai 与 src/AI 存在用户在途改动（test_v3_train_*.cpp、train_session.* 等），失败归因会被污染；受影响面已由 test_debug(2 配置)+test_rhi(29 目标)+examples 全量覆盖
- NDEBUG 分支未运行验证：本仓 Release 不定义 NDEBUG，新测试的 #ifdef NDEBUG 分支（test_stacktrace.cpp:10-12 等）本轮仅做过一次 ad-hoc /DNDEBUG 编译尝试（因缺工程宏定义失败后放弃），未编译/未运行
- rhi 既有测试本轮只做构建未跑 ctest（C8 抽查口径为构建受影响面）

## 遗留风险
- 并行竞争持续存在：用户并行会话在本轮期间落盘 examples/数据集标注（16:41-16:42）、tests/dataset_annotator（16:43）并有并发 cmake/MSBuild（17:02-17:06），曾造成一次配置失败与一次 LNK1104；收尾暂存须按路径白名单，避免把用户基线卷入
- tests/CMakeLists.txt 的 add_subdirectory(debug) 行已随 2b89a46e 进入 HEAD，收尾无需也无法再暂存该行，C1 落地检查按「工作区 T1 路径白名单」执行即可
- 框架头宏改名（DEBUG_TEST 展开的 debug_test_factory_/g_test_reg_、断言宏内部 DEBUG_*_BINARY）本轮由 test_debug 4 目标 + test_rhi 29 目标 + examples 全量 + misc 3 目标编译验证，test_ai 未编译（见未完成项）
- Release（无 NDEBUG）与显式 NDEBUG 两态行为差异本仓长期存在，手册多处以 NDEBUG 为键的表述依赖读者自行换算

## 下一步建议
T1 质量轮判定=通过（5 条质量门全部达成，附 3 条非阻断问题：手册 Release 基线表述、根 README 死链、tests/ai 两处过期注释）。建议父会话：1) 决定是否把上述 3 条并入收尾轮（或 T1 修复轮）；2) CHANGELOG/CONTEXT 收尾条目由父会话统一写；3) 通过后进入 T2 debug-switch-aggregation。
