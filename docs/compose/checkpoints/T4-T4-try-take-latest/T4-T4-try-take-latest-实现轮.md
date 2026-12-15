# T4-T4-try-take-latest-实现轮

生成时间：2026-11-12T13:37:50.066Z

## 本轮目标
在 AsyncParallelEngine 新增非保序取最新出口 try_take_latest()（保序出口 try/wait_take_result 语义零改动），demo V2 分支改用该出口消除慢帧压帧，手册记录两出口语义差异与选择建议，并给出「值不值」量化评估。

## 变更文件
- src/AI/neural_network/inference/async_parallel_engine.cpp：新增 try_take_latest()（回扫 in_flight_ 取 seq 最大且 done 的帧，出表后把该 seq 记入 skipped_seq_ 并立刻 release_locked_()；无 done 时退回保序通道 take_locked_）；release_locked_ 的越序条件扩为 dropped_seq_ || skipped_seq_；stats() 新增 taken_latest；文件头注释补两出口说明；新增 #include <iterator>
- include/AI/neural_network/inference/async_parallel_engine.h：新增公有 try_take_latest() 声明（含语义差异与选择建议注释）、Stats::taken_latest 字段、私有 skipped_seq_ 集合、stat_taken_latest_ 计数；release_locked_ 注释补 skipped；文件头两出口说明
- examples/yolov8_demo/run_yolov8.cpp：DemoAsyncLayer::try_take_result 的 V2 分支改为「① try_take_result() 排干保序通道 ② while try_take_latest() 取最新 ③ 按 seq 最大选显示帧」，note_take_ 每帧各记一次（T1 计数口径不变）；V2 启动日志与 V2 退出统计行加 taken_latest；V1 分支与 V1 窗口打印行零改动；另修正 9 处因本轮行号漂移失效的同文件/库文件锚点注释
- tests/ai/neural_network/test_async_parallel.cpp：新增 3 个用例——latest_exit_not_blocked_by_slow_head(:944) 压帧复现+两出口交付时刻对比、latest_take_frees_admission_slots_during_head_stall(:1016) 停滞期准入对比、latest_skips_keep_ordered_delivery_alive(:1081) 跳号后保序推进不死等；新增 poll_until/ms_since/enter_three_gated 辅助
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md：新增 §10（压帧结构条件、语义差异表、不变量、已知边界、选择建议、demo 接入与回归用例）；同步 §3 API 表、§4.2、§4.4（taken_latest）、§5 实现位置表全表重跑回填、§7 边界、目录与日期；脚本回核 86 个 :NNN 锚点
- t4_impl_logs/：run1..run5.log + run_final.log（7 次全绿）与 T4_eval_and_gates.md（值不值评估 + 质量门逐条证据）

## 关键决策
（无）

## 验证方式与结果
构建：定向 mylib_ai_neural_network / test_async_parallel / run_yolov8 全部成功（另额外定向 bench_inference_v1v2 成功，证明既有调用方可编译）；无全量构建、无 --clean-first。测试：新鲜 exe（21:08:09 晚于全部源码）连跑 7 次，13/13 用例全绿（10 既有 + 3 新增），exit=0，耗时 5.8~6.5s/次；[DIAG] 压帧窗口 590.3~599.5ms（慢帧 600ms 装置，保序交 seq2 @606~614ms vs 取最新 @14.6~15.9ms）；停滞期突发 3 帧保序准入 0 / 取最新准入 3（7/7 一致）；跳号后 delivered=5 taken_latest=2 in_flight=0。C1：inference_engine.cpp / async_inference_engine.cpp 零 diff，未碰 Conv2dOperator::forward。C2：bench 1825 行 `tp_ratio >= 2.5`、1831 行 `lat_ratio <= 1.0` 原样。C3：本轮 diff 无 pool.init/find_package/vcpkg，仅新增标准库头 <iterator>。C4：手册 §10 落盘且 86 个 file:line 用脚本回核源码实际行（944/1016/1081 为测试文件行号，单独核对）。demo：只构建 run_yolov8，未实跑，未声称任何 demo 运行数值。

## 未完成项
- demo 实跑对比（交互菜单+真实相机+OpenCV GUI，本环境无法自动执行）——只交付代码改动与 run_yolov8 构建验证
- demo 侧「最新 ms 不再跳到秒级」的运行数值取证，需人工跑 demo 或交质量轮决定取证方式
- skipped_seq_ 长期增长的硬上界（前缀裁剪）：无实测增长证据，按手册 §10.4 记录为已知边界，未实现

## 遗留风险
- 「值不值」评估的 demo 量级是由代码事实+既有单帧锚点推导的估计，非 demo 实测（本环境无法跑 demo）；若质量轮要求实测需人工介入
- 压帧窗口数字来自 600ms/0ms 的合成装置，真实负载的慢帧比例未知，实际改善可能落在估计区间的低端（稳态≈0）
- 13 用例而非门禁文字的 10 用例（新增 3 个），质量轮须按 13 判读，避免误判为用例数异常
- skipped_seq_ 在「队头永不完成+持续取最新」下无硬上界（手册 §10.4 已记），极端场景内存缓慢增长
- 本轮额外构建了 bench_inference_v1v2（超出任务列举的三个 target），属定向构建无全量风险，但需在报告中明示
- 工作区仍有 33 项他人（T1/T2/T8/A3/T3）未提交改动，本轮未做任何 git 写操作（无 add/commit/checkout/restore/reset/stash）

## 下一步建议
质量轮复核：① 逐条复核本报告的 9 条质量门（重点：保序出口行为不变的 7 连绿、死锁门、手册 file:line 脚本回核、V1 行零改动、C1/C2/C3）；② 独立判定「值不值」结论（本轮建议保留，稳态吞吐贡献 0.000×、感知延迟改善数十 ms~秒级、停滞期准入 0→3 为例外取证）是否交用户裁决回退；③ 决定 demo 实跑取证方式（人工/跳过）。父会话可据 t4_impl_logs/T4_eval_and_gates.md 直接复核。
