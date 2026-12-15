# T1-v3-ir-registry-质量轮

生成时间：2026-11-13T15:39:40.541Z

## 本轮目标
v3 IR 与注册表契约的 11 项独立验收（不采信实现方/父会话自述，全部实读+实跑取证）

## 变更文件
- t1_v3_logs/qc_anchor_check.ps1 — 新增锚点回核脚本（质量轮唯一允许写入区）
- t1_v3_logs/qc_anchor_check.out — 回核输出 SCALE=78 OK=76 MISMATCH=0 NOTFOUND=2
- t1_v3_logs/qc_emit_hash_run1.txt / qc_emit_hash_run2.txt — 两次独立进程 --emit-hash 实录
- t1_v3_logs/qc_debug_coverage.ps1 — 脚本 bug 排查用调试件（同目录）

## 关键决策
（无）

## 验证方式与结果
逐条结论：(1)改动范围 通过——现 git status 47 行 vs t1_v3_logs/baseline_git_status.txt(19:44:38,早于 T1 源码 20:27) 43 行，净增恰为 docs|include|src|tests 四个 v3/ 目录；20 个既有 M 文件 mtime 全部≤19:13 或属 T1 的两份 CMakeLists；独立重跑 git diff 两份 CMakeLists：各 2 hunk（基线 hunk + 末尾纯追加），63 insertions/0 deletions，既有 target 零改动。(2)IR 表达力 通过——实读 ir.h:26 schema_version、:54 Value、:68 Node（outputs map=多输出端口一等）、:79 Task、:90 Bridge、:99 Ir 六字段齐全。(3)C11 通过——grep v3 include/src 仅 ir.h:10 注释提及 mode/operator_fusion；serialize.cpp 无该字段；test_ir_model.cpp:328 no_mode_fields 断言 dump 无 "operator_fusion"/"\"mode\""。(4)C12 通过——hash.cpp 纯 FNV-1a64；serialize.cpp sorted_by_name 排序/outputs 保序/consumers 去重/无时间戳指针/非有限拒绝；field_change_changes_hash 含 8 类字段改动区分度；独立复跑两次独立进程 test_ir_hash --emit-hash 均 IR_HASH=f522c8c8e5926b07 MATCH。(5)四类拒绝 通过——独立复跑 test_ir_validate exit0 8/8；实跑输出 V3IR2001/3001/4001/6001 各带 (nodes: …)；断言在 test_ir_validate.cpp:158/180/200/222；diagnostics_deterministic:231 断言两次 to_string 全等+四码同报告，输出按 code 升序。(6)注册表 通过——registry.h:75 OperatorDesc 含 schema/ports/shape_fn/layout/backends/block_rule:58/onnx_expand:65/setup:72；FusionRule:99 pattern→replacement+weight_transform+validate；registry.cpp:289 rule_set_version=fnv1a64_hex(snapshot)，snapshot 只记 0/1 存在性无指针时间戳；独立复跑 test_ir_registry exit0 4/4，ruleset A=B 确定性。(7)dump 通过——独立复跑 test_ir_model exit0 5/5，dump_roundtrip:292 断言落盘回读 hash 相等(:323)。(8)v1/v2 通过——ctest -R test_parallel_inference Passed 84.18s 100%；直跑 filter 见 t9_v1_v2_outputs_memcmp_identical [OK]（15 tests PASSED exit0）；bench tp_ratio>=2.5(:1825)/lat_ratio<=1.0(:1831) 存在且文件 mtime 2026-11-08 早于 T1。(9)时序 通过——最新 v3 源码 validate.cpp 22:17:16 < 4 个 exe 22:35:33/40/47/53，lib 22:35:49。(10)手册 部分未通过——脚本修复后 file:line 锚点 MISMATCH=0、NOTFOUND=0（语义抽核 ir.h:26/47/54/68/79/90/99、serialize.cpp:355/369/390、validate.h:21/58、ir.cpp:11/87、validate.cpp:172、registry.cpp:51/64/172/289、registry.h 全部类型行、test_ir_* 全部用例行均实读命中）；但 registry.md TOC 两条内链死锚 #2-类型定义、#3-api-参考（标题带（registry.h）/（…140 起）后缀 slug 不符）→ 内链可达未达。(11)红线 通过——grep v3 include 仅 ir.h:5 注释声明无执行器/DAG/调度；src|tests/v3 对 executor|scheduler|dispatch|intraop|DAGBuilder 零命中；Bridge 为一等结构非隐式。

## 未完成项
- registry.md 两处 TOC 死锚修复（属文档小修，留给修复轮/实现方）
- 4 个 v1 反例锚点语义核对被工具中断未复读（dag_builder.cpp:53/inference_engine.cpp:43/parallel_inference_engine.cpp:76/trainer.cpp:31；路径与行号存在性已由脚本验证，行内容未亲读）
- 锚点计数未按 file:line / 内链两口径分列输出（总量 78，2 个 NOTFOUND 均为 #链接）

## 遗留风险
- PowerShell 逗号运算符优先级高于 + 曾导致锚点脚本假阳性（已修复并复跑确认）
- 任务口径『基线 42 行』与实测 baseline 43 行差 1（baseline 含 t1_v3_logs/ 自身），属口径差异非改动缺陷

## 下一步建议
结论=未通过（唯一问题：registry.md TOC 两死锚）。父会话据此派修复轮改 registry.md 标题或 TOC 链接，再复核内链；其余 10 项可直接采信为通过。
