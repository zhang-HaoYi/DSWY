# T0a-T0a-T0b-quality-质量轮

生成时间：2026-11-02T12:09:43.396Z

## 本轮目标
只读复算 T0a（官方 onnx 直读回退入库 + 临时文件三隐患）与 T0b（资产缺失 SKIP_RETURN_CODE + MYLIB_REQUIRE_ASSETS 严格模式）实现轮的全部结论，独立产出通过/未通过。

## 变更文件
- （只读轮，未修改任何源码/CMake/git 状态）唯一文件系统操作为验证缺失语义而临时改名 res/ 三份资产，均在同一条 pwsh 命令的 try/finally 内恢复并复核 SHA256，两次均 RESTORE_OK，无 .qc_bak 残留
- git status --porcelain 复算前后逐行一致：6 个 rhi 头 + tests/rhi/CMakeLists.txt + 2026-10-27-t9-handoff-prompt.md 的 M，tests/rhi/test_gl_buffer_pool_overflow.cpp、docs/开发手册/rhi/、6 个 docs/compose/plans/*.md 的 ??；examples/dsh_probe_tool.txt 与 build/dsh_probe_tool.txt 均已不存在

## 关键决策
- 质量轮结论：通过（A 提交事实 / B 产物 / C 在位 / D 缺失 / E 严格 / F 代码审查 / G 一致性 七项全部与实现者数字一致，无一项偏差需修）
- 缺失语义用两层证据独立坐实：CTest ***Skipped（依赖 SKIP_RETURN_CODE 精确匹配）之外，另直接跑三个 exe 取得 DIRECT_EXIT=77，绕开 CTest 解释层
- 断言数不减的判据取「源码 DEBUG_EXPECT_ 出现次数与基线 5cf9bedb 逐文件 delta=0」（167/83/130 与 7/5/12 DEBUG_TEST），而非运行期输出行

## 验证方式与结果
A 提交事实：HEAD=aa37e587(T0b) ← 8ed44e81(T0a) ← 5cf9bedb，实测一致。8ed44e81 文件集合恰好 1 个（examples/yolov8_demo/run_yolov8.cpp，实测 +148/-4 与实现者一致）；aa37e587 恰好 5 个（CMakeLists.txt +9、asset_skip.h 86 行新增、三个测试 43/49/32 行改动，合计 +171/-48）。两笔提交对 include/rhi/**、tests/rhi/**、docs/开发手册/rhi/**、docs/compose/plans/** 四个禁区全部零命中。res 资产未入库：git ls-files 无任何 .onnx / yolov8n 条目，git log --all -- tests/ai/demo/yolov8/res examples/yolov8_demo/res 为空（.gitignore /res/ 忽略，engine res 例外与本次无关）。B 产物：四 exe 时间戳 19:59:34 / 20:00:07 / 20:00:37 / 20:01:34，字节数 3398144 / 2619904 / 2685952 / 2145280，与实现者逐项一致且均晚于 19:50。C 在位（ASCII CWD %TEMP%\qc_present 自建）：7/7、5/5、12/12 全 EXIT=0，无 [SKIP]/[REQUIRE-ASSETS]；DEBUG_EXPECT_ 源码计数实测 167/83/130 与实现者一致，且与基线 5cf9bedb 逐文件 delta=0（DEBUG_TEST 亦 7/5/12 delta=0 ⇒ 断言数不减）；精确锚定 ctest -R "^(...)$" 3/3 Passed，CTEST_EXIT=0（0.37/1.71/0.14 s，与实现者 0.34/1.74/0.12 为计时噪声）。D 缺失：三资产 try/finally 改名后同一条 ctest ⇒ #76/#77/#80 全 ***Skipped，100% tests passed 0 failed out of 3，CTEST_EXIT_MISSING=0；恢复后三份 SHA256 与改名前逐一相同，打印 RESTORE_OK。另做直接退出码复算（同样改名+finally）：三个 exe DIRECT_EXIT=77，绕开 CTest 解释层。E 严格：同一缺失 + MYLIB_REQUIRE_ASSETS=1 ⇒ 3/3 ***Failed，0% passed，CTEST_EXIT_STRICT=8（与实现者 8 一致），每条输出含 [REQUIRE-ASSETS] 资产缺失：<具体绝对路径>（76/77 报 yolov8n.onnx，80 报 office config），且失败前各自仍跑完 7/7、5/5、12/12 断言 ⇒ 「先判 run_all_tests 真失败、再判资产」的顺序在运行期被实证；环境变量已清除，资产恢复 RESTORE_OK 且 SHA256 一致。F 代码审查逐条命中：asset_skip.h 六处语义行号精确（77 :32 / 1 :34 / strict_mode :37-40 / fs_path_utf8 :45-48 / missing_assets :58-70 / missing_assets_exit_code :74-84），0/1/77 三支严格互斥（:75 empty→0，:76-80 strict→1，:81-83→77）；三个 main 均先 rc 后资产（1322-1328 / 715-721 / 588-596，实测行号与实现者完全一致）；test_yolov8_config office 用例 :445-470 仅 !exists 才 [SKIP]+return（:447-450），文件在而解析失败仍走 DEBUG_EXPECT_TRUE(parsed.ok()) 真失败（:452-453）；CMakeLists diff 仅 3 hunk/+9 行，SKIP_RETURN_CODE 恰在 :580/:607/:674，add_test :576/:605/:671，全文件无 WORKING_DIRECTORY（默认 CWD 未设已被 CTest 实测印证）；T0a 唯一化 pid :222-228 + atomic :231-234 + clock :261 + 拼接 :262-263 + 子目录 :265-266 + 落点 :272 全部在位；temp_directory_path(tmp_ec) :255-260 与 create_directories :266-270 均有 err+return false 出口，调用方 :589-592 判并 LOG_ERROR+return，不把无效路径交给 :593；析构 :278-297 含 remove(path_) :281、remove_all(dir_) :290、失败仅 LOG_WARN :283/:292；run_inference 内 fused_tmp :522 之后共 10 处 return（540/560/591/620/629/636/643/698/718/727，全文件 return 枚举无遗漏、:515 在声明前不计入），全部由析构覆盖；AsyncInferenceEngine :708 晚于 fused_tmp :522 ⇒ 反序析构引擎先死、临时文件后删；「有 _config.json」段 :536-549 与 8ed44e81^ 逐行 Compare-Object 结果 IDENTICAL；全文件无 NvOptimusEnablement，新增 include 仅 <atomic>/<chrono>/内部头 ultralytics_recognizer.h（无新第三方依赖）。G 一致性：asset_skip.h 在三处均正确 include（:45/:34/:11）；tests/ai/neural_network/*.cpp 中所有 "return 0" 已逐条核查，均为数值/CPUID/记录读取等无关语义，无残留「缺资产 return 0」。

## 未完成项
- 未复算 run_yolov8 demo 的「T3 识别 → fused 落盘 → engine->load」真实串联：该程序是菜单+相机+GUI 交互程序，按用户口径（只跑对应单测、不跑探针）无法自动驱动，本轮仅由静态审查（两条 return 路径的 RAII/析构顺序/失败出口）+ 库内单测间接覆盖确认
- 未重新构建（按本轮要求避免改变产物时间戳）：产物与源码一致性的证据是「时间戳晚于新源码提交前基线」这一间接推论，而非本轮从源码重编
- git ls-files 复核时 stderr 出现 fatal: unable to read tree (19fae63d1ae2249ca0da4b02d32316baccc5dda8)，为仓库历史中既有的悬垂/损坏对象，与 T0a/T0b 两笔提交无关（git show/ls-files 对相关提交操作均正常）；未深究该对象

## 遗留风险
- T0a 的 fused 落盘→load 串联仍无自动用例，只能靠库内单测间接覆盖；若 save_recognized_onnx 与 engine->load 的校验路径在真实运行时不一致，现有测试抓不到（沿用实现轮遗留风险，未因本轮而消除）
- 缺失/严格场景的证据依赖临时改名 res/ 资产；本轮已三次以同一条命令内 try/finally + SHA256 前后复核执行（两次场景 + 一次直接退出码），均 RESTORE_OK 且无 .qc_bak 残留，若后续重跑须沿用同一纪律
- CTest 的 Skipped 是进程级：test_yolov8_config 在 office config 缺失时另 11 条真实断言实际已跑并通过，却被整体记为 Skipped，属设计使然但会掩盖这部分覆盖情况
- 本轮未重编，产物与源码的一致性只由时间戳序关系支撑；若父会话之后又改动这三个源码文件，需重新构建再谈质量门

## 下一步建议
结论为通过：四项 A~G 全部复算一致，可视为 T0a/T0b 质量门放行，串行段可推进 T4a。父会话可把本轮观测（T0a 存在 4 行删除但均不在 :536-549 配置段；test_gpu_training_e2e.cpp:106 的 GPU 缺失 [SKIP]+assert(true) 属另一类同类不一致，按 G 口径只报不修）记入计划 §7 偏差台账。
