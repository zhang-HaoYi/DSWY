# T1-baseline-ctest-质量轮

生成时间：2026-11-17T12:29:42.611Z
> 会话：s-8238e68056

## 本轮目标
只读独立验收 T1 实现轮：四列表/7目标构建结果/partial-UI实证/C8 diff/C11定性五条质量门逐条核对，并独立重跑 ctest 与静态计数复核

## 变更文件
（无）

## 关键决策
（无）

## 验证方式与结果
① 独立重跑 ctest --test-dir build/tests/engine -C Release：100% tests passed, 0 failed out of 7（Total 26.14s），逐目标 Passed 与检查点四列表一致。② grep DEBUG_TEST( 统计 7 个 cpp：原始65处-2处注释=63=12/5/9/3/9/8/17，与锚点逐一相符。③ git status --porcelain=87 项，剔除 t9_v3_logs/ 恰为 86 项（=C8基线），18:00后新建条目仅 plan文件(19:28:27，基线内)与 t9_v3_logs(19:31:54)；唯一可疑 M 为 tests/ai/neural_network/CMakeLists.txt(19:29:27，v3/t9工作流)，均非 engine 相关；src/engine、include/engine、docs/开发手册/engine 无任何新改动，tests/engine 下仅 test_context_host.cpp 为基线内 M。④ partial-UI：build/partial_ui/CMakeCache.txt 实存 CMAKE_DISABLE_FIND_PACKAGE_SDL2_image/ttf=TRUE、MYLIB_BUILD_TESTS=ON、VS 18 2026；该变体目录有 test_ecs.vcxproj 而无 test_ui_canvas_bridge/test_engine_runtime（门禁行为吻合）；实现轮原始构建日志 spill session-217d30607cdc/e5b434ce235a-build.txt:565-622 实存 LNK2001（mylib_engine.lib(ui_canvas_bridge.obj)，SDL_*/TTF_*/IMG_*/ui::rhi_ui_context::*/ui::window_manager::*）与 fatal LNK1120:57，与 tests/engine/CMakeLists.txt:215-240（test_ecs 无条件创建+条件补链）、src/engine/CMakeLists.txt:23-54（SDL2在场即编入桥接源+宏）、src/ui_sdl2/CMakeLists.txt:14-18（image/ttf缺失即return）自洽；与手册 README §5.3(L418) partial-UI 口径一致。⑤ C11：LNK1104 外部并发占用已定性为环境性并记录，重跑后 7/7 零失败，无需升级。

## 未完成项
- 检查点 LNK2001 计数笔误：写 ×56，原始日志为 57 条（565-621 行，与 LNK1120:57 相等），建议下轮顺手更正，不影响结论
- 86→87 的 +1 归属仍需父会话用其基线清单逐条比对（本会话仅能证明：剔除 t9_v3_logs 恰为86，18:00后仅 plan 与 t9_v3_logs 两个新建条目，tests/ai/neural_network/CMakeLists.txt 19:29:27 修改为另一候选，均非 engine 相关）
- build/partial_ui 变体目录保留未清理（供 T3 复测）
- partial-UI 第三味型（DISABLE OpenGL/GLEW）与 Debug 构型未实测（实现轮已如实登记，非本轮质量门范围）

## 遗留风险
（无）

## 下一步建议
T1 通过，进入 T2（PMX 数据入库，按 2026-10-27 方案 P-T1…P-T6 三子轮）；父会话顺手更正 LNK2001 计数笔误并完成 +1 归属比对
