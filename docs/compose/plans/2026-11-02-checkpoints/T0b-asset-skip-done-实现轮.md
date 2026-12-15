# T0b-asset-skip-done-实现轮

生成时间：2026-11-02T12:05:42.448Z

## 本轮目标
统一三个测试在真实模型资产缺失时的语义：缺资产返回统一跳过码 77 并在 CMake 设 SKIP_RETURN_CODE（CTest 记 Skipped 而非 Passed），另加 MYLIB_REQUIRE_ASSETS 严格模式（缺资产 → Failed 且原因明确）。

## 变更文件
- tests/ai/neural_network/asset_skip.h（新增，86 行）— 共享跳过语义：k_skip_return_code=77(:32)、k_strict_fail_return_code=1(:34)、strict_mode() 读 MYLIB_REQUIRE_ASSETS(:37-40)、fs_path_utf8 宽字符(:45-48)、missing_assets()(:58-70)、missing_assets_exit_code()(:74-84)；「跳过码只在无真实断言失败时生效」写在 :20-21。
- tests/ai/neural_network/test_onnx_standard_export.cpp — main 出口 :1320-1328：:1322 rc、:1323 rc!=0 先返回、:1326-1327 才走资产码。
- tests/ai/neural_network/test_ultralytics_recognizer.cpp — main 出口 :713-721：:715 rc、:716 rc!=0 先返回、:719-720 才走资产码。
- tests/ai/neural_network/test_yolov8_config.cpp — main 出口 :578-596：:588 rc、:589 rc!=0 先返回、:593 needed={office_config_path_ref()}、:594-595 才走资产码；office 用例 :445-470：:447 仅当 config 文件不存在才 [SKIP](:448) 并 return(:450)，文件在则 :452 parse、:453 DEBUG_EXPECT_TRUE(parsed.ok()) ⇒ 文件在但解析失败仍为真失败。
- tests/ai/neural_network/CMakeLists.txt — 三处 set_tests_properties(... SKIP_RETURN_CODE 77)：:580 test_onnx_standard_export、:607 test_ultralytics_recognizer、:674 test_yolov8_config（在 if(nlohmann_json_FOUND) 内）；add_test 位于 :576/:605/:671，三处均未设 WORKING_DIRECTORY；其余 100+ 目标零改动（diff 仅 3 hunk/+9 行）。
- 提交 aa37e587（5 文件 +171/-48）；父会话删除 examples/dsh_probe_tool.txt 与 build/dsh_probe_tool.txt。

## 关键决策
- 跳过码取 77（CMake 3.9+ SKIP_RETURN_CODE 惯例），严格失败码取 1（非 0 非 77）。
- 共享小头文件 tests/ai/neural_network/asset_skip.h（inline 常量 + inline 函数）供三处 include，避免复制粘贴漂移。
- main 出口顺序：先看 run_all_tests() 返回值，再判资产 ⇒ 真断言失败优先，绝不被 77 掩盖。
- CMake 不改公共注册方式：本目录是逐个 add_test，最小改动 = 给三个目标各加一行 set_tests_properties。
- 资产路径由 SOURCE_DIR 编译定义拼绝对路径，与 CWD 无关（故可在任意可写 CWD 跑）。

## 验证方式与结果
"在位场景（资产齐全，ASCII CWD %TEMP%\\t0b_present，逐个独立跑）：test_onnx_standard_export 7 tests ran / 7 PASSED / DEBUG_EXPECT 167 / DEBUG_TEST 7 / EXIT=0；test_ultralytics_recognizer 5/5 / 83 / 5 / EXIT=0；test_yolov8_config 12/12 / 130 / 12 / EXIT=0 —— 三项与改动前基线（7/167、5/83、12/130）逐项持平，无 [SKIP]/[REQUIRE-ASSETS] 行。口径校正：167/83/130 是源码中 DEBUG_EXPECT_ 宏出现次数（运行期无该行输出），实测计数与基线相等。", "在位场景 ctest（pwsh，精确锚定）：3/3 Passed（#76 0.34s / #77 1.74s / #80 0.12s，总 2.23s，CTEST_EXIT=0）。注：build 工具拒跑 ctest（not a build-class command），pwsh 在 Low 完整性级别下可正常跑（仅写 build/Testing/Temporary/LastTest.log）。", "缺失场景（父会话执行，临时改名三资产 → ctest → 立刻改回）：#76/#77/#80 全部 ***Skipped，100% tests passed, 0 tests failed out of 3，CTEST_EXIT_MISSING=0 ⇒ 不再是 Passed。", "严格场景（父会话执行，同一缺失 + MYLIB_REQUIRE_ASSETS=1）：#76/#77/#80 全部 ***Failed，0% tests passed, 3 tests failed out of 3，CTEST_EXIT_STRICT=8；各自输出 [REQUIRE-ASSETS] 资产缺失：<具体路径>，MYLIB_REQUIRE_ASSETS 已置位，按失败处理。", "资产完整性：改名前 Get-FileHash SHA256 记录三条（yolov8n.onnx 12823984 B / 466562281C93C99B993AAA81F693261EF5A78975C39B1A60F0A5FE351247D33D；yolov8n-office-old.onnx 12677104 B / 96BCB4D4030D2976C27C27F168350D0382B4A37ACD1DE0671A3A0835353A48C6；yolov8n-office-old_config.json 9874 B / 89987E7040D42CE6A806E190CCC815E5EC5D9F2AC2DDC99812893F8B7DC1CF67），两场景各恢复一次并复算哈希，两次均 RESTORE_OK 与改名前一致；未删除、未提交任何 res/ 资产。", "构建：三目标 0 error（见同轮 T0a 检查点）。"]

## 未完成项
（无）

## 遗留风险
- 以 build/tests/ai/neural_network（路径含中文「文档」）为 CTest 默认工作目录时，test_onnx_standard_export 有约 2 个用例因写临时 ONNX 文件失败而红——本期之前即存在的环境性现象（该目录作为 CWD 不可写/编码问题），ASCII CWD 下全绿；最终质量轮比对红名单时必须先扣掉这一类。
- 缺失/严格场景的证据依赖临时改名，若脚本中断会留下资产被改名的中间态；本轮已用 try/finally + 哈希复核规避，后续重跑须沿用同一纪律。
- CTest 的 Skipped 只保证「不缺资产时真跑」，不保证被跳过用例的断言有覆盖；新增用例仍需补在资产缺失之外的分支。

## 下一步建议
派只读质量轮独立复算：提交 aa37e587 的文件集合、三处 SKIP_RETURN_CODE 行号、三个 main 出口顺序、在位/缺失/严格三场景的实测状态与数字（含资产哈希恢复证据）。
