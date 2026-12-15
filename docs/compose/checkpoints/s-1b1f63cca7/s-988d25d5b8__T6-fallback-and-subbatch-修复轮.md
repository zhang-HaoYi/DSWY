# T6-fallback-and-subbatch-修复轮

生成时间：2026-11-22T12:04:36.239Z
> 会话：s-988d25d5b8

## 本轮目标
按质量轮要求修正两处「报告/文档口径」：T6 子批 REPORT 的清洁窗标签与数字；v3 两份手册 §11.5/§12.3 的「零回退分支」列举由 4 项补全为代码实际断言的 6 项（含测试注释）。不改代码/缺省/CMake。

## 变更文件
- old/t6_subbatch/REPORT.md：摘要与 §3 的清洁窗标签改为「同进程 V1(CPU) p50<400 ms 过滤（含 B 窗样本 k2_1b/k4_1b）」，补窗口判定说明；§3.1 表头改「清洁窗（V1<400）」，无批中位 189.5→189.35（4 清洁跑 (188.05+190.649)/2）；脚注改为 V1<400 口径并注明 K4 六跑 min p50=179.9、ONNX min=180.5、无 <170 样本、26 跑 flushes 全 0；§3.2 比值 0.95–1.04×→约 0.95–1.11（C 窗成对最高 1.14）、中位 0.96/0.98、无一致收益；K4 不可复现条目补 179.9/180.5 证据。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md §11.5 第 2 条：零回退分支改为分流条件 fallback_total==0 && saw_count==0，断言按代码列 6 项（gpu_nodes==node_count、cpu_nodes==0、gpu_plan_fallback==0、no_gpu_entry==0、internal_cpu==0、fp16_nodes==node_count）。
- docs/开发手册/ai/neural_network/v3/parity.md §12.3 第 2 条：同上，6 项列举与代码断言逐项对齐。
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp：仅两处注释（文件头 b 项与 FALLBACK-B 双分支注释）由 4 项补为 6 项；断言代码未改。

## 关键决策
- 清洁窗口径统一为 V1<400 ms 过滤，而非整机 CPU 15–17%；在 §3 窗口说明、表头、脚注、§3.2 四处一致化。
- 189.35 取 4 个清洁跑 p50 的中位（旧 189.5 是均值），与表头「中位」一致；K2/K4 中位仍 182.5/184.9。
- 文档零回退列举严格按代码 chain_ok 的 6 项写，fallback_total==0 只在分流条件中保留，不列为断言项。

## 验证方式与结果
数字复核：用 k_table_raw.csv 按 v1<400 过滤复算，chunk0/2/4 各 4 跑中位 189.3495/182.5475/184.8755（比值 0.96/0.98），chunk8 2 跑中位 345.11，chunk16 0 跑，K4 p50m min=179.939、p50o min=180.488，26 跑 flush 全 0；与 REPORT 新数字一致。文档核对：test_gpu_parity_fallback.cpp 的 chain_ok 断言恰为 6 项（gpu_nodes==node_count、cpu_nodes==0、gpu_plan_fallback==0、no_gpu_entry_nodes==0、gpu_internal_cpu_nodes==0、fp16_nodes==node_count），两份手册列举逐项一致；分支①与当前实测输出引文未改。文件哈希：REPORT DF5D852F…、gpu_backend F7D2DBF6…、parity 74C7961D…、test 5FCD5E6D…；git status 仍 146 行（无新增 dirty/untracked），HEAD 仍 82e522c1；四个文件均为纯 LF（与改前一致）。

## 未完成项
（无）

## 遗留风险
- §7 仍写「跨 3 窗口 0.95–1.29×」，与 §3.2 新范围 0.95–1.11 口径不同（前者含全部 26 跑配对，后者为清洁窗），属既有文本未动；若质量轮要求统一需再裁定。
- test_gpu_parity_fallback.cpp 头部注释改动仅注释，无编译影响，未复跑；代码断言未动故行为不变。

## 下一步建议
交回父会话：微修轮仅改口径，未改代码；负结论/默认关判定与数据表原始行保留。若质量轮复验通过，T6 可收口。
