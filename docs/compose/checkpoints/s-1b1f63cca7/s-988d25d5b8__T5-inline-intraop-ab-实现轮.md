# T5-inline-intraop-ab-实现轮

生成时间：2026-11-22T06:59:37.022Z
> 会话：s-988d25d5b8

## 本轮目标
零源码改动，用现有环境变量量化 inline_intraop=true 的 office@640 latency 耗时（同窗 A/B 2 对）与 office37@160 位级状态，判定能否支持翻缺省及决策器判并行。

## 变更文件
- build（仅产物）: cmake --build build --config Release --target test_op_parity_operators 成功；CMake 因 examples/CMakeLists.txt 较新自动重配，多个静态库重链（lib 14:45:49），bench exe 未重建（13:57:44）。
- old/t5_ab_logs/AB_report.md — A/B 与位级综合报告（含口径、数据表、噪声分析、结论门槛）。
- old/t5_ab_logs/runs/ab0_1|ab1_1|ab0_2|ab1_2/{bench.out,cpu.csv,window.txt} — 4 跑原始日志、typeperf 1s CPU、窗口前后 git status SHA256。
- old/t5_ab_logs/bit/out_measure.log|_2|_3.log — T9_MEASURE_INLINE_INTRAOP=1 诊断档 3 次原始输出。
- old/t5_ab_logs/{step0_baseline,exe_timestamps,metrics_table,metrics_ratios,status_now}.txt — 基线与解析中间产物。

## 关键决策
- 不重建 bench exe：保持 T5 OFF 构型 13:57:44，两臂共用同一二进制保证可比性。
- 位级诊断为决定性事实：160 两档逐位一致（0 ULP），故按任务书走 bit_equal=YES 分支；但 640 位级仍未验，列为翻缺省前必补门。
- 不引用绝对秒数跨窗比较；噪声用 V1 臂同跑/跨跑漂移量化。
- 额外重复位级诊断 2 次（共 3 次）以确认 bit_equal=YES 非单次偶然。

## 验证方式与结果
bench：4 跑 exit 0、dropped=0 failed=0、plan_hash 5952f002b21f1ab6 四跑逐字不变、四窗口 git status SHA256 全等（DB28FCDF…）；frame_p50 同窗比 V3-manual 1.0373/1.0358、V3-ONNX 0.9522/0.9967；两档 nodes_inlined 均 210。位级：office37@160 两档均 bit_equal=YES diff=0 max_abs=0 max_ulp=0 nodes_inlined=30，3 次重复一致，13 算子全 PASS，rows=15 cases=89 failed=0，exit 0。收尾：git status 117 行仅新增 old/t5_ab_logs/，无 M 变化，无残留环境变量，无源代码/CMake/文档改动。

## 未完成项
- 640 位级未直接验证（诊断档仅 160）。
- per-op profile / 子任务计数缺失，无法确认 intraop 在 640 是否真正改变执行路径（nodes_inlined 两档相同）。
- 5 帧×1 轮统计功效不足；窗口噪声大（V1 跨跑 57%、同跑 23%），效应 ≤5% 不可分辨。
- bench exe（13:57）与重链后的库（14:45）时间戳不同步，本次未重建 bench。

## 遗留风险
- 后台负载（DSH 会话/WPS/Steam++ 等）与首跑偏冷污染时序，效果可能被噪声淹没或方向误判；已按同窗成对比较缓解。
- 库重链后未重建 bench，若与后续任务日志混用需注明。
- 并行会话继续写 repo 时基线行数会漂移（113→116→117），本任务仅新增 old/t5_ab_logs/。

## 下一步建议
父会话汇总裁定：当前证据不支持翻缺省/不支持「决策器判并行」结论；若继续，需补 (a) 640 位级门 (b) 可重复时序（≥5 轮或更长帧、独占机器）(c) per-op profile。
