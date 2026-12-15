# T1-baseline-ctest-实现轮

生成时间：2026-11-17T12:20:47.815Z
> 会话：s-8238e68056

## 本轮目标
摸底基线：在既有 build/（VS 18 2026、Release、MYLIB_BUILD_TESTS=ON）构建 tests/engine 全部 7 目标并跑 ctest，产出四列表；实证 partial-UI 构型 test_ecs 链接失败；核对 C8 基线 diff（只核对不重采）。本任务零源码改动。

## 变更文件
- 无任何源码/CMake/手册改动（本任务为只读+构建+测试；T1 全程未调用任何写源码操作）
- 检查点文件本身（本条）
- 构建产物（均落在 gitignored build/ 内）：build/tests/Release/engine/ 下 7 个 test exe 重链、build/_t1_ctest_engine.log（ctest 日志）
- 变体实证目录 build/partial_ui/（gitignored，供 T3 复测复用；非基线构型，勿与基线 build/ 混淆）

## 关键决策
（无）

## 验证方式与结果
四列表（DEBUG_TEST 静态计数=锚点核对｜构建｜ctest -C Release）：test_coordinate 12✓|成功|Passed 0.62s；test_context_spike 5✓|成功|Passed 19.23s；test_context_host 9✓|成功|Passed 57.35s；test_ui_canvas_bridge 3✓|成功|Passed 37.13s；test_engine_runtime 9✓|成功|Passed 0.96s；test_ecs 8✓|成功|Passed 1.01s；test_model_dispatcher 17✓|成功|Passed 0.75s。ctest 汇总：100% tests passed, 0 tests failed out of 7（Total 117.18s）。无目标跳过（基线构型门禁全满足）。构建命令：cmake --build "E:\文档\work_space\C++\My_lib\build" --config Release --target test_coordinate test_context_spike test_context_host test_ui_canvas_bridge test_engine_runtime test_ecs test_model_dispatcher（exit 0）。ctest 命令：ctest --test-dir build/tests/engine -C Release --output-on-failure（exit 0）。partial-UI 实证：cmake -S . -B build/partial_ui -G "Visual Studio 18 2026" -A x64 -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_MANIFEST_MODE=OFF -DCMAKE_BUILD_TYPE=Release -DMYLIB_BUILD_TESTS=ON -DMYLIB_BUILD_EXAMPLES=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_image=TRUE -DCMAKE_DISABLE_FIND_PACKAGE_SDL2_ttf=TRUE（SDL2 在场→MYLIB_ENGINE_HAS_UI_BRIDGE=1，mylib_ui_sdl2 因 image/ttf 缺失被 src/ui_sdl2/CMakeLists.txt:14 return 跳过）→ cmake --build build/partial_ui --config Release --target test_ecs → 链接失败复现：mylib_engine.lib(ui_canvas_bridge.obj) error LNK2001 ×57（SDL_GL_SwapWindow/SDL_Init/TTF_Init/IMG_Init/ui::rhi_ui_context::*/ui::window_manager::* 等）+ fatal error LNK1120: 57 个无法解析的外部命令。旁证构型（OpenGL 禁用味型）：-DCMAKE_DISABLE_FIND_PACKAGE_OpenGL=TRUE 时 generate 阶段先在 tests/cv/CMakeLists.txt:28,29,49 报错（门禁只判 TARGET GLEW::GLEW 却链接 OpenGL::GL），到不了 test_ecs 链接——该味型已实测。基线 diff：当前 git status=87 项（40 M + 47 ??），C8 记录为 86 → 差 1 项；T1 零写入，最可能增量为 t9_v3_logs/（创建于 19:31:54，属用户 v3/t9 并行工作流，与 19:43 起在同 build/ 目录并发构建 test_op_parity_*/test_frontend_json 的外部进程互证），因基线清单在父会话上下文、无法逐条比对，需父会话复核；tests/engine/test_context_host.cpp 为基线内 M（用户并行编辑，mtime 2026-11-15 14:47:55），T1 未触碰，其 9 用例实测通过。预存失败（C11）：首轮构建遭 LNK1104（mylib_message.lib/mylib_runtime_device.lib 被外部并发构建占用）——环境性、非目标缺陷，等待外部构建结束后重跑即全绿，不触发升级；无任何 7/7 目标失败。

## 未完成项
- 86→87 的 +1 归属需父会话用其基线清单逐条比对确认（本会话仅有推断证据：t9_v3_logs/ 创建于 19:31:54）
- partial-UI 第三味型（CMAKE_DISABLE_FIND_PACKAGE_GLEW=TRUE）未实测；旁证味型中 examples/大庚剑阵:33-41、examples/灵枢:37-45 对缺失 mylib_ui_sdl2/mylib_ui_rhi 的 plain-name 链接仅在构建示例时才会暴露，本次未构建示例故未验证
- Debug 构型未重建/未实测（基线构型为 Release；build/tests/Debug 下 exe 为 10/19–10/23 旧产物）
- build/partial_ui 变体目录保留未清理（供 T3 复测；收尾时按流程删除）

## 遗留风险
（无）

## 下一步建议
T2（PMX 数据入库，按 2026-10-27 方案 P-T1…P-T6 三子轮）；后续任何轮次在 build/ 构建前注意外部并发构建（v3/t9 工作流）可能再次造成 LNK1104 输出占用
