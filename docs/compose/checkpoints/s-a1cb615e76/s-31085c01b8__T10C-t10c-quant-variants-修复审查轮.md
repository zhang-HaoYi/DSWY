# T10C-t10c-quant-variants-修复审查轮

生成时间：2026-12-24T08:25:47.788Z
> 会话：s-31085c01b8

## 本轮目标
回读源码原文独立复核质量轮 P1-1/P1-2/P2-1/P2-2 四项是否全部闭环，独立定向构建与 ctest 复跑，并核对规范与并行路径边界。

## 变更文件
（无）

## 关键决策
- 结论：通过。P1-1/P1-2/P2-1/P2-2 四项均已在源码、测试与手册三侧闭环，定向构建与独立复跑 ctest 通过（31/31）。
- P1-1：search_page_logic.h:522-537 detail_status_line 按 status_ > variants_status_ > readme_status_ > 默认键位提示决策；tui_page_model_search.cpp:530-533 draw_search_page 状态行实际调用该函数渲染，load_variants(:315/:323/:327/:332) 写入的失败原因真实可见，不被 readme_status_ 遮盖；test_lingshu_variants.cpp:343-362 detail_status_line_shows_variant_failure 钉住失败原因与优先级；tui.md:398 与 frontend.md:91 口径一致。
- P1-2：model_variants.h:242-272 prepare_install_files 顺序为 filter_install_files -> 空清单校验 -> narrow_install_variant -> 唯一一次 progress(resolve)；command_router.cpp:699-702 在 list_repo_files(:692) 成功后调用该 helper，删除了原先 :684-694 提前 emit_download(resolve)；不存在或非法变体返回 false 且不写 progress；test_lingshu_variants.cpp:386-431 prepare_install_files_no_progress_for_missing_variant 钉住不存在变体 0 次 progress、合法变体 1 次 resolve；仅 repo_id 原调用在成功路径逐分支等价（同一过滤/报错文案/单次同参 resolve/fetch/verify 循环），错误分支按 model_scope.md:55 新口径改为清单校验通过后才写 resolve。
- P2-1：search_page_logic.h:386-389 search_page_route_key 对 Tab 返回 pane_next，Esc(:382-385)/Ctrl 码页与鼠标折键(:378-381)/数字 1-5 返回 pass；tui_page_model_search.cpp:676-741 search_page_key 无 Tab 前置截获，经分发表统一分发 pane_next -> advance_pane(:92-102，无变体跳过 variants)；tui.md:101/116/186/276/401/441/455 与两页头注释 tui_page_model_search.cpp:21-22 口径一致；test_lingshu_variants.cpp:261-274 与 test_lingshu_model_search.cpp:187-190 断言同步。
- P2-2：search_page_logic.h:541-552 detail_variant_rows 在 avail>=5 时 cap=min(6, avail-3)，avail<5 返回 0，avail>=5 时 README 至少留 3 行；test_lingshu_variants.cpp:364-384 low_height_keeps_readme_minimum_three_rows 覆盖 avail=4..9 与 16 边界并钉住 avail==5 恰留 3 行。
- 独立复跑观测到 test_lingshu_task_api 的 rolling_retention 偶发失败（两次 30/31，单跑 12/12，第三次 31/31）；该文件与 examples/灵枢/src/task 均未被 T10C 修改，根因是 tests/ling_shu/test_lingshu_task_api.cpp:166-203 与 task_registry.cpp:164-198 既有的 a/b 完成顺序竞态，非 T10C 回归。

## 验证方式与结果
构建前 Get-Process 查无 cmake/ninja/make/cl/link/MSBuild；定向 build cmake --build build --target test_lingshu_variants test_lingshu_model_search test_ling_shu ling_shu --config Debug exit 0。,ctest --test-dir build -C Debug -R lingshu --output-on-failure：第三轮 100% tests passed, 31/31；test_lingshu_variants 与 test_lingshu_model_search、test_lingshu_tui_pages、test_lingshu_tui_settings 均绿；build/tests/Debug/ling_shu/test_lingshu_variants.exe 直跑 13/13 PASSED。前两轮 30/31 的唯一失败为既有 flaky test_lingshu_task_api.rolling_retention，单跑与直跑 12/12 通过。,STANDARDS §3.2 注释禁令扫描 7 个 T10C 相关 .h/.cpp（豁免 Doxygen 开行）0 违规；C7 include 面仅 UI/Terminal/** 与本例自有头，无 Window/declarative；C9 命名与 tests/ling_shu/CMakeLists.txt:721-728 CTest 注册及 tui.md §9.1 测试清单齐备。,examples/灵枢/ui参考/ 9 PNG 完整；修复窗口（16:05 之后）仅改动 8 个 T10C 文件，未触碰根 README/CHANGELOG/CONTEXT、ui参考及用户并行路径；T10A/T10B 文件 mtime 停留在 15:19-15:29 无回退；暂存区为空、本代理未 git add/commit（审查期间 HEAD 由外部并行任务从 71f0abf0 推进至 940a3bd2 docs(message)，与本任务无关）。

## 未完成项
- 真实魔搭网络下的控制台人工验收（T10C 新验收行仍需用户在有网环境执行）。

## 遗留风险
- test_lingshu_task_api.rolling_retention 既有线程完成顺序竞态会在全量 ctest 中偶发 30/31，易被误判为新回归。
- 量化标签与变体清单缓存无过期/失效入口，属 T10C 既定已知限制。

## 下一步建议
交父会话按通过结案；如追求零 flake，可另立任务修复既有的 test_lingshu_task_api.rolling_retention 完成顺序竞态（非 T10C 范围）。
