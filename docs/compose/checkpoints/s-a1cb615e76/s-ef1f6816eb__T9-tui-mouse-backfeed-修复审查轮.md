# T9-tui-mouse-backfeed-修复审查轮

生成时间：2026-12-23T10:38:18.339Z
> 会话：s-ef1f6816eb

## 本轮目标
只读复核修复轮 P1-P4 闭环（死链 0 新增、命名整改、边框口径限定、9.2 清单 6 项）+ 范围纪律 + 独立复跑 + 质量轮已过项抽查

## 变更文件
- 只读审查，零代码/文档改动，唯一写入为本检查点
- P1：对 6 个手册（terminal_ui.md/layout.md/control/widgets.md/control/text_input.md/ui/Terminal/README.md/examples/灵枢/tui.md）按同口径全量解析相对链接 = 101 条，死链 3 条，全部为 docs/开发手册/ui/Terminal/control/widgets.md:5、:20、:67（../../terminal_ui.md、../../animation.md、../../terminal_ui.md），git show HEAD 同三行即为同链接，HEAD 即存在；本轮新增死链 0（修复点 terminal_ui.md:418、layout.md:136 已为 ../../examples/灵枢/tui.md，widgets.md:206 已为 ../terminal_ui.md）
- P2：STANDARDS.md:49「成员变量 蛇形 + 尾下划线」、STANDARDS.md:260「成员带尾下划线」，§1.1(43-55) 全表与 §1.4(75-84) 历史容忍均无库侧/聚合体豁免；全仓 \blist_bounds\b 0 命中（list_bounds_ 已落 lingshu_tui_pages.h:186、.cpp:83/:506、test_lingshu_tui_pages.cpp:400、tui.md:62）；T9 六文件中 first/second 仅以 first_/second_ 出现（layout.h:38/42-43/78-100、test_terminal_layout.cpp 42 处、lingshu_tui_pages.cpp:325-326、test_lingshu_tui_pages.cpp:632-633、layout.md:62/63/92/110-140），无 SplitBounds 裸名残留（其余 first/second 命中均为无关 pair/局部/split_panel.h 参数）；四目标构建 exit 0
- P3：tui.md:202 已为「导航边框 / 分隔条 / 标题栏 / 状态条 / 列表项之外」、lingshu_tui_pages.h:213 已为「点在导航边框、分隔条…」；对照 tui_hit_test 实现（lingshu_tui_pages.cpp:476-526）与测试（test_lingshu_tui_pages.cpp:444-466）：content_bounds 先判给 content_click、导航内区外给 none，与质量轮通过口径逐条一致，命中代码零行为变化；pages.h:213 注释无反引号/排版 **/emoji（STANDARDS §3.2）
- P4：tui.md §9.2(276-291) 鼠标行恰 6 条（286 鼠标切页与选中/287 双击激活/288 滚轮导航/289 内容区点击/290 鼠标模式恢复/291 resize 后鼠标命中），与实现轮 ①-⑥ 逐项对应，第 ⑥ 项为 resize 后命中
- 范围纪律：mtime 扫描显示 17:30 后被改文件恰为修复轮声明的 9 个路径（terminal_ui.md、widgets.md、layout.h、test_terminal_layout.cpp、lingshu_tui_pages.h/.cpp、test_lingshu_tui_pages.cpp、layout.md、tui.md），无越界、无顺手优化，用户并行改动（AI/agent、CMakeLists、shaders 等）未被触碰
- 独立复跑：构建前 Get-CimInstance Win32_Process 查无 cmake/ninja/make/cl/link/MSBuild；cmake --build --target test_terminal_layout test_lingshu_tui_pages test_terminal_mouse ling_shu -> exit 0；ctest -R 'test_terminal_mouse|test_terminal_layout' 2/2 Passed；ctest -R 'lingshu' 首跑 26/27（test_lingshu_task_api Failed）→ 单跑 2 次全过 → 复跑全量 27/27 Passed，TUI 两例（test_lingshu_tui、test_lingshu_tui_pages）两轮均 Passed；ctest -R 'test_terminal' 8 Passed + 3 Not Run（spinner/list_view/tree_view 历史 LNK2019，非本任务）
- 质量轮已过项抽查：反哺等价（layout.h:71-103 split_bounds 比例钳/分界钳 [1,长边-2]/退化原点零尺寸/1 列分隔条与质量轮核对一致）、码段互斥（kMouseKeyBase=0x0300、kCtrlKeyBase 0x0200-0x021F 含 kPasteKey=0x0216，terminal_ui.h:309/327/333/340）、VT 生命周期（kVtMouseEnableSeq/DisableSeq 与 enable/disable 幂等，terminal_ui.h:267-297）、命中语义（tui_hit_test + 4 个 T9 用例 421/529/542/613 均在且全过）——均未被本轮修复破坏

## 关键决策
（无）

## 验证方式与结果
构建门禁 NO_ACTIVE_BUILD_PROCS；四目标 MSBuild exit 0；ctest mouse|layout 2/2；lingshu 首跑 26/27(task_api 偶发，按口径单跑 2 次+复跑 27/27 归因，TUI 两例每轮 Passed)；test_terminal 8 Passed+3 Not Run；链接校验 101 条/3 死链全为 HEAD 遗留、0 新增；改名 grep 0 残留；mtime 窗口 9 文件全在声明路径内

## 未完成项
- 真实控制台人工验收 ①-⑥ 归用户（tui.md §9.2 现为 6 项完整清单，含新增 ⑥ resize 后命中）
- widgets.md:5/20/67 三条 HEAD 遗留死链留待历史整改（按任务要求本轮不动）
- VT 鼠标跟踪在 ssh/ConPTY/VT 宿主下的真机行为仍是遗留风险

## 遗留风险
- lingshu 套件并行负载下进程拉起型偶发（本轮 test_lingshu_task_api 首跑挂 1 例，单跑与复跑全过、非 TUI 源），复跑归因口径同质量轮
- 本轮为只读审查，修复轮改动无已提交基线，范围纪律以 mtime 窗口 + 声明路径逐点核验为证据
- 用户并行 Release/Debug 构建若再启动，需重新过进程门禁

## 下一步建议
向父会话提交结论：通过（P1-P4 全部闭环），等待用户按 tui.md §9.2 六项人工验收
