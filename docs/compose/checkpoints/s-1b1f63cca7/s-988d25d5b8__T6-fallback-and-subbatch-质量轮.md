# T6-fallback-and-subbatch-质量轮

生成时间：2026-11-22T12:02:42.193Z
> 会话：s-988d25d5b8

## 本轮目标
只读复核 fallback-fix（[FALLBACK-B] 双分支、六项零回退断言、两档测试、文档）与 gpu-subbatch（batch_chunk、[BATCH-D2]、K 表/清洁窗、K=4 157–168 可复现性、缺省零变化、改动面、当前测试 exit）。

## 变更文件
- （无）只读轮：未改文件、未构建；独立重跑 build/tests/Release/neural_network/test_gpu_parity_fallback.exe（mtime 2026-11-22 19:55:43）两档（无 env / MYLIB_V3_GPU_BATCH=1），并从 old/t6_subbatch/k_table_raw.csv 与 26 跑 console/cpu.csv 复算。

## 关键决策
- fallback-fix：PASS（双分支/六项断言/两档 exit 0；仅轻文档补全）。
- gpu-subbatch：PASS（实现正确、[BATCH-D2] 位级、缺省零变化、K≤4 无一致收益且 K≥8 回退成立）；报告 K 表需按 189.35/0.95–1.11 口径修正。

## 验证方式与结果
fallback-fix：双分支真实落地（no_fallback = fallback_total==0 && saw_count==0）；零回退分支代码六项全断言（gpu_nodes==node_count、cpu_nodes==0、gpu_plan_fallback==0、no_gpu_entry==0、internal_cpu==0、fp16_nodes==node_count），有回退保留计数≥1+reason 非空+detect_head=#36，两分支均显式打印 PASS/FAIL，无静默路径；其它门未放宽（BATCH-D1 fp16 仍不设 flush 门，BATCH-D2/LAZY 未动）。独立重跑两档均 exit=0 / ALL PASSED hard_failures=0；[FALLBACK-B] fp16-A/B = gpu_nodes=37/37、cpu_nodes=0、fallback_total=0、fp16_nodes=37/37 => PASS(no-fallback)；LAZY-D4 exc_fb=1/fallback_total=1/memcmp=0；plan_hash=bb0067336ec62d80。文档 §11.5/§12.3/§12.6/§11.7③ 与两档实测一致，但 §11.5/§12.3 的零回退列举只列 4 项（含 fallback_total guard），未列 gpu_plan_fallback/no_gpu_entry/internal_cpu，代码为 6 项（轻文档补全）。自然回退路径缺失已在修复轮未完成项登记（office fp16 当前无自然回退，计数覆盖由 LAZY-D4 注入承担）。gpu-subbatch：[BATCH-D2] PASS：K=2/4/8 memcmp=0，calls=submits=19/10/5=ceil(37/K)，flushes=0，downloads=1，gpu_nodes=37；独立重跑同样 PASS。缺省 off 臂与 M1 一致（downloads=10/deferred=360/lazy_mirror=0/batch_calls=0，batch_chunk=0）；BATCH-D1 整帧批仍 PASS（fp32 on 1/1/0；fp16 现 37/1/0，系 cbs-fp16 改动，非子批）。K 表按 V1<400 过滤复算：off 中位 189.35（报告 189.5，差 0.15ms）、K2 182.55（0.96）、K4 184.88（0.98）、K8 345.11（1.82）、K16 405.26（2.14，四跑无 V1<400 清洁样本，只作方向）；显存 478–483/521–527/546–551/581–588/638–639 MB 与报告一致；26 跑 flushes 全 0，calls/submits 19/10/5/3。清洁窗判定：V1<400 过滤可复算，但 K4 中位含 B 窗 k4_1b（CPU 22.7%/max43.4%）且 K2 含 k2_1b（21.0/40.7），并非纯 C 窗（15–17%）；K4 单跑 0.950–1.039，K2 0.945–1.110，C 窗成对 0.957/1.065 与 0.976/1.138 ⇒ 报告“0.95–1.04×”过窄，应改为“约 0.95–1.11、中位 0.96/0.98；无一致收益”。K=4 的 157–168ms 不可复现成立：26 跑中 K4 共 6 跑 min p50 179.9（ONNX min 180.5），无一 <170；且旧探针方法与本轮不同，不能当验收。改动面：子批自身只 gpu_executor.h/.cpp + test_gpu_parity_fallback（D2/env 清除）+ bench 追加 batch_chunk= + old/t6_subbatch；无 CMake/文档改动；其余 dirty 属 cbs-fp16/外部会话，非本批。当前 test_gpu_parity_fallback 两档 exit 0（subbatch 报告里的 exit=2 是 fallback-fix 前状态，已被本轮修复闭环）。

## 未完成项
- fallback-fix 轻文档：gpu_backend §11.5 与 parity §12.3 零回退断言只列 4 项，建议补 gpu_plan_fallback/no_gpu_entry/internal_cpu 到 6 项（代码已全）。
- gpu-subbatch 报告口径必修：『清洁窗口』改为『V1<400 过滤（含 B/C 窗）』；无批中位 189.5→189.35；0.95–1.04×→约 0.95–1.11（中位 0.96/0.98），否则 K2 的 1.11 与 C 窗 1.14 无出处。
- gpu-subbatch 手册未登记 M3（gpu_backend §11.7 仍只写 M2 的 K=4 探索性）；K=1 无独立用例（代码 <2 归 0）；K16 无清洁窗；64MB 驱逐假设未验。
- 自然回退路径仍无 office 自然触发用例（LAZY-D4 注入覆盖计数）；K=4 旧探针原始日志仍缺。

## 遗留风险
- K 表中位是 V1<400 过滤后的 B+C 混合窗，不是单一清洁窗；0.95–1.04 的精确区间不可复算。
- K16 无 V1<400 清洁样本，2.14× 只作方向。
- 子批 K=4 159–168ms 未复现（最低 179.9）；旧探针方法与新实现不同，不能据此否定旧读数，只能说不作验收。
- 测试入口清除 BATCH/BATCH_CHUNK env 后，env 覆盖语义无法在该 exe 内验证（隔离取舍）。
- fallback-fix 的 #36 硬断言仍依赖 nodes==37（资产变化时按 §12.6 静默放宽），零回退分支不依赖。

## 下一步建议
父会话可收口：fallback-fix 已 PASS；gpu-subbatch 实现/位级 PASS，负结论成立，仅需下一文档轮修报告口径并决定是否把 M3 子批结论写入手册。缺省保持 batch_kernels=false / batch_chunk=0。
