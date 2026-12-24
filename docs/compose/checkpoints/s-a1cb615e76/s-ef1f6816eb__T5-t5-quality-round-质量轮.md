# T5-t5-quality-round-质量轮

生成时间：2026-12-23T12:14:05.451Z
> 会话：s-ef1f6816eb

## 本轮目标
独立审查 T5（Model Search 页 + README 双级缓存 + 下载覆盖层 + markdown_renderer 中文修复）：只读比对源码/手册/测试并独立复跑构建与 ctest，不复用实现轮证据

## 变更文件
- 只读审查：读 STANDARDS.md、方案 C1-C12 与 T5 段（含 2026-12-23 新裁定）、实现轮检查点；逐项核对 tui_page_model_search.cpp / search_page_logic.h / readme_cache.{h,cpp} / lingshu_tui_pages.{h,cpp} / lingshu_tui.cpp / markdown_renderer.h / test_lingshu_model_search.cpp / tui.md §2.2 §4 §6.1 §9.1 §11 / markdown_renderer.md / examples 灵枢 README
- grep 证据：tui_page_model_search.cpp 全文无 forward_task、无 GET /api/task 轮询（仅注释提及）；T5 源 include 只有 UI/Terminal/**、标准库与本例自有头（search_page_logic.h 含 parser/json 属纪律头），无 Window/declarative；无 LINGSHU_BUILD_UI 条件编译（仅注释）；T5 注释无反引号/**排版/emoji
- 覆盖层核对：tui_overlay_route_key Ctrl+C 恒 ignore、Ctrl+D 开合、Esc 关闭、其余键 consume；tui_overlay_should_poll 仅打开且 >=10s 放行、关闭恒 false、-1 视为从未轮询；handle_key 打开即置过期时间戳（下一帧即轮）；主循环 poll_download_overlay 先落时间戳再 ctl_usable/forward_task，开时按键独占、鼠标不透传（lingshu_tui.cpp:130-176, 206-245）；tui_overlay_lines 解析 running_models 与 tasks 的 state/download/build（percent>=0 才显示，未知总量 -1 由 download_percent 返回 -1 跳过）+ truncate_utf8 行截断
- README 双级缓存核对：readme_resolved 持久 config/model/<owner>/<name>/README.md -> %TEMP%/lingshu/readme/<key>.md -> 网络回写两级，命中任一层 fetcher 0 次；readme_supported 字面量 llama 判否；readme_persistent_file 复用 T1 model_readme_file（STANDARDS §8 反哺）
- 发现问题（未通过依据）：results 面板选中状态下按 i 的行为与文档矛盾——search_page_logic.h:333-336 无面板守卫直接 install，而头注 search_page_logic.h:17 与 tui.md:389（§11.1 键位行）都写成「i 或其余可打印键交回外壳」；test_lingshu_model_search.cpp:239 只钉了 results+i+未选中 -> pass，选中分支既无文档也无断言
- 次要观察：tui.md:386（§11.1 详情行）写「内容变化才 set_markdown 重解析」，实际 Enter 强制重载也会重解析（tui_page_model_search.cpp:441-444 -> 213/245），措辞略过强；SearchEntry/SearchPageData 公共字段无尾下划线与 §1.1 字面不符，但与同模块既有结构（frontend_protocol.h task_view、search_cache.h SearchCacheResult）一致，判为沿用既有惯例不计问题
- 共享文件核查：examples/灵枢/CMakeLists.txt 只新增 readme_cache.h/.cpp、search_page_logic.h、tui_page_model_search.cpp 四行；tests/ling_shu/CMakeLists.txt 尾部整块追加 T5 目标块（含 add_dependencies），未改既有行；tui.md 的 T5 改动为 §2.2 覆盖层 5 行 API、§4 轮询注、§6.1 三行键位、§9.1 测试行、§11 整章，均为追加；tui.md 相对链接全部存在
- 独立复跑（构建前 Get-CimInstance 确认 cmake/MSBuild/cl/link 退净）：cmake --build build --config Debug --target test_lingshu_model_search / ling_shu / test_lingshu_tui / test_lingshu_tui_pages / test_terminal_new_controls / test_canvas_diff 全部 exit 0

## 关键决策
（无）

## 验证方式与结果
ctest --test-dir build -C Debug -R lingshu --output-on-failure -> 30/30 100% Passed（含 test_lingshu_tui、test_lingshu_tui_pages、test_lingshu_model_search 三例全 Passed）；ctest -R 'test_terminal_new_controls|test_canvas_diff|test_lingshu_model_search' -> 3/3 Passed（markdown 专项）；test_lingshu_model_search.exe 直跑 19/19 PASSED（逐用例 OK）；ctest -R 'test_terminal|test_canvas' -> 9 Passed，3 Not Run 为已知 2026-08-22 LNK2019 历史遗留（spinner/list_view/tree_view），非本任务；tui.md 全部相对链接 Test-Path 校验通过；STANDARDS 注释禁令扫描（反引号/**排版/emoji）T5 触碰文件无违规

## 未完成项
- results 面板 i 键的文档与实现矛盾待修（改头注+tui.md §11.1 键位行，或给代码加 detail 面板守卫并补 results+i+选中断言）
- tui.md:386 「内容变化才重解析」措辞与 Enter 强制重载行为对齐
- tui.md §11.4 八项真实控制台人工验收（搜索/中文渲染/双级缓存断网/llama 无 readme/下载回显/覆盖层开停轮询/覆盖层下退出/过小窗口）未跑，归用户
- 搜索页「加载」动作按方案分工归 T6；readme 缓存无过期失效入口（已记录 §11.2 已知限制）

## 遗留风险
- 覆盖层轮询在主循环内同步执行，单次 GET 读超时 5000ms，打开覆盖层最坏卡一帧约 5s（10s 节流内仅一次），实现轮已记录
- 并行 T6/T7 构建争用：本轮两次遇到活跃 cmake/MSBuild/cl，均按纪律等退净后再构建
- markdown_renderer.h 为库级共享头，行为变化（按码点绘制 + 行级裁剪）影响全部 Terminal markdown 使用方；既有 test_terminal_new_controls / test_canvas_diff 与新增回归均 Passed

## 下一步建议
修复 results 面板 i 键文档/实现矛盾（含补断言）后重跑 test_lingshu_model_search 与 ctest -R lingshu；人工验收清单交用户；随后进入 T8 最终质量轮
