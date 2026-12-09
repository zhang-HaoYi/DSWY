# T13-pose-attach-final-qa-质量轮

生成时间：2026-12-05T14:57:09.048Z
> 会话：s-4ca658173c

## 本轮目标
T13 全批最终质量轮（只读）：逐门判定 D 三处口径修正、§9.1 小节、README/REPORT、全批回归、交付态、C1–C6，并给出可收尾结论与收尾前必做清单。

## 变更文件
- build/t14_pose_evidence/t13/qa_final/REPORT_T13_FINAL_QA.md — 最终质量轮报告：6 门 PASS/FAIL、证据与行号级发现
- build/t14_pose_evidence/t13/qa_final/qa_final_gate1_t10_pose_prof.log — GATE1 重跑：105b9b343de0834a / ae21d4cf168e96a1 / fc9c06627d04c0bb / failures=0（EXIT=0）
- build/t14_pose_evidence/t13/qa_final/qa_final_gate2_pose_e2e.log — GATE2 4 PASSED，5 个台账 plan_hash 全命中（EXIT=0）
- build/t14_pose_evidence/t13/qa_final/qa_final_gate3_acceptance.log — GATE3 ALL PASSED failures=0，三帧 15335827622202720576（EXIT=0）
- build/t14_pose_evidence/t13/qa_final/qa_final_gate4_parallel.log — GATE4 15/15 PASSED，memcmp_fail=0 max_abs_diff=0.000（EXIT=0，首次即过）
- build/t14_pose_evidence/t13/qa_final/qa_final_arm1_notask.log / arm2_task.log / arm3_office.log — 三臂 plan_hash 105b9b343de0834a / 9e52df37f3bf0049 / 3438dcde6ccf0240；grass_b 两口径逐值命中；n_vetoed 4 vs 2
- build/t14_pose_evidence/t13/qa_final/run_all.ps1 / qa_final_run_all.log — 串行复跑脚本与完成标记

## 关键决策
- 总体裁决：可收尾（yes）——无阻塞性代码/文档语义缺陷，仅清理/复跑与 P3 行号项
- GATE4 本轮首次即 15/15，支持既有「外部/间歇性」定案，维持 P2 挂账而非重开
- 「四门全绿」全仓仅 qa/REPORT_T13B_QA.md:115 一处（T13-B 历史 QA 报告），demo.md/README/REPORT_T13 零命中；判 P3 建议改写，不判阻塞

## 验证方式与结果
四门重跑全绿（GATE4 15/15 首次即过，未复现 P2）；三臂逐值命中；demo.md:118/:335/:466 与源码 exec_plan.h:90-95、multitask.cpp:297-353、postprocess_types.h:104-105 一致；§9.1 要点齐全且无「四门全绿」；README/REPORT 6 文件名 + 5 数字一致且 GATE4 标注为 T13-C 收口 4/4 + P2；MYLIB_T13C_PROBE 源码/exe 双零命中；git HEAD 77c086c5、无暂存。

## 未完成项
- 交付目录多余 exe 未删：build/bin/Release/yolov8_demo/run_yolov8_e2e.exe、run_yolov8_base_audit.exe（只读轮不改）
- 探针残留未删：build/t14_pose_evidence/t13/_probe_write.txt、qa/_wtest2.txt、qa/_t13bqa_probe.txt、qa2/_qa2_probe.txt
- 7 页 anchors 重跑未做（check_anchors.ps1 覆盖 demo.md 等 7 页）
- P3 行号勘误未改：REPORT_T13.md:23 / README.md:71 / t13d_doc_diff.log 的 :413→:464 应为 :466，附加 A :479 应为 :481
- P3：qa/REPORT_T13B_QA.md:115「四门全绿」措辞待改写；§9.1 L374 臂3 证据引用建议补 qa_final_arm3_office.log（C 轮该臂实际 --frames 1）
- GATE1 本轮 [out] write FAILED 因未预建 %TEMP%\t13final\prof；若要求日志无 FAILED 字样需建目录后重跑（位级值已命中，无影响）

## 遗留风险
- 工作树混有其它并行会话未提交改动；本轮只读，任何清理需父会话确认产物归属
- 文档行号整体漂移：§9.1 +53 行使后续锚点偏移，7 页 anchors 必须整批重跑

## 下一步建议
父会话按报告 §7 完成三件收尾：删多余 exe、清探针、7 页 anchors 重跑；顺手修 3 处 P3 行号与 1 处措辞。T13 无阻塞项，可收尾。
