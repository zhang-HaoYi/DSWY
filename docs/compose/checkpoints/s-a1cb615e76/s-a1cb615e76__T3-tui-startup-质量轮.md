# T3-tui-startup-质量轮

生成时间：2026-12-22T13:35:19.595Z
> 会话：s-a1cb615e76

## 本轮目标
独立复跑 T3 --TUI 启动接线：重建+ctest、C2 行为抽验、C1/C7/C10/端口复用/互斥矩阵/STANDARDS/越界逐条验收

## 变更文件
- 判据1 独立复跑：按争用协议先轮询至无 cmake/ninja/msbuild/cl/link 进程（21:13:25 idle），再 cmake --build build --config Release --target ling_shu test_ling_shu 退出 0（ling_shu.exe 21:14:29、test_lingshu_tui.exe 21:17:24 均为本轮新产物）；ctest --test-dir build/tests -C Release -R test_lingshu → 25/25 Passed（含 #377 test_lingshu_tui），未复用实现轮证据
- 判据2 C2 行为抽验（全部实跑 fresh 二进制）：--help 退 0 且含 ling_shu --TUI|--tui 表行+用法行+第 10 条互斥规则；互斥矩阵 19 组实跑：--TUI 与 --server/--stop/--list/--set/--llama/--search/--install/--show/--run/--port(9000 与 8765)/操作数/--Tui/--tui-typo/--update/--force/--install+--update/--force+--search/--server+--stop 全部退 2，--TUI --help 与 --TUI -h 退 0，--TUI --server --port 9000 退 2；后端未运行 --TUI → 「未就绪…拉起自身 --server --port 8765」→ 第 2/50 次就绪 → 实际画出全屏骨架帧（外框标题/状态条/居中提示/底部键位 ANSI 落盘可证）；后端已运行 --tui → 「已在运行：200+service=lingshu」直接进入；文件 stdin 非控制台 → 「TUI 需要交互式控制台…已退出」退 0（判定合理：不挂死不半初始化，与 tui.md §4/§7 一致，且用户裁定 tui 需人工验收、当前骨架正常）；就绪超时退 3：占坑桩 test_lingshu_fake_llama_fixture --port 8765 下 → 「就绪等待失败 第 50/50 次…等待 5000ms 超时」EXIT=3；--stop 收尾退 0，收尾后 LISTENERS=0、ling_shu/夹具残留进程 0
- 判据3 C1：git diff role_launcher.h/.cpp、ui_placeholder.h/.cpp 全空、git status 无改动（仅新增 lingshu_tui.*）；examples/灵枢/CMakeLists.txt 仅 option(LINGSHU_BUILD_UI…) 一个 option 且为上下文未改行，LINGSHU_SOURCES 无条件收录 role_tui.*/lingshu_tui.*，if(LINGSHU_BUILD_UI) 块与 target_compile_definitions 未动；TUI 四源 grep LINGSHU_BUILD_UI 仅注释提及、无 #ifdef
- 判据4 C7/C10：role_tui.*/lingshu_tui.* include 仅 std + 灵枢自有头（cli/config/file/server/roles）+ UI/Terminal/{canvas,primitives,terminal_ui}，grep Window/declarative/sdl/X11 无命中（仅 C10 注释文字）；terminal_ui.h 传递 include 的 windows.h/conio.h 属控制台 API（VT/原始输入），非 GUI 窗口系统
- 判据5 端口复用：role_tui.cpp:32-39 与 role_launcher.cpp:37-45 逐行同构（ctl_usable→load_config→launcher_resolve_port），探活 800ms、spawn、wait_until_ready(50,100) 与失败退 3 文案完全一致；launcher_resolve_port 为 frontend_protocol.h:31-39 inline 纯函数（文件未改动），无需提取属实
- 判据6 互斥矩阵：回读 cli_parser.cpp:282-300 4d-2 块，17 个既有开关逐一推演（4a 拦 --port、4a-2 拦 --update、4a-3 拦 --force、4c/4d 兜底、4d-2 拦 --server/business/操作数）+ 实跑 19 组全退 2，无漏网；--noui 三别名为修饰开关按设计并存（实跑 --TUI --noui 解析通过进 TUI 路径）
- 判据7 STANDARDS：文件蛇形（role_tui/lingshu_tui）、类大驼峰（TuiSessionGuard/TuiContext/TuiPageDraw）、常量 k 前缀（kFrameIntervalMs/kEscapeKey/kCtrlCByte）、全局 g_page_draw、成员 raw_ok_ 带尾下划线合规；TuiContext.exe_dir/port 无尾下划线——按 §1.1 字面不合规，但与同目录 CliOptions（含本轮新增 tui 字段）及 CtlInfo/CliParseResult 等全部既有数据结构口径一致，未扩大违规面，判为边缘项交父裁定；注释禁令扫 5 个新文件+4 个改动文件：无反引号/emoji/**（仅 /** 块注与 char** 代码），零违规；test_lingshu_tui.cpp 5 个 DEBUG_TEST + init/run_all_tests + add_test 注册 CTest 实跑通过；手册比对发现 2 处失同步（见问题清单）
- 判据8 越界：全仓 git diff grep tui/TUI 命中全部落在 T3 声明文件（cli_options/cli_parser/help_text/main/CMakeLists/tests CMakeLists/两份 README/cli.md/roles.md/tui.md/新增源），T3 各 hunk 逐块回读均纯 TUI 相关、无顺手优化；help_text.cpp、cli.md、roles.md、两份 README、两份 CMakeLists 内混有 T1（--set 分流/params.json/键白名单、model_config、test_lingshu_model_config）与 T2（task_registry/task.md/test_lingshu_task_api）并行任务 hunk，内容与 T1/T2 新增文件/测试注册对应，非 T3 所为

## 关键决策
（无）

## 验证方式与结果
ctest --test-dir build/tests -C Release -R test_lingshu → 100% tests passed, 0 failed out of 25（23.26s）,行为抽验 19 组互斥全退 2、--help 退 0 含 --TUI、拉起→就绪→骨架帧渲染、已运行直进、stdin 文件退 0、桩占坑退 3、--stop 收尾 0 残留,git diff 证明 role_launcher/ui_placeholder/LINGSHU_BUILD_UI option 零改动；grep 证明 TUI 源无 #ifdef LINGSHU_BUILD_UI、无 GUI include、无 TUI 专属 CMake option

## 未完成项
- 交互式控制台下 Esc/Ctrl+C 退出与 resize 重绘未自动验收：按用户裁定「tui需要人工验收，当前骨架状态：正常」转人工（本环境仅验证到骨架帧实际渲染 + 非控制台退 0）
- LINGSHU_BUILD_UI=ON 独立构建树未复跑（无现成 ON 树），仍由 test_lingshu_noui_gate_on 回归（本轮 ctest 该用例 Passed）
- 2 个手册失同步 + 1 个命名边缘项待父裁定是否进修复轮

## 遗留风险
（无）

## 下一步建议
父裁定问题清单：① tui.md §2/§4 类型名与源码不符（tui.md:31/32/33/65 应为 TuiContext/TuiPageDraw/TuiSessionGuard）；② docs/开发手册/examples/灵枢/README.md:88 分册索引仍写「五角色接缝」（roles.md 已改六角色）；③ TuiContext 成员无尾下划线（严格 §1.1 vs 同目录口径张力）；修复属文档级，建议轻量修复轮
