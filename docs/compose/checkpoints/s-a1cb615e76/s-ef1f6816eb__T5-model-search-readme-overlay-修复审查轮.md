# T5-model-search-readme-overlay-修复审查轮

生成时间：2026-12-23T12:56:19.252Z
> 会话：s-ef1f6816eb

## 本轮目标
一次性复核 T5 修复轮是否闭环：P1 results 面板 i 键三处文档/断言一致且实现零行为改动、P2 tui.md:386 重解析措辞与强制重载一致，并独立复跑构建与 ctest。

## 变更文件
- （只读复核，未改任何代码/文档；唯一写入为本检查点）P1 三处一致已核：search_page_logic.h:16-18 头注「results 有选中时 i 触发下载(install)，未选中时 i（及其余可打印键）交回外壳（数字仍可全局切页）」；tui.md:389 键位行「有选中时 i 触发下载（install，与 detail 同）…results 未选中时的 i 与两面板其余可打印键（含数字 1-5）交回外壳」；tui.md:423 下载回显行「detail 按 Enter 或 i；results 面板有选中时按 i（无选中时 i 交回外壳，不触发下载）」；test_lingshu_model_search.cpp:238-240 新断言 route_key('i', results, true)->install（实际直跑 19/19 含该断言）
- 实现零行为改动的证据（该文件为 untracked，git diff 为空，改用行号位移比对质量轮引用）：质量轮引 dispatch 在 search_page_logic.h:333-336，现为 :334-337，内容逐字同（key==kSearchKeyInstall && has_selection -> install，无面板守卫）；位移 +1 恰等于头注 1 行拆成 17-18 两行；tui_page_model_search.cpp 质量轮引 :441-444 force 重载与 :213/:245 set_markdown 现完全同位无位移
- P2 已核：tui.md:386 现为「详情加载时 set_markdown 重解析，Enter 强制重载即使内容相同也重解析」，与 tui_page_model_search.cpp:441-443（activate_result -> load_detail(..., true)）→ :208 force 判定 → :213/:245 set_markdown 一致
- 断言侧口径核对：test:231-233 '5'+results->pass、:235-237 detail+i+选中->install、:241-243 results+i+未选中->pass、:244-246 query+i->edit_query 与头注/手册三处口径互洽

## 关键决策
（无）

## 验证方式与结果
构建前 Get-CimInstance Win32_Process 无活跃 cmake/ninja/make/cl/link/MSBuild → build 工具 cmake --build build --config Debug --target test_lingshu_model_search test_lingshu_tui_settings test_lingshu_tui_server_chat ling_shu exit 0,ctest --test-dir build -C Debug -R lingshu → 100% tests passed, 0 failed out of 30（Total 15.12s），test_lingshu_model_search/test_lingshu_tui/test_lingshu_tui_pages 均 Passed,直跑 build/tests/Debug/ling_shu/test_lingshu_model_search.exe → 19 tests ran / PASSED 19 / EXIT=0,grep 证据：tui_page_model_search.cpp 中 /api/task 仅出现在注释（:14/:15/:252），0 处调用；lingshu_tui.cpp:141 tui_overlay_should_poll 开关门控、:144 先落时间戳再 I/O（覆盖层开停轮询未被修复破坏）

## 未完成项
- tui.md §11.4 八项真实控制台人工验收未跑（归用户）
- readme 缓存无过期失效入口（§11.2 已知限制，本轮不处理）

## 遗留风险
- 修复轮代码文件均 untracked，无法用 git diff 独立证明“零行为改动”，只能靠质量轮引用行号位移 + 内容逐字比对，证据强度次于 diff
- 覆盖层轮询同步执行最坏卡一帧约 5s（实现轮已记录，未处理）

## 下一步建议
交 T8 最终质量轮统一验收；§11.4 人工验收清单交用户
