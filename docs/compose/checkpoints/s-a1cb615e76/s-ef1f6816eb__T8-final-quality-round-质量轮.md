# T8-final-quality-round-质量轮

生成时间：2026-12-23T14:29:43.398Z
> 会话：s-ef1f6816eb

## 本轮目标
路线1（T1–T9）最终质量轮：独立复跑构建与ctest（按用户2026-12-23裁定收窄为本任务改动目标）、C1–C10 逐条证据、STANDARDS §7 十项、跨模块一致性（键码/分栏反哺/config双来源/协议口径/键位总表/死链）、README-CHANGELOG 同步与 tui.md 人工验收清单汇总

## 变更文件
- 只读审查零代码/文档改动，唯一写入为本检查点
- OFF 构建证据：按用户原话「不要全量构建，只构建你更改过的测试内容」收窄——build 工具执行 cmake --build build --config Debug --target ling_shu test_ling_shu test_terminal_ui test_terminal_input_utf8 test_terminal_ctrl_keys test_terminal_mouse test_terminal_layout test_terminal_new_controls test_canvas_diff → exit 0（构建前 Get-CimInstance 查无活跃 cmake/ninja/make/cl/link/MSBuild）
- ctest 灵枢套件：ctest --test-dir build -C Debug -R '^test_lingshu_' → 100% tests passed, 0 failed out of 30（15.42s，含 #377 gate_off 与 #378 gate_on、#384 tui、#387 tui_pages、#388 model_search、#389 tui_settings、#390 tui_server_chat、#385 model_config）
- ctest Terminal 套件：-R 'test_terminal|test_canvas_diff' → 12 例中 6 Passed（ui/input_utf8/ctrl_keys/mouse/layout/new_controls/canvas_diff）、1 Failed（test_terminal_input_utf8 首跑红）、5 Not Run（spinner/list_view/tree_view/html/html_visual 未在本范围构建）
- 归因：input_utf8 直跑 7/7 exit 0 + ctest 复跑 2/2 全绿 → 并行负载偶发进程拉起型，非本任务红；test_terminal_spinner 独立构建复现 LNK2019（ui::terminal::ansi_optimizer ctor，与 2026-08-22 遗留口径一致）→ 遗留项；html×2 属本范围外未构建
- ON 配置：无既有 ON 构建树（build/ 及其子目录无 LINGSHU_BUILD_UI:BOOL=ON 缓存），全量 ON 树按用户裁定未建；以 test_lingshu_noui_gate_on（tests/ling_shu/CMakeLists.txt:327-335，COMPILE_DEFS LINGSHU_BUILD_UI 编 role_launcher.cpp）+ #378 Passed 作为 ON 编译链门禁证据
- C1–C10 逐条 grep/读点证据齐备（详见本轮报告）：C1 无新增 option（examples/灵枢/CMakeLists.txt:18 唯一 option、TUI 源 :100-116 无条件收录、if(LINGSHU_BUILD_UI) 仅 :131/:182）；C2 cli_parser.cpp:190-195/341-354 + role_tui.cpp:41-53（probe 800ms、spawn、wait_until_ready(50,100)、失败退 3）+ 实跑 ling_shu --help 退 0 含 --TUI；C3 model_config.h:7-8/44-77、model_config.cpp:297 建目录、tests 77/121/151/202；C4 lingshu_config.h:19-20 + tests 285（legacy port=9011）/348；C5 tui_page_model_search.cpp:30/217/245 + test 343；C6 readme_cache.h:8-13/75-84 + tests 276/296/315/343/360；C7 include 审计仅 UI/Terminal/**+std+本例自有头，0 Window/declarative/sidebar/dock/toolbar/window::；C8 terminal_ui.h:302-347 + tests/ui/test_terminal_ctrl_keys.cpp + ui/Terminal 手册 :116-125；C9 注释禁令 28 文件 0 违规、测试注册齐、版本指针三处 1.14.35；C10 lingshu_tui.cpp:197 check_terminal_resize、全走 terminal_ui_manager、无显示服务器依赖
- 跨模块：键码 0x0200-0x021F（kPasteKey 0x0216）与 0x0300-0x03FF 互斥（terminal_ui.h:305-341），text_input.h:131 与 widgets.h:577 经 is_non_text_key 排除；分栏薄包装 tui_clamp_nav_ratio/tui_split_bounds（lingshu_tui_pages.cpp:316-324）委托库件 + 测试 split_bounds_delegates_to_library（test:613）；config 双来源同路径（settings809-854 vs --set 144-189 同用 is_model_param_key/validate_config_value/write_model_params）；协议口径与 task.md（state/download/build/running_models）、frontend.md（/admin/shutdown、GET /api/task Bearer ctl）、v1_api.md（chat/completions SSE、C8 禁 http_client）逐点一致；键位总表无冲突、无 Ctrl+H/I/J/M 绑定（全仓 ctrl_key 仅 C/T/B/L/G/O/D/P/N/R）
- 死链：53 份任务触碰手册 563 条内部链接全量解析，死链 13 条全部与 HEAD 逐字相同（含已知 widgets.md:5/20/67 与 i18n_label/spinner/widget/interactive_menu 10 条历史遗留），新增死链 0
- 人工验收清单盘点：tui.md §9.2 恰 12 行（296-307，其中鼠标 6 行 302-307）、§10.3 5 行（368-372）、§11.4 8 行（420-427）、§12.3 8 行（508-515），全部归用户真实控制台验收

## 关键决策
（无）

## 验证方式与结果
build exit 0（9 目标）；ctest ^test_lingshu_ 30/30 Passed 0 failed；ctest Terminal 12 例=6 Passed+1 Failed(input_utf8 直跑7/7、复跑2/2全绿=并行偶发归因)+5 Not Run(3 遗留 LNK2019 已独立复现+2 范围外未构建)；ling_shu --help 退 0 含 --TUI；gate_on 目标带 LINGSHU_BUILD_UI 定义编译并通过；C1–C10 全部有文件:行号证据；STANDARDS §7 十项逐项核对（两处已登记命名边缘项 k_scan_codes/k_scan_keys、TuiContext 无尾下划线）；新增死链 0；注释禁令 28 文件 0 违规

## 未完成项
- LINGSHU_BUILD_UI=ON 全量独立构建树未建（用户 2026-12-23 原话「不要全量构建，只构建你更改过的测试内容」裁定收窄；README §2 的 build/t3-ui 配置法已备，建议收尾时补跑一次 ON ling_shu 构建）
- 全仓全量 ctest 未跑（同上用户裁定）；本任务范围外目标未纳入
- 根 README 未同步本任务交付（README.md 0 处 TUI/config-model 命中，C9 含义列「根 README 灵枢章节同步」未做）、CHANGELOG 无本任务条目、CONTEXT 活跃方向未记本任务——三项按 STANDARDS §9.4 属收尾提交动作
- examples/灵枢/README.md 单测清单缺 test_lingshu_tui_settings 与 test_terminal_ctrl_keys/mouse/layout，且无鼠标(T9)交付描述
- tui.md §9.2/§10.3/§11.4/§12.3 共 33 行人工验收全部归用户，未执行
- examples/灵枢/ui参考/（9 张参考截图，未跟踪）须在收尾提交时排除，否则违反 STANDARDS §5 examples 交付规则

## 遗留风险
- lingshu/terminal 套件在并行负载下存在进程拉起型偶发红（本轮回测已复现 input_utf8 一次，复跑归因）
- tests/ui spinner/list_view/tree_view LNK2019（缺 ui_terminal 依赖）为 2026-08-22 遗留，长期不补链会持续 Not Run
- VT 鼠标跟踪在 ssh/ConPTY 宿主下的真机行为未验证；POSIX enable_raw_mode 恒 false 的输入退化未真机验证
- 工作区含大量用户并行改动（rhi/AI/shaders/agent），收尾提交须严格只暂存本任务路径

## 下一步建议
向父会话提交 T8 结论（通过与否 + 问题清单 + 双范围构建与 ctest 证据 + 人工验收汇总），由父会话决定收尾待办（根 README/CHANGELOG/CONTEXT 同步、ON 树补跑、examples README 补漏）与派发
