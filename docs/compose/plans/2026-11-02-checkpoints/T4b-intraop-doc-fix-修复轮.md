# T4b-intraop-doc-fix-修复轮

生成时间：2026-11-02T15:22:17.367Z

## 本轮目标
只改文档修掉质量轮 E 面的 3 项不通过 + 1 项建议：intraop_parallel.md API 表行号、三篇算子性能表「日期+机器负载+禁跨窗口（R12）」口径、三篇「已知限制（待 T4c）」交接标注、pooling 接线区间收敛到并行分支实际范围。

## 变更文件
- docs/开发手册/ai/neural_network/core/intraop_parallel.md:21 → get/reset 位置 `:98 / :101` → `:105 / :106`（实测 intraop_parallel.h:105 / :106）
- docs/开发手册/ai/neural_network/core/intraop_parallel.md:22 → intraop_env_enabled 位置 `:104` → `:109`（实测 intraop_parallel.h:109）
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md:325-339 → 实测块补「采样日期 2026-11-02、机器负载约 8~11%」，表头「采样时刻」→「采样日期 + 时刻」，7 行时刻补成 `2026-11-02 HH:MM:SS`，表前加 R12 口径引用块
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md:348-356 → 新增「已知限制（待 T4c）」段：@160 净退步 2.7~5.9%、静态阈值落点 conv2d.cpp:116 256 列 / pooling.cpp:650 2048 元素 / concat.cpp:55 16384 元素、T4c 线程池薄封装+负载滑窗决策器（不复用 bitmap_manager）、对照基线 0.989/0.990/0.950/0.565
- docs/开发手册/ai/neural_network/operators/pooling_operator.md:303 → 接线区间 `:802-861` / `:1431-1491` → `:802-834` / `:1431-1462`（实测并行分支止于 run_intraop_blocks 调用末行）
- docs/开发手册/ai/neural_network/operators/pooling_operator.md:326-347 → 实测块补采样日期与机器负载、表头改「采样日期 + 时刻」+ 两行补全日期、加 R12 口径引用块、新增「已知限制（待 T4c）」段
- docs/开发手册/ai/neural_network/operators/concat_operator.md:234-247 → 实测块补采样日期与机器负载、加 R12 口径引用块、新增「已知限制（待 T4c）」段（concat 无独立表，指针到 conv2d §5.7）

## 关键决策
- 行号一律以本轮自己 read/grep 的实测值为准，不照抄质量轮数字：intraop_parallel.h 的 get/reset/env 实测 105/106/109 与质量轮一致
- 性能表口径用引用块一行声明（R12），避免与表格并列渲染错位
- 三篇「已知限制」各自锚定本算子的静态阈值落点与 file:line，同时把三个阈值数值与 T4c 目标、对照基线写全
- concat 无独立性能表，日期/负载以正文句 + 指针到 conv2d §5.7 承载，不新造表（避免复制整帧读数造成跨文档口径漂移）

## 验证方式与结果
行号复核实测：grep include/AI/neural_network/core/intraop_parallel.h → 44/52/62/80/91/105/106/109（表内 :44/:52/:80/:91 原本即正确）；grep pooling_operator.cpp → 626 T4b 段首、650 kPoolMinElemsPerBlock、727 pooling_row_block、802-834 MaxPool 并行分支、1431-1462 AvgPool 并行分支；grep conv2d_operator.cpp → 116 256 列、136 conv_col_slice、332-377 接线、342-343 min_units/choose、370 run_intraop_blocks；grep concat_operator.cpp → 55 16384、228-263 接线、260 run_intraop_blocks；parallel_inference_engine.cpp:315 = intraop_subtask_scope（conv2d 文档引用成立）。git diff --stat 显示本轮仅 4 个 md 有改动（其余 rhi/plans 为既有其它会话改动，未触碰）；无新增标题，README 索引无需改。

## 未完成项
- concat_operator.md:211-212 的接线区间 `:228-266` 实际并行分支止于 :263，:264-266 是单线程回退段的注释引子（比 pooling 那处更轻，未落进循环体）——未改，留待父会话裁定是否一并收敛
- intraop_parallel.cpp:116-127 的池内退化区间实际 if 块为 116-126（:127 已是 get_pool），四篇文档同口径沿用质量轮记录的 116-127，未改

## 遗留风险
- 机器负载 8~11% 取自 T4b 检查点记录，本轮无法独立复测；若父会话要更严谨可再核一遍检查点原文
- concat :228-266 与 intraop_parallel.cpp:116-127 两处轻微越界（各 2~3 行、越界内容为注释/下一条语句），未在质量轮问题清单内，未改以保持「只修指出的问题」纪律

## 下一步建议
父会话复核 4 个 md 的 diff 后可直接进 T5（文档 E 面 3 项不通过 + 1 项建议已全部整改）；若要求 concat :228-266 一并收敛到 :228-263，可在下次文档轮带入。
