# T13-pose-attach-c-qa-质量轮

生成时间：2026-12-05T14:48:17.992Z
> 会话：s-4ca658173c

## 本轮目标
只读独立验收 T13-C：C-1 fail-fast / C-2 det 子集兜底 / C-3 static 收口 / C-4 测试 / C1-C2 位级四门 / C3 库侧只加不改 / C5·C4 审计，并对 GATE4 test_parallel_inference 9/15 失败做独立归因裁决。

## 变更文件
- build/t14_pose_evidence/t13/qa_c/REPORT_T13C_QA.md — 质量轮报告（GATE4 裁决证据链 + 逐门 PASS/FAIL + 问题清单）
- build/t14_pose_evidence/t13/qa_c/qa_c_gates_c1_c2.txt — t10_pose_prof/test_pose_e2e/test_v3_acceptance/test_multitask_head_spec/test_postprocess_decode 串行复跑全文
- build/t14_pose_evidence/t13/qa_c/qa_c_run_pi{,2,3}.log — GATE4 三次独立复跑（均 15/15 PASSED）
- build/t14_pose_evidence/t13/qa_c/qa_c_arm{1,2,3}_*.log、qa_c_demo_env.txt — 三臂演示独立复跑（位级值全部复现）

## 关键决策
- GATE4 记 PASS（不可复现的外部/环境性失败，非本轮引入），同时挂账该测试 V1/V2 逐位断言在重负载下不稳，建议 T13 收尾后单独立项加固
- C-1 判定函数不校验 kpt_shape[1]、不要求 num_classes>0/head_node 非空与 head_spec_from_pose 的启动/运行期分工一致，理由成立
- 实现者探针证据判"构造复现"可接受但不完全替代自然复现，建议后续以真实坏 IR 样本补一条

## 验证方式与结果
GATE4 判 PASS（外部/间歇，非本轮）：test_parallel_inference.vcxproj Release AdditionalDependencies 与 CMakeLists.txt:520-539 均无 v3 库/头；V1/V2 源码 mtime 11-11/11-12 未动；同一 exe（22:32:02）我连跑 3 次 15/15 PASSED（memcmp_fail=0、max_abs_diff=0、elems 204800/204800/1572864），实现者 9/15 落在 22:39 全量重建窗口。C1/C2 四门逐值复现：t10 fnv1a64=ae21d4cf168e96a1/fc9c06627d04c0bb failures=0、pose_e2e 4 PASSED+五校验和+两组 kp、v3_acceptance 15335827622202720576 ALL PASSED、arm2 n_records=6 n_vetoed=2、office plan_hash=3438dcde6ccf0240。C-4：test_multitask_head_spec 7/7、test_postprocess_decode 11/11 PASSED。探针 MYLIB_T13C_PROBE 源码 grep 与 exe findstr 均零命中；exe 无 mylib_e2e_profile 计时符号。

## 未完成项
- T13-D（owner 侧收尾）尚未开始，需依据本报告结论决定是否解锁

## 遗留风险
- test_parallel_inference 的 V1/V2 memcmp 断言在并行会话重建/高负载下仍可能偶发失败，若不加固会反复干扰后续轮的 GATE4 判定
- run_yolov8.cpp diff 1290/444 混合多会话 hunk，只读轮无法逐 hunk 隔离归属本轮

## 下一步建议
把裁决与逐门结论回报 lead；建议 T13-C 判合格、进入 T13-D，并将 test_parallel_inference 不稳定性列为 T13 收尾后的独立加固项。
