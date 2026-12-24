# T9-tui-mouse-backfeed-修复轮

生成时间：2026-12-23T10:28:52.014Z
> 会话：s-ef1f6816eb

## 本轮目标
修复质量轮 P1-P4（4 处新增死链、2 处成员命名、边框口径限定、9.2 清单补第 ⑥ 项）

## 变更文件
- P1 死链：docs/开发手册/ui/Terminal/terminal_ui.md:418 [tui.md](../examples/灵枢/tui.md) -> ../../examples/灵枢/tui.md
- P1 死链：docs/开发手册/ui/Terminal/layout.md:136 [examples/灵枢 tui.md](../examples/灵枢/tui.md) -> ../../examples/灵枢/tui.md
- P1 死链：docs/开发手册/ui/Terminal/control/widgets.md:206 两处 [terminal_ui.md §3.4.1/§3.4.2](../../terminal_ui.md) -> ../terminal_ui.md（与 text_input.md:137 同写法）
- P1 校验：6 个改动手册（terminal_ui.md/layout.md/control/text_input.md/control/widgets.md/Terminal README.md/examples 灵枢 tui.md）101 条相对链接全量解析，死链 3 条 = widgets.md:5/20/67，git show HEAD 确认 HEAD 即已存在（HEAD 同集校验也是这 3 条），本轮新增死链 0；历史遗留不动（注：任务描述写 5 条，实测该 3 行共 3 条链接）
- P2 命名（裁定=改）：STANDARDS §1.1 第 49 行「成员变量 蛇形 + 尾下划线」、§7 第 260 行「成员带尾下划线」，全文无库侧/聚合体豁免条款，§1.4 历史命名容忍不覆盖 T9 新增代码 —— examples/灵枢/src/ui/lingshu_tui_pages.h:186 list_bounds -> list_bounds_，同步 lingshu_tui_pages.cpp:83、:506、tests/ling_shu/test_lingshu_tui_pages.cpp:400、docs tui.md:62
- P2 命名：include/UI/Terminal/layout.h:42-43 SplitBounds::first/second -> first_/second_（含 :38 头注与 :78-101 全部赋值点），同步 tests/ui/test_terminal_layout.cpp 全部使用点、examples/灵枢/src/ui/lingshu_tui_pages.cpp:325-326、tests/ling_shu/test_lingshu_tui_pages.cpp:632-633、docs ui/Terminal/layout.md:62/63/92/110/111/115/118/140
- P3 口径限定：docs/开发手册/examples/灵枢/tui.md:202 「边框 / 分隔条…一律 none」-> 「导航边框 / 分隔条…」；examples/灵枢/src/ui/lingshu_tui_pages.h:213 tui_hit_test 头注 「点在边框、分隔条…」-> 「点在导航边框、分隔条…」（与 tui.md:286 人工清单及测试口径一致；仅改文档/注释，不改命中代码行为）
- P4 清单补全：docs/开发手册/examples/灵枢/tui.md §9.2 新增第 6 行（tui.md:291）「resize 后鼠标命中 | resize 控制台窗口改变尺寸后，再单击导航项与在导航区滚滚轮 | 点击与滚轮仍命中正确区域（分栏与列表几何按新尺寸重算，无错位）」，与实现轮检查点未完成项 ①-⑥ 的 ⑥ 口径一致，9.2 现为 6 个鼠标行

## 关键决策
（无）

## 验证方式与结果
构建前 Get-CimInstance 查无 cmake/ninja/make/cl/link/MSBuild（用户并行 Release 构建持续到 18:18，等其退净后才构建）；cmake --build build --target test_terminal_layout test_lingshu_tui_pages test_terminal_mouse ling_shu -> exit 0；cmake --build build --target examples（STANDARDS §4.6）-> exit 0；ctest -R 'test_terminal_mouse|test_terminal_layout' 2/2 Passed；ctest -R 'lingshu' 共 5 次全量：3 次 27/27 Passed（含收尾复跑），2 次各挂 1 例且互不相同（test_lingshu_run_api、test_lingshu_task_api），单跑 test_lingshu_task_api 3 次全过、随后两次全量 27/27，判为并行负载下进程拉起型偶发，两例均非 TUI 源（TUI 的 test_lingshu_tui 与 test_lingshu_tui_pages 每次均 Passed）；ctest -R 'test_terminal' 8 Passed + 3 Not Run（spinner/list_view/tree_view 历史 LNK2019 遗留，未触碰）；链接校验 101 条/死链 3 条全为 HEAD 遗留（widgets.md:5/20/67），本轮新增死链 0；改动的 11 处代码/注释复核无反引号、无排版 **、无 emoji

## 未完成项
- 真实控制台人工验收 ①-⑥ 归用户（含新增的 ⑥ resize 后命中）
- widgets.md:5/20/67 三条 HEAD 遗留死链按任务要求不动，留待历史整改
- VT 鼠标跟踪在 ssh/ConPTY/VT 宿主下的真机行为仍是实现轮遗留风险

## 遗留风险
- 用户并行 Release 构建与本轮 Debug 构建共用 build/，本轮所有构建均在进程门禁退净后执行，若用户再启构建需重新门禁
- lingshu 套件在并行负载下偶发非 TUI 用例失败（run_api/task_api），复跑归因，非 T9 缺陷
- 内容区边框点击在 T5-T7 注册可聚焦页后会进页焦点（实现轮遗留观察项）

## 下一步建议
向父会话提交 P1-P4 修复结论与证据，等待质量轮复核/用户人工验收
