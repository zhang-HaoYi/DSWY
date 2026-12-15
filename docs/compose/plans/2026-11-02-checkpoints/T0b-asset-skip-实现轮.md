# T0b-asset-skip-实现轮

生成时间：2026-11-02T10:29:07.943Z

## 本轮目标
统一三个测试在真实模型资产缺失时的语义：缺资产返回统一跳过码 77 并在 CMake 设 SKIP_RETURN_CODE（CTest 记 Skipped 而非 Passed），另加 MYLIB_REQUIRE_ASSETS 严格模式（缺资产 → Failed 且原因明确）。

## 变更文件
- tests/ai/neural_network/asset_skip.h（新增）— 三测试共享的跳过语义头：`k_skip_return_code = 77`、`k_strict_fail_return_code = 1`、`strict_mode()`（MYLIB_REQUIRE_ASSETS 任意非空）、`fs_path_utf8()`/`exists()`（宽字符路径，规避中文路径 ANSI 陷阱）、`missing_assets(paths, verbose)`（逐条打印 [SKIP] 并返回缺失清单）、`missing_assets_exit_code(missing)`（齐全→0；严格→打印 [REQUIRE-ASSETS] 并返回 1；否则打印 [SKIP] 汇总并返回 77）。
- tests/ai/neural_network/test_onnx_standard_export.cpp — 顶部注释改为新语义；新增 `real_model_paths()`；`require_real_models()` 改为 `test_assets::missing_assets(...).empty()`（用例内仍早退、不跑断言）；`main` 改为 `run_all_tests()` 返回值优先，随后按资产缺失返回 77/1。DEBUG_EXPECT/DEBUG_TEST 计数保持 167/7。
- tests/ai/neural_network/test_ultralytics_recognizer.cpp — 同上（顶部注释、`real_model_paths()`、`require_real_models()`、`main` 出口）；保留 `pick_office_dir()` 与宽字符 `fs_path_utf8`（仍被 read_text_file/pick_office_dir 使用）。计数保持 83/5。
- tests/ai/neural_network/test_yolov8_config.cpp — 新增 `office_config_path_ref()`；`loss_office_config_defaults_to_v1` 在 config 文件不存在时打印 [SKIP] 后 return（不掩盖「文件在但解析失败」的真失败）；`main` 在全部用例通过后按 office config 是否缺失返回 77/1。新增 <iostream>。计数保持 130/12。
- tests/ai/neural_network/CMakeLists.txt — 该目录是逐个 `add_test(NAME ...)`，没有公共注册宏（`mylib_add_executable` 只建可执行体），故只给三个目标各加一行 `set_tests_properties(<name> PROPERTIES SKIP_RETURN_CODE 77)`（test_yolov8_config 的那行在 `if(nlohmann_json_FOUND)` 块内），未触碰其余 100+ 目标。

## 关键决策
- 统一跳过码取 77（CMake 3.9+ SKIP_RETURN_CODE 惯例），严格失败码取 1（非 0 非 77）。
- 共享小头文件 tests/ai/neural_network/asset_skip.h（inline 常量 + inline 函数），三处 include，避免复制粘贴漂移。
- main 出口顺序：先看 run_all_tests() 是否为 0，再判资产 → 真断言失败优先，绝不被跳过码掩盖。
- test_yolov8_config 只在 config 文件「不存在」时跳过；存在但解析失败仍断言失败，不掩盖真实缺陷。
- CMake 不改公共注册方式：本目录就是逐个 add_test，最小改动=给三个目标各加 set_tests_properties(... SKIP_RETURN_CODE 77)。
- tests/rhi/** 未触碰（禁区）；若 rhi 测试需要同类 skip，仅报告不修改。

## 验证方式与结果
【未完成：构建与 ctest 均被环境权限阻断，本轮没有编译/ctest 证据；下面记录已测到的基线与被拒命令原文】
改动前基线（用改动前的既有 exe，在 ASCII CWD `$env:TEMP\t0b_baseline` 运行，Release）：
- test_onnx_standard_export：`[==========] 7 tests ran` / `[ PASSED ] 7` / EXIT=0；DEBUG_EXPECT=167、DEBUG_TEST=7
- test_ultralytics_recognizer：`[==========] 5 tests ran` / `[ PASSED ] 5` / EXIT=0；DEBUG_EXPECT=83、DEBUG_TEST=5
- test_yolov8_config：`[==========] 12 tests ran` / `[ PASSED ] 12` / EXIT=0；DEBUG_EXPECT=130、DEBUG_TEST=12
（同一批 exe 若以 `build/tests/Release/neural_network` 为 CWD 运行，test_onnx_standard_export 有 2 个用例因 `无法写入 ONNX 文件: tmp_onnx_std_*.onnx` 而 FAILED —— 中文路径 + 会话低完整性导致的环境性现象，本轮之前即存在，与本次改动无关。）
被拒命令与错误原文：
1) `cmake --build build --config Release --target run_yolov8 test_onnx_standard_export test_ultralytics_recognizer test_yolov8_config`（无 sandbox_permissions）→ `[BUILD-EXEC-GUARD] BLOCKED for pre-approval ...`（拒绝执行）
2) 同命令 + `sandbox_permissions:"workspace-write"` → `CMake Error: Cannot open file for write: E:/文档/work_space/C++/My_lib/build/CMakeCache.txt.tmpd5bbf` / `: System Error: Permission denied` / `CMake Configure step failed. Build files cannot be regenerated correctly.`
3) 同命令 + `sandbox_permissions:"danger-full-access"` → `Error: the user rejected escalating this command to "danger-full-access"; it stays denied`
4) `ctest --test-dir build -C Release -R "^(test_onnx_standard_export|test_ultralytics_recognizer|test_yolov8_config)$" --output-on-failure` → `CMake Error: Cannot open file for write: .../build/Testing/Temporary/LastTest.log.tmp47b79` / `System Error: Permission denied` / `Cannot create log file: LastTest.log`（CTEST_EXIT=8）
5) `git add tests/... && git commit` → `fatal: Unable to create '.../.git/index.lock': Permission denied` ⇒ **本轮没有产生 T0b commit**。
根因：子代理 pwsh 恒为 Low Mandatory Level（启动时权限固化，无法从会话内扩大；danger-full-access 一律被自动拒绝），build/、.git/、tests/、examples/ 均不可写；仅仓库根与 $env:TEMP 可写。
实现层面已人工核对：跳过码只在 `run_all_tests()==0` 时才生效（真失败不被掩盖）；严格模式退出码 1 非 0 非 77；三个测试共用同一头文件，语义一致；CMake 只给三个目标加属性。
待补验证（交父会话/全权限子代理）：
a) 资产在位：Release 构建三目标 + 上述 ctest 精确锚定 → 期望 3/3 Passed，用例数 7/5/12，DEBUG_EXPECT 计数不降（167/83/130）。
b) 资产缺失：临时把 `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` 与 `examples/yolov8_demo/res/models/yolov8n-office-old/` 下两件套改名 → 跑 ctest → 期望 3 个 **Skipped**（输出可见 [SKIP] 行）→ 立刻改恢复名，记录前后 `git status --porcelain` 与文件存在性；禁止真删/提交资产。
c) `MYLIB_REQUIRE_ASSETS=1` + 同一缺失 → 期望 3 个 **Failed**，输出含 `[REQUIRE-ASSETS] 资产缺失：<路径>，MYLIB_REQUIRE_ASSETS 已置位，按失败处理`。
d) test_yolov8_config 资产在位时须 12/12 全绿；其同类缺失此前 FAILED 的根因确为资产缺失（`ConfigParser::parse_network(office)` 打开不存在文件失败），非真实缺陷，故按统一语义改为跳过；「文件在但解析失败」仍走 DEBUG_EXPECT 真失败。

## 未完成项
- Release 构建三个测试目标（被 BUILD-EXEC-GUARD / 低完整性沙箱阻断）
- ctest 三目标在位/缺失/严格模式三种实测（ctest 需写 build/Testing/Temporary，被 Permission denied 阻断）
- T0b 独立 commit（.git/index.lock 被 Permission denied 阻断）
- 缺失场景的资产改名/恢复实测（依赖 git 与文件可写，当前均被拒）

## 遗留风险
- 代码未编译：三处测试改动 + 新头文件只有人工核对，存在编译错误可能（如 include 顺序、u8string 转换在 MSVC 上的拼写）。
- ctest 在 build/tests/Release/neural_network（中文路径）作为 CWD 时，test_onnx_standard_export 的 2 个用例会因写临时文件失败而红——这会掩盖 Skipped/Passed 的判读，需在报告里与资产语义区分。
- 资产缺失验证若用改名法，必须在同一命令内恢复，否则会把 res/ 资产留在错误状态（且 res/ 不入库但被用户独占）。

## 下一步建议
父会话/全权限子代理：先构建三个目标，按 a→b→c→d 顺序验证（每次 ctest 都用精确 `-R "^(...)$"` 锚定），把三次 ctest 状态与被拒原文补进本检查点；随后只暂存 tests/ai/neural_network/{CMakeLists.txt,asset_skip.h,test_onnx_standard_export.cpp,test_ultralytics_recognizer.cpp,test_yolov8_config.cpp} 提交 test(infra)。
