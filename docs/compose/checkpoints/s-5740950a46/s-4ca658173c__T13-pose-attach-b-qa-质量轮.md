# T13-pose-attach-b-qa-质量轮

生成时间：2026-12-05T12:30:10.180Z
> 会话：s-4ca658173c

## 本轮目标
对 T13-B（A2 通用 kpt spec + 无 --task 出点）做只读独立质量轮：逐门判定方案 §6-T13-B 四门 + C1/C2/C3/C5 + 范围/测试质量 + 遗留风险，全部由 QA 本人回读原文或实跑取证，不采信实现者自述。

## 变更文件
- build/t14_pose_evidence/t13/qa/qa_t13b_gates.log — 四门（t10_pose_prof/test_pose_e2e/test_v3_acceptance/test_parallel_inference）+ test_multitask_head_spec 复跑原文与判定
- build/t14_pose_evidence/t13/qa/qa_t13b_notask.log — 无 --task 实跑证据（门①）
- build/t14_pose_evidence/t13/qa/qa_t13b_task.log — 带 --task 实跑证据（门③/C2）
- build/t14_pose_evidence/t13/qa/qa_t13b_office.log — office det-only 证据（门⑤）
- build/t14_pose_evidence/t13/qa/qa_t13b_bitwise.log — 通用 spec vs --task 逐值对照表 + decode.cpp/multitask.cpp 代码依据
- build/t14_pose_evidence/t13/qa/qa_t13b_diff_mtime.log — C3/C5/范围/残留/mtime 归因（含 QA 写权限说明）
- build/t14_pose_evidence/t13/qa/REPORT_T13B_QA.md — 结论表 + 逐门证据 + 问题清单 + 口径裁决建议
- build/t14_pose_evidence/t13/qa/_t13bqa_probe.txt — QA 写权限探针（Low IL 无法删除，已注释说明）

## 关键决策
- 门① 判 PASS（出框+出点+无 V3P1001+EXIT=0）+「3 个关键点」部分达成：只到布局层（HeadLayout kpt_channels=9/物种 keypoints=3），Record 层单点是既有结构（postprocess_types.h:97-129、decode.cpp:377-401），不是本轮缺陷；建议接受现状
- 门② 判 FAIL：class1 逐位一致；class2 通用口径读点0（kp_conf=0.000027897）vs --task 读点1（0.999907613），同 anchor bbox/conf 逐位相同，raw 校验和两条路径同为 0x13011407581550764724 ⇒ 差异只在通道切片；成因是方案 §78『class_species 全 0』与 §84『逐值一致』在本资产上互斥，属必然结果非 bug ⇒ 需方案作者裁决（B1 接受现状+改门 / B2 多点 Record 或要求 --task）
- 门③ PASS：--task 路径 grass_a kp=[1166.444825394,742.223959985] conf=0.999986529、grass_b kp=[381.249660764,524.307405828] conf=0.999907613 逐位等基线，4 步 trace/帧级计数/n_vetoed=2/checksum 全不变
- 门④ PASS（4/4）：t10 plan_hash=105b9b343de0834a、#0 ae21d4cf168e96a1、#1 [1,9,8400] fc9c06627d04c0bb、failures=0；e2e 4 PASSED + 5 值全等；acceptance checksum=15335827622202720576 + ALL PASSED failures=0；parallel 15 PASSED + memcmp_fail=0
- 门⑤ PASS：office plan_hash=3438dcde6ccf0240、依据行逐字不变、无新增 [V3 pose]/通用 spec 行、checksum 0x15805033282177875803 同基线
- 门⑥ PASS：本轮落盘足迹仅 4 文件（mtime 19:41:29–19:42:14）；decode.cpp 12-02、postprocess_types.h 11-15、exec_plan.h+compile.cpp 16:09(T13-A)、lower.cpp 12-02、raw_merge.h 12-04 全未改；multitask.cpp 本轮 hunk 为纯插入 +60；因三轮未提交，归属用 mtime+Hunk 内容双重证据而非 commit 边界
- 门⑦ PASS：MYLIB_V3_E2E_PROFILE 仅定义在 run_yolov8_e2e（examples/yolov8_demo/CMakeLists.txt:99）；默认 exe 内『分段计时』/『[e2e]』/『MYLIB_V3_E2E_PROFILE_CSV』均 False、『通用 pose spec』True；构造被 static 缓存，逐帧仅 3 次判断、零拼接零分配
- 门⑧ PASS（附注记）：未碰 docs/demo.md/T11 挂账项（raw_merge.h、lower.cpp 未改）；改动文件无 printf/_probe_/临时文件；新用例 53+/0− 纯新增，覆盖正面 + 6 条非法参数并要求 V3T1001，既有断言零削弱；qa_t13b_diff_mtime.log
- 门⑨ 裁决：static 缓存在『进程内单模型单 plan』下成立但有 3 隐患（无键、首帧并发写 std::string、换模型静默复用→终由 V3P1001 硬失败），建议 T13-C/D 搬进构建器成员或做键；_probe_write.txt 无证据价值应删除（QA Low IL 无法删）；多点记录不进本批（Record 是公共契约，波及其他消费者，属 T13-D/新任务）

## 验证方式与结果
QA 本人实跑：5 次 demo（无--task+task × npy/image 四组 + office）、四门 4 个测试 exe、test_multitask_head_spec，全部 exit=0 并逐字比对基线；源码回读 multitask.h:73-90、multitask.cpp:139/295-353、run_yolov8.cpp:2642-2688/3264-3285/3586-3617/3598-3609、decode.cpp:33-87/125-153/377-401、postprocess_types.h:97-129；mtime 全仓扫与 numstat/hunk 归属；exe 二进制字符串检索验证 C5。

## 未完成项
- 门② 的口径冲突等待方案作者裁决（B1 接受现状+改门 / B2 多点 Record 或要求 --task）；裁决前 T13-B 不宜标 PASS
- C6 文档同步（demo.md 三处 + pose 接入小节：无 --task 时每类仅点 0 有值）尚未做，属 T13-C/后续范围
- P3 的每帧 WARN 与 P4 的 static 缓存隐患建议在 T13-C/D 一并收敛
- P6 两个探针残留文件待清理（QA 无权限）

## 遗留风险
（无）

## 下一步建议
父会话：1) 就门②口径向用户裁决（推荐 B1：接受现状+修订方案 §84，并在 demo.md 明示『无 --task 每类仅点 0』）；2) 裁决后把 T13-B 标 PASS/FAIL 并进 T13-C（B 兜底 det 子集 + 真·启动期 fail-fast + 文档同步）；3) 清理 build/t14_pose_evidence/t13/_probe_write.txt 与 qa/_t13bqa_probe.txt；4) T13-C 实现时顺手把 generic spec 缓存移出 static 或加 (nc,kpt_channels,head_node) 键，并把构造失败改为启动期一次 WARN。
