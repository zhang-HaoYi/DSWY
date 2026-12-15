# T0b-T0b-asset-skip-build-实现轮

生成时间：2026-11-02T12:03:53.519Z

## 本轮目标
编译并实测 T0b 的资产缺失统一语义：asset_skip.h（77 跳过 / 1 严格失败）+ 三个测试 main 出口顺序（真失败优先）+ CMake SKIP_RETURN_CODE 77；在位场景（资产齐全）三个测试全绿且断言数不低于基线。

## 变更文件
- 本轮子代理未改动任何源码：三个测试与 CMakeLists 的既有改动编译零 error、零新增 warning
- 被复核的既有改动（git diff 实测）：tests/ai/neural_network/CMakeLists.txt 仅 3 个 hunk/+9 行（三处 set_tests_properties SKIP_RETURN_CODE 77 + 注释），其余 100+ 目标零改动

## 关键决策
- 断言数基线口径确认：DEBUG_EXPECT=167/83/130 不是运行期打印（Release 输出里 0 命中），而是源码中 DEBUG_EXPECT_ 宏出现次数；实测 Select-String 计数 test_onnx_standard_export.cpp=167、test_ultralytics_recognizer.cpp=83、test_yolov8_config.cpp=130，与基线逐项相等 ⇒ 未减
- 在位场景实测在 ASCII 临时目录 %TEMP%\t0b_present 下进行（test_onnx_standard_export 会往 CWD 写 tmp_onnx_std_*.onnx）
- ctest 先试 build 工具（被拒：not a build-class command），按预案改 pwsh 跑同一条命令

## 验证方式与结果
一、构建（build 工具）：三 target 编译零 error；产物 build\tests\Release\neural_network\ test_onnx_standard_export.exe 2619904 B @ 2026-11-02 20:00:07、test_ultralytics_recognizer.exe 2685952 B @ 20:00:37、test_yolov8_config.exe 2145280 B @ 20:01:34。warning 仅既有 C4244（onnx_proto.h to_floats 模板）与 MSIL/LTCG 提示。

二、asset_skip.h（read 证据）：k_skip_return_code=77 :32、k_strict_fail_return_code=1 :34、strict_mode() :37-40（MYLIB_REQUIRE_ASSETS 非空即严格）、fs_path_utf8() :45-48（u8string 宽字符路径，绕 MSVC ANSI 代码页）、missing_assets() :58-70、missing_assets_exit_code() :74-84（空⇒0、严格⇒打印 [REQUIRE-ASSETS] 返 1、否则打印 [SKIP] 返 77）。语义注释 :20-21 明确「跳过码只在没有任何真实断言失败时生效」。

三、三个 main 出口顺序（read 证据，真失败永不被 77 掩盖）：
- test_onnx_standard_export.cpp:1320-1328：:1322 rc=run_all_tests()；:1323 `if (rc != 0) return rc;`；:1326-1327 才返回 missing_assets_exit_code(missing_assets(...,false))。
- test_ultralytics_recognizer.cpp:713-721：:715 rc；:716 rc!=0 先返回；:719-720 才走资产码。
- test_yolov8_config.cpp:578-596：:588 rc；:589 rc!=0 先返回；:593 needed={office_config_path_ref()}；:594-595 才走资产码。

四、office 用例 skip 条件（test_yolov8_config.cpp:445-470）：:447 `if (!test_assets::exists(office))` —— 仅「config 文件不存在」时 :448 打印 [SKIP]、:450 return（不执行断言）；文件存在则 :452 parse_network，:453 DEBUG_EXPECT_TRUE(parsed.ok()) + :454 `if (!parsed.ok()) return;` ⇒ 「文件在但解析失败」走真失败（断言已记失败，rc!=0，main :589 返回非 0，不会被 77 掩盖）。

五、CMake（tests/ai/neural_network/CMakeLists.txt）：add_test 三处 :576 / :605 / :671；set_tests_properties(... SKIP_RETURN_CODE 77) 三处 :580 / :607 / :674。三处 add_test **均未设 WORKING_DIRECTORY**（git diff 该文件只有 3 个 hunk 共 +9 行，全部是上述 set_tests_properties 及注释，未改 add_test 行）⇒ CTest 用默认工作目录（add_test 所属 CMakeLists 的构建目录 build/tests/ai/neural_network），而资产路径由 SOURCE_DIR 编译定义（:575/:604/:670）拼绝对路径，故与 CWD 无关。

六、在位场景实测（资产齐全，ASCII CWD %TEMP%\\t0b_present，逐个独立执行）：
- test_onnx_standard_export [==========] 7 tests ran / [ PASSED ] 7 / EXIT=0；基线 7/7、DEBUG_EXPECT=167 ⇒ 源码 DEBUG_EXPECT_ 计数实测 167（相等）。
- test_ultralytics_recognizer [==========] 5 tests ran / [ PASSED ] 5 / EXIT=0；基线 5/5、83 ⇒ 实测 83。
- test_yolov8_config [==========] 12 tests ran / [ PASSED ] 12 / EXIT=0；基线 12/12、130 ⇒ 实测 130；12 个用例名逐条出现，无 [SKIP]/[REQUIRE-ASSETS] 行 ⇒ office 用例真跑了断言（config 存在）。
- 三资产存在性实测 True：tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx、examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old.onnx、.../yolov8n-office-old_config.json。
- 运行后 build/ 下 glob build/**/tmp_onnx_std_*.onnx 无残留（测试自清理）。

七、ctest 试跑（只一次）：
- build 工具被拒，原文：「Error: build: not a build-class command — this tool only runs compilers, build systems, and build scripts; use the pwsh tool for general commands. Command: ctest --test-dir build -C Release -R \"^(test_onnx_standard_export|test_ultralytics_recognizer|test_yolov8_config)$\" --output-on-failure」。
- 改用 pwsh 跑同一条：成功（未出现 Permission denied）——#76 test_onnx_standard_export Passed 0.34s、#77 test_ultralytics_recognizer Passed 1.74s、#80 test_yolov8_config Passed 0.12s；100% tests passed, 0 failed out of 3；总 2.23s；CTEST_EXIT=0。副作用：写 build/Testing/Temporary/LastTest.log（属本源/构建目录常规写入）。

## 未完成项
- 缺失场景 ctest（期望 Skipped）：需临时改名 tests/ai/demo/.../yolov8n.onnx、examples/.../yolov8n-office-old.onnx/_config.json，子代理 Low IL 无法写工作区 ⇒ 父会话执行
- 严格场景 ctest（期望 Failed）：同上改名 + 置 MYLIB_REQUIRE_ASSETS=1 ⇒ 父会话执行
- 两笔 git 提交（T0a demo / T0b 测试+CMake）⇒ 父会话执行
- 删除 examples/dsh_probe_tool.txt ⇒ 父会话执行（本轮只读，未碰）

## 遗留风险
- main 的「真失败优先」顺序已按 file:line 核实，但缺失/严格两场景未实跑；父会话改名跑时注意：三测试的资产路径均由 SOURCE_DIR 编译定义拼接，改名即生效，无需重新编译
- ctest 通过 pwsh 能写 build/Testing（与提示词预期的 Permission denied 不符），说明 build/ 写入在该子进程竞态下可用；若父会话在受限环境重跑失败，按原预期记 Permission denied
- DEBUG_EXPECT 基线是源码宏计数而非运行期计数，父会话核对时勿按运行期输出 grep

## 下一步建议
父会话：① 改名资产跑缺失场景（exe 应回 77 / CTest Skipped）与 MYLIB_REQUIRE_ASSETS=1 严格场景（应回 1 / CTest Failed，输出 [REQUIRE-ASSETS]），跑完恢复原名；② 两笔 git 提交；③ 删 examples/dsh_probe_tool.txt。质量轮可复核：asset_skip.h 六个符号 file:line、三个 main 出口顺序、office skip 条件、CMake 三行、在位场景 3/3 原始数字均在本文。
