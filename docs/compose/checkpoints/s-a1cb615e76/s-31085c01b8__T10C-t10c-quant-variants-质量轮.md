# T10C-t10c-quant-variants-质量轮

生成时间：2026-12-24T08:08:16.721Z
> 会话：s-31085c01b8

## 本轮目标
独立回读源码与手册原文，核对 T10C 量化变体 6 项质量门，定向重建并独立复跑 ctest lingshu 与 test_lingshu_variants.exe；不修改代码、不 git add/commit。

## 变更文件
（无）

## 关键决策
- 结论：未通过（4 项具体问题，其中 P1 两项为功能/文档口径不符，P2 两项为键位文档自相矛盾与低高度边界口径偏差）。
- 已核实通过项：门1 后端 variants 真实调用 list_repo_files + variants_from_files、llama 字面量守卫成立、%TEMP%/lingshu/variants 复用 search_cache_read/write 命中 0 网络、失败明确 error，既有 6 命令与 search 响应形状未变（git diff 核对）；门2 do_install 仅 repo_id 逐分支等价、narrow_install_variant 收窄且非法路径先形态校验、task_registry normalize_task_key 按 cmd+全 args 用 0x1f 分隔自然区分变体；门3 详情列信息行与 README 之间绘制 Download Options（含人读大小与 >/[选中] 标记）、按 repo_id 缓存、llama 分支不显示、v/[/]/↑↓/PgUp/PgDn/Home/End/Esc/Ctrl/1-5 与 T10A 鼠标口径一致、install_command_args 下发 {target[,variant_path]}、搜索页零 /api/task 轮询且回显下载已开始…Ctrl+D；门4 10 个 DEBUG_TEST 真实覆盖并注册 CTest 且挂 test_ling_shu、55 处相对链接与锚点零死链；门5 STANDARDS §3.2 注释禁令 6 源文件 0 违规、C7 仅 UI/Terminal/** 无 Window/declarative、C9 命名与测试手册齐备、ui参考 9 PNG 完整、暂存区为空且根 README/CHANGELOG/CONTEXT 未触碰；门6 构建前查无 cmake/ninja/make/cl/link/MSBuild，定向构建 exit 0，ctest -C Debug -R lingshu 31/31 全绿，test_lingshu_variants.exe 直跑 10/10。

## 验证方式与结果
独立复跑：build 工具定向构建 cmake --build build --target test_lingshu_variants test_ling_shu --config Debug（exit 0）；ctest --test-dir build -C Debug -R lingshu --output-on-failure（100% tests passed, 31/31）；build/tests/Debug/ling_shu/test_lingshu_variants.exe（10 tests ran / 10 PASSED）。与实现轮声称 31/31、10/10 一致。

## 未完成项
- P1-1 变体清单失败提示为死字段：examples/灵枢/src/ui/tui_page_model_search.cpp:70 定义 variants_status_，:302/:315/:323/:327/:332/:357 写入，却在 draw_search_page 的 :530-536 状态行只使用 status_ 与 readme_status_，从不渲染 variants_status_；违反 docs/开发手册/examples/灵枢/frontend.md:91「code!=0 只把 error 写进状态行」与 docs/开发手册/examples/灵枢/tui.md:458「搜索页状态行展示「变体清单获取失败：<原因>」」。
- P1-2 不存在的 variant_path 仍产生进度上报：examples/灵枢/src/commands/command_router.cpp:684-694 在进入 list_repo_files(:706) 与 narrow_install_variant(:722-725) 之前即 emit_download(resolve)，因此仓库中不存在该变体时任务记录仍写入 download progress（phase=resolve）；违反 docs/开发手册/examples/灵枢/commands.md:26「非法或仓库中不存在明确报错且不进入下载/进度上报」、docs/开发手册/examples/灵枢/model_scope.md:73、docs/开发手册/examples/灵枢/tui.md:457 及实现轮检查点第 34 行「不会产生下载与进度文件」的声称（非法形态校验 :611-614 在 emit 之前，故仅「不存在」分支命中）。
- P2-1 Tab 键位文档自相矛盾且与页面实现不一致：examples/灵枢/src/ui/tui_page_model_search.cpp:686-690 在 search_page_key 内截获 Tab 并 advance_pane 循环四个子面板（无变体时跳过 variants），与 docs/开发手册/examples/灵枢/tui.md:401 一致；但 tui.md:441「数字键 1-5、Esc、Tab、Ctrl 码页仍归全局」与 tui.md:455「Esc/Tab/Ctrl 码页/鼠标折键/数字 1-5 恒交回外壳」声称 Tab 交回外壳。纯函数 search_page_logic.h:381-384 与测试 test_lingshu_variants.cpp:260 对 Tab 返回 pass，与页面实际消费分裂；需统一文档口径（按 §11.1 与代码修 §11.4/§11.5，或修正页面/分发表）。
- P2-2 低高度下 README 保底行数与手册不符：examples/灵枢/src/ui/search_page_logic.h:511-525 detail_variant_rows 在 detail_markdown_rect.height == 4 时 cap=1 触发 :521-523 兜底为 2 行，扣除后 README 仅剩 2 行；违反 docs/开发手册/examples/灵枢/tui.md:454「至少给 README 留 3 行」（avail>=5 时满足，仅 avail==4 边界命中）。

## 遗留风险
- 本质量轮未做真实魔搭网络下的控制台人工验收（T10C 新验收行需用户在有网环境执行）。
- 仓库内存在其他并发任务的未提交改动；本轮仅只读复核 T10C 13 个文件，未触碰用户并行路径。

## 下一步建议
交父会话决定修复轮：优先修 P1-1（渲染 variants_status_ 或同步降级文档口径）与 P1-2（把 resolve 进度上报移到变体校验之后），再消除 P2-1/P2-2 文档与边界口径偏差，修复后重跑定向 ctest。
