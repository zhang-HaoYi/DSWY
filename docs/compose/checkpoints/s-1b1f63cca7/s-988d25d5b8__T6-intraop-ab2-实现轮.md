# T6-intraop-ab2-实现轮

生成时间：2026-11-22T08:20:21.322Z
> 会话：s-988d25d5b8

## 本轮目标
BN 修复后重做 office@640 latency 的 inline_intraop A/B：8 跑交错（i0_1→i1_1→…→i1_4），用同窗成对比值 + INTRAOP-STATS 判定并行是否值得翻缺省/融合；零源码改动。

## 变更文件
- old/t6_ab2_logs/AB2_report.md — 本轮报告：8 跑绝对 p50、4 对帧/e2e 比值（manual 中位 0.681 / ONNX 0.703）、同进程 V3/V1c 双重比、INTRAOP-STATS 前后对比、160 位级/空过说明、判定与风险
- old/t6_ab2_logs/run_ab2.ps1 — 8 跑矩阵脚本（独立 cwd、独立 env、typeperf 1s、每跑前后 git status SHA256、meta.txt）
- old/t6_ab2_logs/runs/<i0_1,i1_1,i0_2,i1_2,i0_3,i1_3,i0_4,i1_4>/{console.log,console.err.log,cpu.csv,meta.txt,status_before.txt,status_after.txt} — 8 跑原始日志（各 64 行 stdout、0 字节 stderr、exit 0）
- old/t6_ab2_logs/runs/{i1_160,i0_160}/ — 160 补测：i=1 decisions=630 parallel_calls=0（grain 418/notW 212），i=0 全 0
- old/t6_ab2_logs/bit160/console.log — T9_MEASURE_INLINE_INTRAOP=1 复跑：两档 bit_equal=YES diff=0 elems=75600 nodes_inlined=30
- old/t6_ab2_logs/status_baseline.txt — 建目录后 git status 快照（123 行，F1571D6D…AD8001）

## 关键决策
- 判定落任务书第一档：同窗 p50 比值中位 0.681/0.703（≤0.90）且 4/4 同向 ⇒ 支持下一步「翻缺省/融合」的实验，但不得直接翻缺省
- BN 修复确实改变了决策器运行时状态：计划/决策次数/kind 计数不变，parallel_calls 192→~700（拒绝 not_worthwhile 由 607→~100）
- 160 位级通过仍是空过（parallel_calls=0），不得写成 intro 位级已验；640 位级仍未验
- 以同窗成对原始比值为主要证据、V3/V1c 双重比为保守辅助；V1 对照在 i=1 组反而慢 2.0% ⇒ 无后半程漂移偏置

## 验证方式与结果
8 跑全部 exit 0、console.err.log 0 字节、dropped=0 failed=0；每跑前后 git status SHA256 恒为 F1571D6D…AD8001（123 行），收尾与开工差只有 ?? old/t6_ab2_logs/，零源码/CMake/文档改动。bench exe mtime 15:52:23 / SHA256 67652445…C3FB，与 t6_bn_logs 的 hash_after/640(15:52:37)、perf/run1(15:56) 同代 ⇒ BN 修复后二进制。CPU 窗口（typeperf 1s）：i=0 组均值 11.0%、i=1 组 11.4%，max ≤32.5%。p50 帧（i0→i1）：i0_1 305.4→i1_1 206.2、i0_2 282.2→238.4、i0_3 289.9→199.4、i0_4 287.5→185.0（V3-manual 比值 0.675/0.845/0.688/0.643，中位 0.681）；V3-ONNX 0.725/0.680/0.638/0.843（中位 0.703）。8/8 同向，最差一对 −15.7%。对照臂漂移：V1 +2.0%、V2 −8.3%、V1(v3cmp) −4.7%。双重比（V3/V1c）manual 0.731 / ONNX 0.767 中位。INTRAOP-STATS：i=1 decisions 恒 882、decisions_by_kind 784/42/56（与修复前逐字相同），parallel_calls 192→680/700/727/735，not_worthwhile 607→66–114，overhead_samples 180→662–716；i=0 四跑 decisions=parallel_calls=0。160 诊断档两档 bit_equal=YES（0 diff），160 bench i=1 parallel_calls=0 ⇒ 仍是空过。

## 未完成项
（无）

## 遗留风险
- 跨进程成对比较、i=1 恒为每对第二个进程；V1c/V2 仍有 −4.7%/−8.3% 窗内漂移（V1 +2.0% 反向），故只做比值结论、不做绝对收益声明
- 每臂每对仅 1 轮 × 5 帧（无同臂重复），4 对一致是最强证据但统计功效有限
- parallel_calls 192→~700 的根因只到观测层：计划/调用结构未变，指向决策器开销/加速比滑窗随 BN 修复变化，未做代码级因果证明
- 640 无位级门；160 位级为并行空过的空过 ⇒ 翻缺省前置条件未满足
- 绝对 p50 已换代（exe 15:52:23），与 t5_* 的绝对数不可直接相减

## 下一步建议
父会话裁定后：若进入「翻缺省/融合」实验线，先补 640 位级门（现有诊断仅 160 且空过）+ --assert 长跑/多轮重复，再做分支灰度或 conv_bn_silu 融合；若裁定改走融合/GPU 驻留，本轮数据记录为由。
