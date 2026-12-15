# T2-intraop-width-decouple-实现轮

生成时间：2026-11-08T08:02:22.510Z

## 本轮目标
库层解耦「每帧算子内并行宽度」与「在途帧数」：①宽度取物理并行度（32）并把 max_concurrent_frames 缺省与真实在途 3 对齐；②补超订防线（决策前预留 + budget 按在途帧数分摊 + 原子硬门）；③补运行期可观测判据（peak_inflight_blocks / load_effective 聚合 / 按在途分档 load 峰值），同时保持 C1（V1 位级不变）与 C7（只用既有 build 目录）。

## 变更文件
（无）

## 关键决策
（无）

## 验证方式与结果
编译（全部只用既有 build 目录，C7 未触发任何权限/完整性拒绝）：cmake --build "E:\文档\work_space\C++\My_lib\build" --config Release --target {test_intraop_scheduler,test_parallel_inference,test_intra_op_parallel,test_async_parallel,test_async_inference,test_v2_dx12_parallel,bench_inference_v1v2} 全部成功；run_yolov8 单独编译成功（build\bin\Release\yolov8_demo\run_yolov8.exe）。零 error；告警仅既有 C4244（onnx_proto.h:169,178）与 C4240（compute_shader.h:1656,1747），均与本次改动无关，run_yolov8.cpp / bench_inference_v1v2.cpp 本体无新增告警。

单元测试（Release 实跑）：test_intraop_scheduler 9/9 PASSED；test_parallel_inference 9/9；test_intra_op_parallel 5/5；test_async_parallel 9/9；test_async_inference 15/15；test_v2_dx12_parallel 3/3。

bench 实际命令与关键输出（office 图，yolov8n-office-old，同机同期；--frames 60 --latency-frames 60 --rounds 1 --warmup 12 --round-warmup 6 --input-hw 320）：
- 引擎声明宽度：`[BENCH-GRAPH] ... intraop_effective=32`（T2 前为 8）→ 质量门① ✅（= 物理并行度 32）
- C6 真判据：`[BENCH-INTRAOP-FLIGHT] graph=office peak_inflight_blocks=30~31 pool_threads=32 oversubscribed=0`（synthetic 踩坑档：首版 peak=37/oversubscribed=1 → 加硬门后 peak=31/oversubscribed=0，连跑 3 次稳定）→ 质量门② ✅
- load 随在途上升：`load_peak_inflight0=0.00(n=70) inflight1=1.00 inflight2=2.00 inflight3plus=8.00`（单调）✅
- load_effective 聚合（T1 遗留项）：`load_effective_mean=1.00 load_effective_peak=6.00~8.00 load_effective_samples=13996` → 质量门⑦ ✅
- 单帧前向：latency 档 V2 e2e p50=544.403 ms vs V1 564.527 ms（V2 ≤ V1）→ 质量门④ ✅；@640：V2 单帧 2207.7（T2 前）→ 2214.2/2183.4（T2 后），无退化
- intraop 成对档：`intraop_base=1 intraop_wide=32`，两臂都有结果（p50 538.110 vs 542.911，frame_p50_v2_over_base=1.009）→ 质量门⑤ ✅
- real 档吞吐比 V2/V1 = 2.875×（T2 前 2.887×），2.5× 常量未动 → C2 ✅

C1（V1 位级/性能不变）三重证据：
① 代码面：`git diff --name-only -- src/AI/neural_network/inference/inference_engine.cpp src/AI/neural_network/inference/async_inference_engine.cpp` 为空；inference_engine.cpp:517 的 32 路提示原样。
② 机制面：V1 worker 从不注入帧上下文 ⇒ frame_context_inflight()==0 ⇒ 除数 max(1,0)==1 ⇒ 预算式逐字退化为 T2 前形式；test_intraop_scheduler 的 idle 档断言 `inflight_frames==0 ⇒ width_budget==min(threads,hint)` 钉死。
③ 数据面（同机紧邻 A/B，两版 bench 二进制交替跑）：低负载时段 V1 帧 p50 567.200→565.797 ms（−0.25%）、e2e p50 566.927→564.527 ms（−0.42%）；高负载时段 3×3 交替中位数 908.403→876.580 ms（−3.5%）；test_parallel_inference.t9_v1_v2_outputs_memcmp_identical 全绿（V1/V2 输出 memcmp 逐位一致）。@640 旁证：V1 帧 p50 中位数 2317.9→2335.3 ms（+0.75%，但同二进制 run-to-run 噪声 ~14%，故只作旁证）。→ C1 ✅

C2：`git diff -U0 -- tests/ai/neural_network/bench_inference_v1v2.cpp | Select-String ">= 2.5|2.5"` 为空（阈值原样）；测试侧仅替换因公式变化而过期的期望值并新增断言。
C3：diff 无新增 pool.init( 调用；CMakeLists.txt / vcpkg.json 零改动。

【基线对照核实】test_intraop_scheduler 的 three_ops_bit_exact_through_decision_path 与 test_parallel_inference 的 t4_async_parallel_keeps_v2_concurrent 曾失败；用 git stash 回到基线复编后**同样失败**（前者 1 failed、后者 8/9 且 3 连跑 1 次红），确认属改动前既有的时序敏感 flaky；T2 最终版两者均绿。

【test_parallel_inference.cpp 是否依赖 max_concurrent_frames 缺省 4 —— 核查结论】**不依赖**。该文件全部 5 处引擎构造都显式传 Options：`:437`/`:554`/`:681` 为 `Options{4,4,true}` 聚合初始化，`:501-504` 为 opts.max_concurrent_frames=2 + intraop_subtasks=4，`:755-758` 为 4/4/true —— 无一走缺省。走缺省的只有 test_v2_dx12_parallel.cpp:220,328 与 inference_factory.cpp:31，两处均不断言帧上限数值（前者只断言 peak_concurrent ≥2、serial_frames==0）。故改缺省 4→3 不影响任何既有断言，实测全绿。同理 bench 的 `--max-frames` 缺省也改为 3（与其断言无关）。

【未实跑】demo（run_yolov8）是交互式菜单 + 真实相机 + GUI，无法自动驱动，未改造代码使其可跑，检查点不含任何 demo 运行数据。已编译通过（含本轮新增的观测行）。

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
交回父会话/质量轮独立验收。质量轮建议按以下可核验项比对：
(1) 质量门① 引擎声明宽度 = 物理并行度 —— `[BENCH-GRAPH] ... intraop_effective=32`（本机 32），代码 parallel_inference_engine.cpp:222-238；
(2) 质量门② C6 真判据 —— `[BENCH-INTRAOP-FLIGHT] peak_inflight_blocks ≤ pool_threads`（实测 30~31 vs 32，oversubscribed=0），**务必用 synthetic 档复跑一次**（那是暴露过 37 的档），并复核 reserve_inflight_blocks 的 CAS 逻辑（intraop_scheduler.cpp:280-297）与「只收缩不扩张」（:902-908）；
(3) 竞态闭合自证 —— decide 入口⓪结清（:599-604）、⑦决策前预留（:776-820）均在返回前；run 早退分支回收（:884）；配 peak_inflight_blocks 运行期佐证；
(4) 质量门④ V2 单帧 ≤ V1 —— latency 档 e2e p50 544.403 vs 564.527；
(5) 质量门⑤ intraop 成对档两臂都有结果；
(6) 质量门⑥ 手册两份已同步（parallel_inference_engine.md §4.4/§7.4.1-3/§9；intraop_scheduler.md ③预算式/§5.2/§5.2.1/§5.6/§6.1）；
(7) 质量门⑦ load_effective 聚合字段已补（intraop_scheduler.h:271-282）。
重点复核项：(a) 口径差 1 选「含自己」（除 3 而非除 2）的论证是否成立；(b) max(1,inflight) 守住 C1 的三重证据链是否有漏洞（尤其 V1 确实会进 decide_intraop 这一点）；(c) 对方案 §6 T2 ① 字面实现的修正（无条件 fetch_add → 原子硬门）是否应作为偏差台账补记 —— 我未调 note/plan，交父会话裁定。
后续 T3 提醒：inter-op 真投池后倍率会变成「帧数×批内节点数×块数」，本硬门的 cap 只覆盖 intra-op，T3 必须扩展防线。T6 正式验收须在低负载时段跑 200 帧×3 轮并记录机器状态（本轮 @640 噪声达 14%）。
