# T6-t6-settings-library-修复轮

生成时间：2026-12-23T12:45:57.882Z
> 会话：s-ef1f6816eb

## 本轮目标
修复质量轮问题（P1 回读状态只写不读、P2 空模型名文案与实际来源矛盾、P3 非参数分区可视高度多扣 2）

## 变更文件
- P1 examples/灵枢/src/ui/tui_page_library.h:65-97：library_detail_fields 的 running_state 参数口径改（回读失败时给失败文本）；新增纯函数 library_status_line（状态行拼装：回读中并入请求提示、终态覆盖请求提示与空提示、陈旧终态不遮蔽更晚动作提示）与 library_running_display（回读失败文本不回落「未加载」，其余按 running_models 快照）
- P1 examples/灵枢/src/ui/tui_page_library.cpp:37-41 常量 kRunningStatusIdle/kReadbackRequestHint/kReadbackInProgress；:71 running_status_ 默认值改常量；:182 refresh_detail 改调 library_running_display（详情栏回读失败与未加载可区分）；:202 请求写「回读中...」；:218-219 成功文案改「回读成功: 运行中模型 N 个」；:225 回读完成回调 set_status(终态) 覆盖「已请求回读运行状态」；:393-401 状态行 get_status 拼装处并入 running_status_/running_fetching_ 经 library_status_line；:451 U 键先落请求提示再触发回读（防完成结果被反向覆盖）；:544-570 两纯函数实现
- P2 examples/灵枢/src/ui/tui_page_settings.h:76-77 头注改「空名或畸形名时无模型侧文件，参数仍按 config 兜底/内置默认逐行标注来源」；tui_page_settings.cpp:397-401 模型行注改「（未设置，无模型侧文件，参数按 config 兜底/内置默认标注来源）」；:654-657 清空提示同口径（去掉「显示内置默认」矛盾表述，未动取值逻辑）
- P3 examples/灵枢/src/ui/tui_page_settings.h:137-154 新增 settings_lines_visible_height / settings_max_scroll 纯函数声明；tui_page_settings.cpp:594-596 可视高度 bounds.height-6 改走 settings_lines_visible_height（= bounds.height-4，注释改准：行块高=内区扣边框-标题行-状态行，仅非参数分区路径）；:526 handle_lines_scroll_key 改走 settings_max_scroll；:894-900 实现
- 测试 tests/ling_shu/test_lingshu_tui_settings.cpp:13-14 覆盖清单补两条；:455-505 新用例 library_readback_status_visible（回读中/回读成功/回读失败: <error> 状态行可见、请求提示被终态覆盖、陈旧终态不遮蔽动作提示、详情栏失败文本 ≠ 未加载）；:514-529 新用例 lines_section_scroll_bounds（可视高 20-4=16、长列表 max_scroll+可视高<=行数底部无空行、旧 -6 口径 2 空行差异钉住、退化高度钳制）
- 手册 docs/开发手册/examples/灵枢/tui.md:284 测试覆盖清单、:331 运行状态行回读状态口径（回读中/回读成功/回读失败与失败可区分）、:372 人工验收预期（三处即时重读后最小靶向编辑）

## 关键决策
（无）

## 验证方式与结果
构建前 Get-CimInstance Win32_Process 确认无活跃 cmake/ninja/make/cl/link/MSBuild；cmake --build build --target test_lingshu_tui_settings --config Debug exit 0（tui_page_library.cpp/tui_page_settings.cpp/test 三 TU 重编）、--target ling_shu exit 0；ctest --test-dir build -C Debug -R lingshu 30/30 100%（Total 15.63s，TUI 三例 test_lingshu_tui/test_lingshu_tui_pages/test_lingshu_tui_settings 均 Passed）；直跑 build/tests/Debug/ling_shu/test_lingshu_tui_settings.exe 13/13 PASSED exit 0（含两个新用例 library_readback_status_visible、lines_section_scroll_bounds）；STANDARDS §3.2 注释禁令 grep 五个改动文件仅 Doxygen /** 开头与 char** 代码字面，无反引号/排版 **/emoji；P2 三处旧文案 grep 已清零（仅 tui_page_library.cpp 未落盘字段与本任务范围外项保留）

## 未完成项
- tui.md §10.3 真实控制台人工验收 5 项未跑（交用户）
- 回读失败的状态行/详情展示为纯逻辑断言，未做后端不可达/401 真实集成验证（归人工验收）

## 遗留风险
- 回读完成 set_status 无条件下发：回读期间若有更晚动作写状态行，时序上以 status_mutex_ 串行的更晚写入为准，极小窗口内终态可能被完成回调覆盖（结果仍可见）
- 状态行回读中合并文本为 base + ' | 回读中...'，窄面板按宽度截断（沿用 draw_single_line 既有截断口径）
- 工作区 HEAD 含伙伴并发改动，本轮只动 T6 四个页面文件 + 测试 + tui.md 三行，CMakeLists 未改（无新文件）

## 下一步建议
交 T8 做全量跨模块验收；tui.md §10.3 人工验收清单交用户
