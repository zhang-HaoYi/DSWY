# T5-t5-fix-修复轮

生成时间：2026-12-23T12:25:43.446Z
> 会话：s-ef1f6816eb

## 本轮目标
修复质量轮问题：P1 results 面板 i 键文档/实现矛盾（父裁定保留现行为，改文档+补断言）、P2 tui.md:386 重解析措辞过强

## 变更文件
- search_page_logic.h:16-18 头注键位口径改为与实现一致：results 面板有选中时 i 触发下载（install），未选中时 i（及其余可打印键）交回外壳（数字仍可全局切页）
- tui.md §11.1 键位行（:389）同步：results 面板补「有选中时 i 触发下载（install，与 detail 同）」，尾部改为「results 未选中时的 i 与两面板其余可打印键交回外壳」；detail 行维持 Enter 或 i 下载
- tui.md §11.4 下载回显行（:423）同步：操作列改为「detail 面板按 Enter 或 i；results 面板有选中时按 i（无选中时 i 交回外壳，不触发下载）」
- tui.md §11.1 详情行（:386，P2）措辞改准：「内容变化才 set_markdown 重解析」→「详情加载时 set_markdown 重解析，Enter 强制重载即使内容相同也重解析」（对应 tui_page_model_search.cpp:441-444 force=true -> :213/:245）
- tests/ling_shu/test_lingshu_model_search.cpp:238-240 新增断言 route_key('i', results, true) -> install；:234 注释「有选中时在 results/detail 都触发下载」经核对与断言一致（results+false 仍 pass、query 仍 edit_query）

## 关键决策
（无）

## 验证方式与结果
构建前 Get-CimInstance 确认无活跃 cmake/ninja/make/cl/link/MSBuild；cmake --build build --config Debug --target test_lingshu_model_search ling_shu exit 0；ctest --test-dir build -C Debug -R lingshu -> 30/30 100% Passed（test_lingshu_tui / test_lingshu_tui_pages / test_lingshu_model_search 三例全过）；test_lingshu_model_search.exe 直跑 19/19 PASSED（新增断言含在键位分发用例内，用例数仍 19，断言数 +1）；三处编辑后即时重读核验：search_page_logic.h:16-18、tui.md:386/:389/:423、test:234-246

## 未完成项
- tui.md §11.4 八项真实控制台人工验收未跑，归用户（质量轮遗留）
- 搜索页「加载」动作归 T6；readme 缓存无过期失效入口（§11.2 已知限制）

## 遗留风险
- 共享文件 tui.md 本次编辑前均已即时重读、old_string 带足上下文；若伙伴并行改动同段仍需构建前复核
- 覆盖层轮询同步执行最坏卡一帧约 5s（实现轮已记录，未在本轮处理）

## 下一步建议
进入 T8 最终质量轮；人工验收清单交用户
