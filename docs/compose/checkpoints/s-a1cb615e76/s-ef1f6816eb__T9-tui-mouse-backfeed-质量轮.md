# T9-tui-mouse-backfeed-质量轮

生成时间：2026-12-23T09:35:09.775Z
> 会话：s-ef1f6816eb

## 本轮目标
只读独立验收 T9 鼠标操作与分栏反哺：独立复跑构建与 ctest（不复用实现轮证据）、反哺等价性逐条核对、鼠标码段/VT 生命周期/命中测试与 tui.md 6.2 逐项比对、范围纪律、C7/C8/C10、STANDARDS §8 与注释禁令命名、手册一致性

## 变更文件
- 零代码/文档改动（只读审查；唯一写入为本检查点）
- 独立复跑：构建前 Get-CimInstance Win32_Process 查无 cmake/ninja/make/cl/link/MSBuild；build 工具构建 test_terminal_mouse test_terminal_layout test_lingshu_tui_pages ling_shu -> exit 0；cmake --build build --target examples（STANDARDS §4.6 聚合）-> exit 0；单跑三二进制 mouse 7/7、layout 4/4、tui_pages 22/22
- ctest 独立证据：-R 'test_terminal_mouse|test_terminal_layout' 2/2 Passed；-R 'lingshu' 首跑 26/27（test_lingshu_resource_api SEGFAULT）复跑两次 27/27 Passed，单跑该用例 6 次全过，其源只链 resource/gate/registry/model_scope/model_resolve（tests/CMakeLists.txt:161-167）不含 TUI 源，判为进程拉起型偶发、非本任务缺陷；-R 'test_terminal' 8 Passed + 3 Not Run，与实现轮口径一致
- 3 个 Not Run 归因独立验证：build --target test_terminal_spinner 复现 LNK2019/LNK1120 无法解析 ui::terminal::ansi_optimizer::ansi_optimizer，注册行 tests/ui/CMakeLists.txt:44-46 由 git blame 5701528af (2026-08-22) 且本轮 diff 未触碰，历史遗留非 T9 缺陷
- 反哺等价性：git show HEAD 的反哺前 tui_split_bounds 与 include/UI/Terminal/layout.h split_bounds 逐条比对（比例钳 [0.1,0.9]、分界 (int)(长边*比例) 钳 [1,长边-2]、长边<3 或另一维非正给原点零尺寸、1 列分隔条、nav_/content_ 装配）完全一致；kTuiNavRatioMin/Max 改取 kSplitRatioMin/Max；既有数值用例 split_bounds(80->8/71、9.0->72/7) 与 ratio_clamp 未改动仍钉语义
- 鼠标码段：kMouseKeyBase=0x0300 独立于 Ctrl 0x0200-0x021F（含 kPasteKey 0x0216）；is_ctrl_key 区间与 T2 原 0x0200-0x021F 排除完全等同，text_input/widgets 改 is_non_text_key 后 Ctrl 排除语义不回归且新增鼠标页排除，kPasteKey 粘贴分支仍在插入分支之前；Ctrl+H/I/J/M 全仓零绑定（仅 C/T/B/L/G/O/C）
- VT 生命周期与 peek：enable/disable 幂等且有序列断言，TuiSessionGuard 构造 enable_raw 成功后 enable、析构 clear_screen->disable->disable_raw->shutdown 兜底；decode_vt_event 边界（不完整 0 / 非鼠标 -1 / 消费 >0、释放 type=none 但消费）有用例；peek_vt_mouse 对裸 ESC、ESC+字母、ESC+[ 两段均 decode 返回 -1/0 且只窥不删键按下记录，Esc 两段退出语义不被破坏（含双 ESC 连按推演）
- 范围纪律：git diff HEAD 工作区，T9 改动恰为实现轮 18 路径；git grep kMouseKeyBase|is_non_text_key|split_bounds|tui_handle_mouse|mouse_tracking|decode_vt_event 等 T9 标识在 18 路径外零命中；未碰 T5-T7 页面（工作区无 pages 目录）、未修 tests/ui 三目标；test_terminal_input_utf8.cpp 与 test_terminal_ctrl_keys.cpp 属 T2 同谱系未提交改动（T2 质量轮已裁定），tests/CMakeLists.txt 属并行 config 改动
- C7/C8/C10：TUI 四源 include 仅 UI/Terminal/** + std + 本例自有头，无 Window/declarative/sidebar/dock/toolbar/window::，无 GetConsoleScreenBufferInfo/ioctl/system 直接调用（尺寸走 terminal_ui_manager），LINGSHU_BUILD_UI 命中仅注释
- STANDARDS §8：test_terminal_layout/test_terminal_mouse 经 mylib_add_simple_test 注册 CTest 并通过；layout.md 新手册页（engine 样式 7 章）；Terminal README 文件清单 + 分册计数 38 与实际 38 个 md 一致、折键表 0x0300；项目侧 tui_clamp_nav_ratio/tui_split_bounds 切为库件薄包装
- 注释禁令与命名：11 个改动 .h/.cpp 逐行 grep 无反引号、无排版 **（仅 Doxygen /**）、无 emoji（text_input.h:534/536/570、widgets.h:190 为历史行未触碰）；命名发现 1 处偏离：lingshu_tui_pages.h:186 TuiNavGeometry::list_bounds 缺尾下划线（同结构另三成员与 TuiMouseHit/TuiSplitBounds 均带），layout.h:42-43 SplitBounds::first/second 亦为裸名
- 手册一致性：terminal_ui.md 3.4.2/4.6 新章与 4.7 顺延、TOC 无断链、全仓无把 4.6 当 utils 的残留引用；tui.md 2.2/4/5/6/9 与源码常量（400/1 格/32/0.11f/0x0300）逐项一致；6 个手册 101 条相对链接全量校验发现 7 条死链，其中 4 处为本轮新增

## 关键决策
（无）

## 验证方式与结果
构建前争用检查通过；build test_terminal_mouse/test_terminal_layout/test_lingshu_tui_pages/ling_shu exit 0；examples 聚合 exit 0；ctest -R 'test_terminal_mouse|test_terminal_layout' 2/2 Passed；ctest -R 'lingshu' 27/27 Passed（两次复跑，首跑 1 个 resource_api 偶发 SEGFAULT 已归因并排除 T9 关联）；ctest -R 'test_terminal' 8 Passed + 3 Not Run（LNK2019 ansi_optimizer 历史遗留独立复现）；三二进制单跑 7/7、4/4、22/22；链接校验 101 条/7 死链（4 新增）

## 未完成项
- 问题 P1（阻断）：本轮新增 4 处仓库内死链 —— terminal_ui.md:418 与 layout.md:136 的 ../examples/灵枢/tui.md 应为 ../../examples/灵枢/tui.md；widgets.md:206 两处 ../../terminal_ui.md 应为 ../terminal_ui.md（同轮 text_input.md:137 即用正确写法），违反 STANDARDS §9.2 引用有效性与 §7 第 10 项
- 问题 P2（轻微）：命名偏离 STANDARDS §1.1 —— lingshu_tui_pages.h:186 list_bounds 缺尾下划线；layout.h:42-43 SplitBounds::first/second 裸名（同轮 TuiSplitBounds/TuiMouseHit 均带尾下划线，不一致）
- 问题 P3（轻微，文档歧义）：tui.md:202 与 lingshu_tui_pages.h tui_hit_test 注释写「边框……一律 none」，但内容区边框像素属 content_bounds_（lingshu_tui_pages.cpp:398 写入、命中判断先于导航），点内容区边框给 content_click；仅导航边框排除（测试 :445-452 与 tui.md:286 均已限定为导航边框），建议把 §6.2 与头注限定为「导航边框」
- 问题 P4（人工验收清单不完整）：实现轮检查点记「按 tui.md 9.2 的 6 项（①-⑥）」，但 tui.md:286-290 只有 5 项鼠标行，缺 ⑥「resize 后点击与滚轮仍命中正确区域」
- 真实控制台人工验收（①-⑥）归用户；「按钮激活」依赖 T5-T7 页面控件，当前五页空骨架

## 遗留风险
- VT 跟踪序列在 ssh/ConPTY/VT 宿主下的行为未经真机实测（peek_vt_mouse 组装路径同样未实测），列为遗留风险
- test_lingshu_resource_api 首跑一次 SEGFAULT（进程拉起型、并行负载下），后续 2 次全量 + 6 次单跑均过，若复现需单独排查
- 内容区边框点击在 T5-T7 注册可聚焦页后会进页焦点，届时 §6.2 歧义会变成可观察行为差异
- 双击 400ms/1 格手感与 VT 真机体验待用户人工验收调整

## 下一步建议
向父会话提交结论：未通过（P1 死链阻断 + P2/P3/P4 问题清单），建议派发修复轮改 4 处死链、补 tui.md 9.2 第 ⑥ 项、限定边框口径、整改两处成员命名
