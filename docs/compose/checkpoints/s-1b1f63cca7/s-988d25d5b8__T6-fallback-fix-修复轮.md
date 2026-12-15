# T6-fallback-fix-修复轮

生成时间：2026-11-22T11:57:38.330Z
> 会话：s-988d25d5b8

## 本轮目标
修复 test_gpu_parity_fallback 的 [FALLBACK-B] 过期断言（旧断言硬要求 fp16 链上 detect_head 失败/回退），改为「有回退 / 零回退」双分支的事实判据，并同步与事实冲突的文档表述；两档（无 env / MYLIB_V3_GPU_BATCH=1）跑 exit 0。

## 变更文件
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp:363-520 [FALLBACK-B] 断言改双分支：no_fallback(fallback_total==0&&saw_count==0) ⇒ 断言 gpu_nodes==node_count&&cpu_nodes==0&&gpu_plan_fallback==0&&no_gpu_entry==0&&internal_cpu==0&&fp16_nodes==node_count，打印 PASS(no-fallback: fp16 chain consistent)；有回退 ⇒ 保持旧断言（计数≥1、reason 非空、detect_head=#36 在回退列表）。两分支均显式判据+打印，注释写明回退计数覆盖由 LAZY-D4 注入档承担。
- 同文件头部任务说明 b 条、函数头注释改写为双分支；[BATCH-D1] 中「fp16 有已知回退⇒flushes>0 预期」的过期注释/打印改为事实（T6 cbs-fp16 后 fp16 链一致、实测 flushes=0，门仍在 fp32）；未改任何门/判据。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md：§11.5 门表「fp16 档实证计数」→ keys+LAZY-D4 注入；第 2 条改双分支（当前走零回退、实测 37/37、fp16_nodes=37/37）；「仍待办 detect_head #36 根因」标为已由 cbs-fp16 关闭；§11.7③ fp16 批档实测行更新为 gpu_nodes=37/downloads=1/flushes=0/memcmp=0；⑦③ 回退与 flushes 表述按事实更新。
- docs/开发手册/ai/neural_network/v3/parity.md：§12.3 第 2 条改双分支+当前零回退实测（含 LAZY-D4 覆盖）；§12.6 第 4 条补「#36 只在回退分支生效，零回退分支不断言 #36」。

## 关键决策
- 双分支判据以「是否真的发生 GPU 失败/异常回退」分流（fallback_total==0 && saw_count==0 ⇒ 零回退），而不是放宽或删除断言；零回退分支给出更硬的链一致性断言（gpu_nodes/cpu_nodes/fp16_nodes 全等）。
- 回退计数覆盖显式指向 [LAZY-D4] 注入用例，注释中写明其 exc_fb=1/fallback_total=1/memcmp=0，避免「B 档不再覆盖回退计数」被误读为覆盖丢失。
- [BATCH-D1] 只修正过期注释/打印文本，不把 fp16 flush 门打开（任务要求 D1–D4 不动），门仍保留在 fp32。
- 文档只改与事实冲突的表述（detect_head 必回退/已知路径、fp16 批档 flushes=3、#36 根因待办），未改与事实一致的断言口径与验收门。

## 验证方式与结果
复现：旧 exe（19:03:50）exit=2，fp16-A/B 各 1 条硬失败（gpu_nodes=37 cpu_nodes=0 fallback_total=0，detect_head 不在回退列表）⇒ hard_failures=2。修复后串行定向重建 cmake --build build --config Release --target test_gpu_parity_fallback（exe 19:55:43 晚于源码 19:54:55）。①不设 env：exit=0，=== ALL PASSED hard_failures=0 ===；[FALLBACK-B] fp16-A/B 均 PASS(no-fallback: fp16 chain consistent)（gpu_nodes=37/37 cpu_nodes=0 fallback_total=0 fp16_nodes=37/37，plan_hash=bb0067336ec62d80）；LAZY-D1/D2/D3/D4 结论 PASS（D4 exc_fb=1 fallback_total=1 memcmp=0），FALLBACK-A1/A2/C/B 全 PASS；BATCH-D1 fp32+fp16 PASS（fp16 gpu_nodes=37 downloads=1 flushes=0 memcmp=0）。②MYLIB_V3_GPU_BATCH=1：exit=0，ALL PASSED hard_failures=0，B 两轨同为零回退分支 PASS，D1–D4 PASS，plan_hash 同 bb0067336ec62d80。git status 行数 144 与基线一致（Compare-Object 无差异，仅 3 个既有 dirty 文件内容变化，无新增/未跟踪文件）。

## 未完成项
- 真实 GPU 失败/异常回退分支在 office fp16 档已无自然触发路径 ⇒ 该分支（detect_head=#36 硬断言）当前只靠 LAZY-D4 注入覆盖计数；office 场景下的自然回退无回归用例（事实如此，非本修复弱化）。
- gpu_backend.md §11.7 性能表与旧 benchmark 读数未复测（本轮仅按新实测修正计数/回退相关表述，未重跑 bench）。
- 文档改动基于一次实跑取证（fp16-A/B 命名与打印文本）；若后续 cbs/fp16 键集合再变，B 档零回退断言仍按 node_count 自洽，不需要改数字。

## 遗留风险
- 若未来 office 资产节点数或 fp16 键集合变化，零回退分支按 node_count 动态成立；有回退分支的 expect_dh 仍依赖 nodes==37（既有行为，已登记在 parity §12.6 第 4 条）。
- 本轮未重跑 ctest 全量，仅定向用例两档；其它 GPU 用例（parity ops/fp16 等）未触及，但 cbs-fp16 属库侧已存在的改动（非本轮引入）。

## 下一步建议
父会话可复核本检查点与两档日志；若需保留取证，建议将 run 日志（含 [FALLBACK-B] 零回退行、ALL PASSED）归档到 build/tmp_logseg/（本子代理未额外写日志目录）。
