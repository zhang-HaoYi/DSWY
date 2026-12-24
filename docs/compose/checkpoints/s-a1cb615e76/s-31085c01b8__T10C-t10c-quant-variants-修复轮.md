# T10C-t10c-quant-variants-修复轮

生成时间：2026-12-24T08:17:07.907Z
> 会话：s-31085c01b8

## 本轮目标
按质量轮结论修复 P1-1/P1-2/P2-1/P2-2 四项问题，不做顺手优化；定向复跑 ctest 与 test_lingshu_variants.exe。

## 变更文件
- P1-1：search_page_logic.h 新增 detail_status_line 纯函数（优先级 status_ > variants_status_ > readme_status_ > 键位提示），tui_page_model_search.cpp:draw_search_page 状态行改用其渲染，make variants_status_ 失败原因真实可见；新增 DEBUG_TEST detail_status_line_shows_variant_failure；tui.md §11.1 同步状态行优先级（frontend.md:91 原口径已符合）。
- P1-2：model_variants.h 新增 prepare_install_files 顺序单点（filter_install_files + 空清单校验 + narrow_install_variant 全通过后唯一一次发出 resolve 进度），command_router.cpp:do_install 移除 list_repo_files 之前的 emit_download(resolve) 并改调该helper；非法或仓库中不存在变体明确报错且不写 progress；新增 DEBUG_TEST prepare_install_files_no_progress_for_missing_variant；model_scope.md §3 resolve 触发点与 §4 按变体下载口径同步。
- P2-1：以页面实际行为为准统一 Tab 口径——search_page_route_key 对 Tab 返回 pane_next，tui_page_model_search.cpp 移除 Tab 前置截获由分发表统一分发（无变体跳 variants）；同步 tui.md §3.2/§3.3/§6.1/§11.1/§11.4/§11.5 与两页头注释；更新 test_lingshu_variants.cpp 与 test_lingshu_model_search.cpp 的 Tab 断言（Esc/Ctrl/1-5 仍交全局）。
- P2-2：detail_variant_rows 改为 avail>=5 才显示变体区且 cap=min(6, avail-3)，移除 avail==4 兜底 2 行，保证 avail>=5 时 README 至少 3 行；新增 DEBUG_TEST low_height_keeps_readme_minimum_three_rows 覆盖 avail=4..16 边界。
- 同步 test_lingshu_variants.cpp 与 tui.md §9.1 测试清单描述；未触碰 examples/灵枢/ui参考/，未 git add/commit。

## 关键决策
（无）

## 验证方式与结果
构建前查无 cmake/ninja/make/cl/link/MSBuild；build 定向构建 cmake --build build --target test_lingshu_variants test_lingshu_model_search test_ling_shu --config Debug（exit 0）与 cmake --build build --target ling_shu --config Debug（exit 0，command_router.cpp 与 tui_page_model_search.cpp 编译入 ling_shu.exe）；ctest --test-dir build -C Debug -R lingshu --output-on-failure（100% tests passed, 31/31）；build/tests/Debug/ling_shu/test_lingshu_variants.exe 直跑（13 tests ran / 13 PASSED，新增 3 用例）；staged 区为空；C7 include 面与 STANDARDS §3.2 注释禁令复核通过。

## 未完成项
- 真实魔搭网络下的控制台人工验收（T10C 新验收行仍需用户在有网环境执行）。

## 遗留风险
（无）

## 下一步建议
交父会话安排质量轮独立复跑四项修复与定向 ctest。
