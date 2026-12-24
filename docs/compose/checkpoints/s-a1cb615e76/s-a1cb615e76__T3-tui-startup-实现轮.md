# T3-tui-startup-实现轮

生成时间：2026-12-22T12:54:48.272Z
> 会话：s-a1cb615e76

## 本轮目标
给灵枢接上 --TUI/--tui 启动流程：开关登记与互斥 → 新角色 role_tui（端口三档→探活→拉起→就绪→进 TUI，拉起失败退 3）→ 最小 TUI 骨架（全屏画布+居中占位提示+Esc/Ctrl+C 退出并恢复终端）→ main 分发与 help 文案 → CMake 无条件收录并链接 mylib_UI/mylib_ui_terminal → 测试注册 CTest → 手册同轮同步；不改 LINGSHU_BUILD_UI 语义与无参启动器。

## 变更文件
- cli_options.h：RunMode 新增 tui（mode_switch_name 返回 --TUI、mode_command_name 走 default 空串）；CliOptions 新增 bool tui 标志（--TUI/--tui 两别名统一映射）
- cli_parser.cpp：known_switches 登记 --TUI 与 --tui（大小写敏感、独立 token）；argparse 注册两个布尔标志；has_tui 检测；4b 无参判定排除 has_tui；新增 4d-2 互斥块（与 --server 及全部业务命令 --stop/#3-#8/--run 并存退 2、带操作数退 2、--port 由 4a 现有规则拦下退 2）；文件头注释补 --TUI 口径
- help_text.cpp：静态表新增 ling_shu --TUI|--tui 行、用法行加 --TUI 终端界面、互斥规则新增第 10 条（两别名等价/互斥/不接受操作数/--port 不随/拉起失败退 3）
- main.cpp：include role_tui.h，switch 新增 case RunMode::tui → run_tui；分发注释补 TUI 分支说明（不改无参 UI 分支口径）
- 新增 roles/role_tui.h/.cpp：exe 目录（to_utf8）→ ctl_usable+load_config+launcher_resolve_port 端口三档（复用既有 inline 纯函数，未做提取，行为零变化）→ probe_health → 不健康则 spawn_self_server+wait_until_ready(50×100ms)，失败打印原因退 3 → 就绪后 lingshu_tui_run；无 LINGSHU_BUILD_UI 包裹
- 新增 ui/lingshu_tui.h/.cpp：TuiContext（exe_dir/port）、TuiPageDraw 回调与 tui_set_page_draw 注册点（T4 扩展）、lingshu_tui_run 主循环（33ms 帧、check_terminal_resize 重建画布、poll_event_nowait 统一轮询、Esc/Ctrl+C 退出）；骨架帧=单线外框标题+状态条+居中「TUI 骨架就绪（后续任务填充页面）」+底部键位提示；TuiSessionGuard RAII 恢复终端，非交互 stdin 打印提示退 0
- examples/灵枢/CMakeLists.txt：LINGSHU_SOURCES 无条件收录 role_tui.* 与 ui/lingshu_tui.*；target_link_libraries 追加 mylib_UI 与 mylib_ui_terminal（传递 mylib_message/mylib_config/mylib_rhi 链接通过）；LINGSHU_BUILD_UI 语义与 ui_placeholder TU 未动
- tests/ling_shu/test_lingshu_tui.cpp + CMakeLists.txt 新增独立目标 test_lingshu_tui 并 add_test，末尾以 if(TARGET) 追加依赖并入聚合 test_ling_shu（不改既有列表行）：5 用例覆盖两别名等价进 tui 模式、与 --server/--stop/#3-#8/--run 全互斥退 2、--port/操作数/未知变体退 2、--help 优先与 help 文本列开关、launcher_resolve_port 端口三档
- 手册同轮：docs/开发手册/examples/灵枢/cli.md（RunMode/CliOptions/登记集合/互斥表 4 行/测试指针）、roles.md（六角色、模块文件、§1 接缝表新增 run_tui 行、新增 §6 role_tui 章节）、新建 tui.md（骨架/主循环/键位/构建链接/T4 扩展点/测试）、手册 README（架构行、分册索引、约束速查方案 C1/C10 两行、最小开始加 --TUI 示例）、examples/灵枢/README.md（角色行、命令矩阵行与互斥条目、退出码 3 补 --TUI、单测清单、目录树 ui/ 行、分册索引加 tui）
- 命名自查：新类/结构体大驼峰（TuiSessionGuard/TuiContext/TuiPageDraw）、常量 k 前缀大驼峰（kFrameIntervalMs/kEscapeKey/kCtrlCByte）、函数蛇形；新增 .h/.cpp 注释无 **、反引号、三反引号、emoji（grep 自检 0 命中）

## 关键决策
（无）

## 验证方式与结果
构建（默认 LINGSHU_BUILD_UI=OFF，build/ VS 18 2026 Release）：cmake --build build --config Release --target ling_shu test_lingshu_tui 通过（构建前均按争用协议检查 cmake/ninja/msbuild/cl/link 进程，两次遇到并行任务构建：一次 configure 因并发跑 googlebenchmark FetchContent 报错、一次 LNK1104 库文件被占，均等待其结束后重跑成功）,运行态：ling_shu --TUI 后端未起 → 打印「未就绪…拉起自身 --server --port 8765」→ 就绪第 2/50 次 → 进入 TUI（本环境 stdin 非控制台，打印「TUI 需要交互式控制台（当前 stdin 不是终端），已退出」退 0）；ling_shu --tui 后端已运行 → 「灵枢后端已在运行：200 + status=ok, service=lingshu」直接进入；均退 0,拉起失败退 3：占住 8765 但不满足 service=lingshu 契约的桩（test_lingshu_fake_llama_fixture --port 8765）下跑 --TUI → 「就绪等待失败 第 50/50 次…（等待 5000ms 超时）」退出码 3；收尾杀桩后 ling_shu/夹具进程残留 0,互斥与参数（实跑退出码）：--TUI --server / --TUI --list / --TUI --run m / --TUI --stop / --TUI --show m / --tui --server 全部退 2；--TUI --port 9000 退 2（沿用现规则）；--TUI extra 退 2；--tui-typo 与 --Tui 退 2；--TUI --help 与 --help 退 0 且 help 含「ling_shu --TUI|--tui」行与第 10 条互斥规则,ctest：ctest --test-dir build -C Release -R "^test_lingshu" → 100% tests passed, 0 failed out of 25（含新增 test_lingshu_tui 5 用例；本会话 build/Testing 可写，直接用 ctest）,grep 自检：examples/灵枢/src 内 role_tui.* 与 ui/lingshu_tui.* 无 #ifdef LINGSHU_BUILD_UI（仅注释提及该宏）；全 src 无 Window/declarative 路径 include（C7/C10）,diff 自检：git diff -- examples/灵枢/src/roles/role_launcher.* examples/灵枢/src/ui/ui_placeholder.* 为空、git status 该两路径仅显示新增 lingshu_tui.* —— 无参启动器与占位逻辑零改动

## 未完成项
- TUI 全屏画面与 Esc/Ctrl+C 真实控制台交互验收未做：本执行环境 stdin 非控制台（GetConsoleMode=false），只能验证到就绪链与友好退 0；按裁定转人工验收（用户已确认「tui 需要人工验收，当前骨架正常」）
- LINGSHU_BUILD_UI=ON 独立构建树未跑（无现成 ON 构建树，重建成本高）：改动未触碰该宏分支与 ui_placeholder，仅由 test_lingshu_noui_gate_on 回归 ON 编译链

## 遗留风险
- 并行任务（T0 等）在同一 build/ 树持续构建：曾造成 configure 竞态与 LNK1104 文件占用，后续构建仍需按争用协议等待，不能并发第二个构建
- tests/ui/CMakeLists.txt 的 FetchContent googlebenchmark 在并发配置时会报 ExternalProject configure_file 找不到文件——属他任务文件，未触碰，若稳定复现需由该任务处理
- 本环境用 Start-Process/-RedirectStandardOutput 验证时：若用管道捕获 stdout，拉起的 detach 后端会继承管道句柄导致等待不返回（验证脚本需重定向到文件或只 Wait 指定 PID），非产品缺陷
- TuiContext 聚合字段（exe_dir/port）未加成员尾下划线：沿用同目录既有 CliOptions/health_probe_report 口径；若质量轮判为违规可机械改名（仅 1 个头 + 2 个调用点）

## 下一步建议
人工在真实控制台验收 --TUI：全屏骨架（标题栏/状态条/居中提示/底部键位）、Esc 与 Ctrl+C 退出后终端恢复、窗口 resize 重绘；完成后 --stop 收尾,T4 按 tui_set_page_draw 注册点接管页面扩展（骨架帧自动回落，无需改主循环）,质量轮独立复跑：重建 + ctest -R test_lingshu + 互斥/退 3/退 2 证据复验 + grep/diff 自检复验
