# T5-intraop-stats-probe-实现轮

生成时间：2026-11-22T07:16:53.769Z
> 会话：s-988d25d5b8

## 本轮目标
补上决策器视角：inline_intraop=1 时 decide_intraop 是否被调用、判了什么、拒绝原因，四跑快矩阵取证（640/160 × intraop=1/0），判定「没被叫到」还是「全被拒」还是「并行过但无收益」。

## 变更文件
- tests/ai/neural_network/bench_inference_v1v2.cpp — append-only 新增 namespace intraop_probe（stats_enabled/print_delta，启动 prefix [INTRAOP-STATS] 两行）+ run_v3_tiers CPU 每轮两次快照（V3-manual 前 / V3-ONNX 后）打印增量；env 门控 MYLIB_V3_INTRAOP_STATS=1，未设时零输出
- old/t5_stats_logs/run_probe.ps1 — 四跑矩阵脚本（pwsh、$PSScriptRoot 取路径、每次独立 cwd、单次设 env）
- old/t5_stats_logs/runs/r1..r5/ — console.log/meta.txt 取证产物
- old/t5_stats_logs/stats_report.md — 分析与判定

## 关键决策
- 快照法：V1 轮之后、V3-manual 之前取 probe_pre，V3-ONNX 结束取 after，求差 ⇒ 只覆盖 V3 两臂，无需 reset（不污染滑窗学习状态）
- peak_* 打印「增量 + 绝对值」双列，避免 delta=0 被误读为「没并行过」；真判据用 parallel_calls/rejected_calls
- 不设 env 时零输出，既有 stdout 逐字不变（用 r5 对照跑验证）

## 验证方式与结果
构建 bench_inference_v1v2 成功（0 error，仅既有 onnx_proto C4244 警告）。四跑 exit=0：640 intraop=0 → decisions=0/parallel=0；640 intraop=1 → decisions=882/parallel_calls=192(21.8%)/rejected=690（not_worthwhile 607 其中 conv2d 554；grain 83 其中 conv2d 41+concat 42）；160 intraop=1 → decisions=630/parallel=0/rejected=630（grain 458=conv 388+pool 30+concat 40；not_worthwhile 172=conv2d）；160 intraop=0 → 0/0。decisions=parallel+rejected 与 decisions_by_kind 求和均精确成立，rej_sum==reject_flat_sum 一致。不设 env 的对照跑（r5）无 INTRAOP-STATS 行、行数/结构与 r3 去掉该两行后一致（62 行）。git status 117→118 行（只多 old/t5_stats_logs/），bench 文件 4 处删除为既有 T3 改动非本轮引入。

## 未完成项
- 640 与 160 的时序读数来自不同进程，不能作为 A/B 收益结论（需同窗交错多轮才有效）
- intraop_sched_stats 不按 kind 拆 parallel_calls ⇒ 无法说明哪类算子的并行成功了（观测缺口，需新增字段，本轮未授权）
- peak_blocks/peak_inflight 被同进程 V1/V2 档推到 32/31 与 18/17，V3 区间增量恒 0 ⇒ 该字段本轮不可归因

## 遗留风险
- peak_* 字段本轮不可归因（进程级峰值被前置档位污染）
- 640/160 时序为跨进程读数，噪声底 ≥11.9%，不可作收益结论
- 160 用 --input-hw 160 的 office 图，与上轮 office37@160 位级档不同图，位级结论不可搬运

## 下一步建议
父会话若要继续：640 已证明「并行确实跑过（192 次）但端到端无收益」⇒ 下一步换 c2f 块内核/内存面（缩放、带宽、派发收割开销），可加 per-kind parallel_calls 观测缺口（新增字段属新授权）。160 已证明全被拒（grain/not_worthwhile）⇒ 要收益须动最小块工作量/块粒度，不要改接线。时序表不要当收益结论（同进程 V1 漂移 +11.9%，噪声底大于差值）。
