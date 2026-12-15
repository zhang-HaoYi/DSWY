# T2-intraop-width-decouple-质量轮

生成时间：2026-11-08T14:53:06.703Z

## 本轮目标
只读复核 T2 修复轮的 4 条缺陷修复是否真闭环、有无越界，并判定能否放行 T8 continuation

## 变更文件
- 本轮【只读审查】，未修改仓库任何文件、未 git add/commit、未改任何既有检查点（唯一写入即本检查点文件本身，位于临时检查点目录、非仓库路径）
- src/AI/neural_network/core/intraop_scheduler.cpp:255 add_inflight_blocks（判定为死代码）
- src/AI/neural_network/core/intraop_scheduler.cpp:281-300 reserve_inflight_blocks（CAS 硬门，cap=threads-1）
- src/AI/neural_network/core/intraop_scheduler.cpp:302-342 sub_inflight_blocks（CAS 钳位 + #ifndef NDEBUG assert）
- src/AI/neural_network/core/intraop_scheduler.cpp:357-365 t_reserved_blocks / take_pending_reservation
- src/AI/neural_network/core/intraop_scheduler.cpp:636-640 decide_intraop 入口 ⓪ 结清预留
- src/AI/neural_network/core/intraop_scheduler.cpp:429-455 note_locked 的 load_effective 独立滑窗与分档
- src/AI/neural_network/core/intraop_scheduler.cpp:667-684 ②a in_pool_task / ②b nominal_width_context
- src/AI/neural_network/core/intraop_scheduler.cpp:702-738 ③ 预算段（:735 budget /= inflight_div 原样保留）
- src/AI/neural_network/core/intraop_scheduler.cpp:762-811 ④grain / ⑤探针与加速比闸门 / ⑥收益闸门
- src/AI/neural_network/core/intraop_scheduler.cpp:813-857 ⑦ 决策前预留 + 硬门（cap 在 :839）
- src/AI/neural_network/core/intraop_scheduler.cpp:874-889 早退回收 :884
- src/AI/neural_network/core/intraop_scheduler.cpp:936-944 P1-1 回收点（pending/keep/surplus + :940/:944 两次 sub）
- src/AI/neural_network/core/intraop_scheduler.cpp:1013-1040 get_intraop_sched_stats 新增字段输出
- src/AI/neural_network/core/intraop_scheduler.cpp:1042-1081 reset_intraop_sched_stats（实际清什么）
- include/AI/neural_network/core/intraop_scheduler.h:244-298 struct intraop_sched_stats；:257-266 peak_inflight_blocks 文档；:280-282 load_effective_*
- include/AI/neural_network/inference/parallel_inference_engine.h:66-85 Options / :88-109 Stats
- tests/ai/neural_network/bench_inference_v1v2.cpp:144-164 BenchArgs 缺省（max_frames 4→3）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1260-1311 run_intraop_tier（:1289 reset + n_val 同源推导）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1373-1495 INTRAOP-SCHED / FLIGHT 两行（:1441 cap_inflight、:1445-1460 判据 lambda 与 selftest、:1465 乘积列）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1674 图循环 / :1700 tier 循环（判定 P2-1 书面理由错误的依据）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1825 tp_ratio >= 2.5 / :1831 lat_ratio <= 1.0（C2 原样核对）
- tests/ai/neural_network/test_intraop_scheduler.cpp:146-163 expect_budget 镜像式；:454-537 三条 budget 断言改写
- examples/yolov8_demo/run_yolov8.cpp:959-977 函数头注释（P2-4③）；:1031-1044 kWindowSize/load push 锚点；:1057-1080 超订指示器改 cap + 非结构性证据
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md:215-284 §5.2.1（:228-236 旧时序标注、:250-256 表格、:258-264 P1-1 根因）；:344-358 §5.6 判读纪律与数字；:400-435 §6.1 flaky 改口；:507-548 §6.6/§6.7 新增
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md:328-331 分档数字；:381-420 §7.4.4；:427-438 §9 实现位置表
- src/.../core/intraop_parallel.cpp:89-185 run_intraop_blocks（池内退化顺序，确认无改动）
- src/.../operators/conv2d_operator.cpp:347-399 三算子调用面（确认无改动）
- cmake/Platform.cmake:126,143,160 与 build/tests/ai/neural_network/*.vcxproj 的 PreprocessorDefinitions（确认 Release=NDEBUG）
- runtime::thread_pool 侧：仅经 pool_threads()/core_threads()/is_initialized() 读取，thread_pool.cpp/hpp 零 diff（未改线程池）

## 关键决策
- ① P1-1 已闭环：keep=min(pending,dispatched)、surplus=pending-keep ⇒ keep+surplus≡pending 对任意 pending≥0 恒等；四分支（pending>dispatched / == / < / ==0）逐一验算，净回收均≡pending，且 sub(surplus) 置于派发前不构成新竞态（读到的是即将提交的需求量，方向保守）；下溢不可能（sub(surplus) 后仍欠 keep）。
- ② P1-2 判据侧已闭环：bench:1445-1447 判据 lambda 用 cap_inflight(=pool_threads-1)，:1458-1460 的 selftest 代入**同一条 lambda** 而非另写逻辑，故自证有效；实测 selftest_new=1 / selftest_old=0。但补的「非结构性证据」在 intraop 档结构性退化：peak_concurrent_frames 实测恒 1 ⇒ demand_frames_x_blocks≡peak_blocks、demand_vs_pool≡peak_blocks/32，仍是结构量；要看真证据须 --tiers real 或 demo。
- ③ P2-1 功能闭环但书面理由有事实错误：实测 decisions=576 恰等于单档 run 的决策数 ⇒ reset 生效；inflight2 由 16.00 变 0.00(n=0)、3+ 档同。但 bench:1276-1282 称「本档是 tiers 循环最后一档、不损害后续档」与代码矛盾——bench 是**图外层(:1674)/tier 内层(:1700)**，intraop 之后还有下一图的 real/zero/latency；且 reset 实际还清了 speedup_attempts/closed_probe（不止三滑窗+计数）。功能无害（warmup 吸收），但理由与「只清三滑窗」的说法不准确。
- ④ P2-4 未闭环：数字面已达标（两处统一为 0.00/1.00/0.00(n=0)/0.00(n=0)，与我实跑一致），§9 的 reserve/⑦/cap/⓪/:884/:936-944/:302-342/③:735 锚点也全对；但有新错且部分是本轮**新写错**的锚点：parallel_inference_engine.md:427(Options 实为 66-85、Stats 88-109)、run_yolov8.cpp:972(结构体实为 244-298)、:975/:1046(load_effective_* 实为 280-282)、bench:1414(:802 实为 :839)、intraop_scheduler.md:235(:819-854 应为 813-854，与同文件 :253 自相矛盾)。
- ⑤ 无越界：intraop_scheduler.cpp:735 的 budget /= inflight_div 原样保留；闸门公平性策略（全局 all-or-nothing 预留、cap=threads-1）未动；C2 的 bench:1825 tp_ratio>=2.5 与 :1831 lat_ratio<=1.0 原样（git diff -U0 中这两个数值零命中，唯一命中是一行注释文本）；git diff --name-only 为基线那 10 个文件、无增删；inference_engine.cpp / async_inference_engine.cpp 零 diff；库层无 T8 内容（无 try_take_latest、V2 分支无裸帧 submit_frame、无 continuation、未两次 init 池）。
- ⑥ 实现者偏离质量轮字面改法（只写 sub(keep) → 收敛为 keep+surplus≡pending）**必要且正确**：只写 sub(keep) 会让 pending>dispatched 的 surplus 永久泄漏，导致 current_load() 永久抬高、budget 永久压低（「跑一阵后莫名不再并行」），与 t_reserved_blocks 要防的症状同源 ⇒ 是质量轮原改法本身有缺陷，应予肯定、不回退。父会话的初步认可经我独立验算成立。
- ⑦ 结论：**有条件通过，放行 T8 continuation**。理由：致命项 P1-1、P1-2 判据、P2-1 功能三项均已实证闭环且无越界；剩余全属文档锚点与措辞，而 T8 会重写 intraop_scheduler 与引擎节点推进、这些行号届时本就要重算。残留 8 条作为 T8 手册收口的强制清单。
- ⑧ 方法学判定：实现者声称的 test_parallel_inference 9/9 与 test_intra_op_parallel 5/5 是在**旧二进制**（15:52/15:54）上取得，早于 intraop_scheduler.cpp 的最后改动（19:41）⇒ 不含 P1-1 修复。我重建后复跑，仍绿，故回归门现已真绿——这是本次审查替实现者补上的验证漏洞。

## 验证方式与结果
【P1-1 验收命令实跑复现】MYLIB_INTRAOP=0 build/tests/Release/neural_network/bench_inference_v1v2.exe --graphs synthetic --tiers intraop --frames 30 --latency-frames 30 --rounds 1 --warmup 12 --round-warmup 6 --input-hw 320 ⇒ [BENCH-INTRAOP-SCHED] decisions=576 parallel_calls=0 rejected_degraded=576 rej_env=576 peak_blocks=32 load_mean=1.00 load_instant=0 load_samples=576；[BENCH-INTRAOP-FLIGHT] peak_inflight_blocks=0 pool_threads=32 cap_inflight=31 oversubscribed=0 oversubscribed_vs_threads=0 selftest_new_at_cap_plus1=1 selftest_old_at_cap_plus1=0。与实现者声明的 load_instant −24304→0、load_mean 0.00→1.00、peak_inflight_blocks=0、samples=576 逐项一致 ⇒ 复现成功，非引用其自述。

【正常模式不回归】--graphs office --tiers intraop --input-hw 320（--frames 30）⇒ peak_inflight_blocks=24 cap_inflight=31 oversubscribed=0 peak_blocks=25 load_instant=0。注：我只跑出 24，跑不出实现者声明的 30（它用 --frames 60）；能证「未超订」，不能逐值证「与修复前 30~31 一致」。

【P2-1 跨档污染修复复核】--graphs synthetic --tiers real,zero,latency,intraop（同参数）⇒ decisions=576（恰等于单档 run 的决策数 ⇒ reset 生效）、inflight1=1.00(n=576)、inflight2=0.00(n=0)、inflight3plus=0.00(n=0)、load_peak_inflight0=0.00(n=0)、load_effective_samples=576。旧污染值 16.00 已消失 ⇒ 复现成功。

【P1-2 指示器自证】两次实跑均得 selftest_new_at_cap_plus1=1 / selftest_old_at_cap_plus1=0，且 oversubscribed=0 与 peak≤cap 自洽；判据 lambda（bench:1445-1447）与 selftest（:1458-1460）读码确认共用同一条表达式。

【编译】cmake --build "E:\文档\work_space\C++\My_lib\build" --config Release --target test_parallel_inference test_intra_op_parallel test_intraop_scheduler bench_inference_v1v2 run_yolov8 ⇒ 5 个目标全部成功（run_yolov8 单独补跑一次亦成功），零 error；告警仅既有 C4244(onnx_proto.h) 与 C4240(compute_shader.h)，与本轮无关。

【单测 — 全部在重建后的二进制上复跑】test_intraop_scheduler 9/9 PASSED；test_parallel_inference 9/9 PASSED；test_intra_op_parallel 5/5 PASSED；均 exit=0。

【C1 最强证据】test_parallel_inference.t9_v1_v2_outputs_memcmp_identical 绿：memcmp_fail=0 elems=204800 max_abs_diff=0.000 decisions=4 parallel_calls=3。

【C2 核对】git diff -U0 -- tests/ai/neural_network/bench_inference_v1v2.cpp | Select-String "2.5|lat_ratio|tp_ratio" ⇒ 仅命中一行注释文本；bench:1825 与 :1831 的实际阈值原样。

【越界核对】git diff --name-only ⇒ 基线 10 个文件无增删；git diff --name-only -- inference_engine.cpp async_inference_engine.cpp ⇒ 空；Select-String "budget /= inflight_div" ⇒ intraop_scheduler.cpp:735 命中（原样）。

【NDEBUG 确认】cmake/Platform.cmake:126,143,160 与 build 下生成的 vcxproj PreprocessorDefinitions 的 Release 条目均含 NDEBUG ⇒ Release 下 assert 被编译掉、只剩钳位。

## 未完成项
- ① add_inflight_blocks（intraop_scheduler.cpp:255）已是死代码（全仓零调用），且其注释 :252-253 称「预留点有两处…② run 派发前补差额」与现状矛盾（run 侧只回收、从不累加）⇒ 应删除或标注废弃。
- ② 「决策前预留 + 执行期补差额共同维护」这句在 4 处不成立：intraop_scheduler.h:257、bench_inference_v1v2.cpp:1410、run_yolov8.cpp:1059、intraop_scheduler.md:355 ⇒ 应统一改为「决策前预留、执行期只回收不扩张」。
- ③ intraop_scheduler.md:355 仍写 C6 真判据为「≤ pool_threads()」，与 intraop_scheduler.h:261 的「⚠ 不要用 pool_threads」直接矛盾 ⇒ P1-2 的文档面未闭环，应改为 ≤ cap(=pool_threads−1)。
- ④ P2-1 书面理由有事实错误：bench:1276-1282 称「本档是 tiers 循环最后一档、不损害后续档」，实际是图外层(:1674)/tier 内层(:1700)，intraop 之后还有下一图的 real/zero/latency；且 reset 实际还清 speedup_attempts/closed_probe（不止三滑窗+计数）⇒ 应改写为「牺牲后续档的跨档学习（由 warmup 吸收）」。
- ⑤ P1-2 的「非结构性证据」在被打印的那一档结构性退化：intraop 档 peak_concurrent_frames 实测恒 1 ⇒ demand_frames_x_blocks≡peak_blocks、demand_vs_pool≡peak_blocks/32（bench:1429-1432 说明 + :1465 乘积）⇒ 应在注释写明该列在本档退化为 peak_blocks，或只在 real 档打印。
- ⑥ 本轮新写错的锚点（逐个已对码）：parallel_inference_engine.md:427 的 Options :64-80 / Stats :78-100 → 实为 66-85 / 88-109；run_yolov8.cpp:972 的 intraop_scheduler.h:244-294 → 实为 244-298；run_yolov8.cpp:975 与 :1046 的 :272-278 → load_effective_* 实为 280-282；bench:1414 的 :802 → cap 实在 :839；intraop_scheduler.md:235 的 :819-854 → 应为 813-854（同文件 :253 正确，两处自相矛盾）。
- ⑦ Release(NDEBUG) 下 assert 被编译掉，真实记账失衡只剩静默钳位 ⇒ 发布构建无任何可观测信号，峰值被系统性记低（观察面偏乐观）。建议在 intraop_sched_stats 增 uint64_t sub_clamped_events 计数。
- ⑧ reset_intraop_sched_stats（:1079 直接 g_inflight_blocks.store(0) 并清 t_reserved_blocks）与在飞预留交叠时必然下溢；bench 在档首排干后调用是安全约定而非保证 ⇒ 应在头文件 :302 注释点明「必须在无在飞预留时调用」。
- 附：单次 9/9 不构成 flaky 稳定性证据——three_ops_bit_exact_through_decision_path 已被质量轮证明为 ≈21% 失败率的既有 flaky（手册 :424-435 已如实登记「待 T6 复核」，口径正确）。

## 遗留风险
- ① 上述 unfinished 的 8 条须作为 T8 手册收口的**强制清单**，不得以「T2 已放行」为由跳过；其中③（md:355 与 h:261 矛盾）与②④属文档自相矛盾，若不修会在 T8 写手册时被当作现行规格继承。
- ② T8 会重写 intraop_scheduler 与引擎节点推进，行号届时本就要重算；建议 T8 收口时**用脚本核对每个 file:line 而非手写**——T1→T2 已连续两轮出现行号漂移（本轮又新增 5 处错锚点）。
- ③ 无逐轮提交（工作区为累积 T2 diff），越界结论基于代码现值 + 检查点自述，属「局部无法逐轮证实」；若需严格归因，须由父会话在 T8 开工前打一次基线 commit。
- ④ 性能数字均在本机不空闲状态下取得（用户已告知），本轮只做功能性判据（load_instant 是否为 0、指示器能否报警、跨档是否污染），全部不依赖性能；实现者所报 office@320 peak=30 我未能逐值复现（跑出 24，帧数不同），引用它时须带命令与帧数。
- ⑤ 若 T8 之后 sub_inflight_blocks 的钳位在 Release 继续静默，T8 的大改造一旦引入记账失衡将无法在发布构建中被发现，只能靠 debug 构建；⑦ 的建议应在 T8 落地。

## 下一步建议
T2 有条件通过；进入 T8 S1（conv2d 全链路），第一步必须先统计「独立 DAG 节点的 conv2d」个数，≤3 个则停下报告
