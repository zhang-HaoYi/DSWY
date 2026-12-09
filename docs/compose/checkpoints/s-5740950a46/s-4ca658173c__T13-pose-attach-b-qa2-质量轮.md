# T13-pose-attach-b-qa2-质量轮

生成时间：2026-12-05T12:45:42.360Z
> 会话：s-4ca658173c

## 本轮目标
只读复核 T13-B（A2 通用 kpt spec + 无 --task 出点）：先确认首轮质量轮后代码未被改动，再按用户 B1 裁决后的修订口径（方案 :83-84）重判全部 9 门，产出 qa2 证据与报告，并给首轮 7 项遗留问题的状态与进 T13-C 的建议。

## 变更文件
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate1_notask.log — 门① 无 --task 实跑 51 行全量关键行（EXIT=0，records=2×3，kp 非 null，kpt_channels=9/每类 3 点，无 V3P1001）
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate2_armA_notask_npy.log — 门② 臂 A 通用 spec（npy 口径）：class1 kp_conf=0.999986529；class2 kp_conf=2.7897e-5 veto=low_kp_conf；n_vetoed=4
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate2_armB_task_npy.log — 门② 臂 B --task：class1 逐位同；class2 kp=[381.249660764,524.307405828] kp_conf=0.999907613；n_vetoed=2；checksum 两臂同
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate3_pose_e2e.log — test_pose_e2e 4/4 PASSED，台账 5 值全等（3438dcde6ccf0240 / 041c8bda42cf7007 / bb0067336ec62d80 / 9e329b572655bcbb / dc1972e3b1876bbb）
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate4_t10_pose_prof.log — t10：plan_hash=105b9b343de0834a、#0 ae21d4cf168e96a1、#1 [1,9,8400] fc9c06627d04c0bb、failures=0
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate4_acceptance.log — 26 行全量：office_plan_hash 实测=041c8bda42cf7007、三帧 checksum=15335827622202720576、ALL PASSED failures=0
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate4_parallel.log — 15/15 PASSED，5 处 memcmp_fail=0
- build/t14_pose_evidence/t13/qa2/qa2_t13b_gate5_office.log — office plan_hash=3438dcde6ccf0240、单任务 det-only、checksum=0x15805033282177875803、无 [V3 pose] 行
- build/t14_pose_evidence/t13/qa2/qa2_t13b_unchanged.log — 4 文件 mtime 19:41:29–19:42:14 + sha256 前 16 位、C3 只读文件 mtime/sha、demo.md 16:08:49、exe 字符串检查、新增行无 printf/探针
- build/t14_pose_evidence/t13/qa2/qa2_t13b_code_evidence.log — multitask.cpp:295-353/186-215、decode.cpp:70/74/391/395-399、postprocess_types.h:104-116、run_yolov8.cpp:2642-2688/3604 原文摘录
- build/t14_pose_evidence/t13/qa2/REPORT_T13B_QA2.md — 结论总表 9 门全 PASS + 与首轮差异 + 7 项遗留问题状态 + 越界检查 + 建议
- build/t14_pose_evidence/t13/qa2/_qa2_probe.txt — 写权限探针（3B），待清

## 关键决策
- 门② 判 PASS：按修订口径 :84，class1（槽 0）逐位一致；class2（槽 1）结构等价（同 head=n37、同行宽 17=4+nc4+9、同 anchor、取点 0），数值差 2.7897e-5 vs 0.999907613、n_vetoed 4 vs 2、frame1/2 vision_pass 1 vs 2 属预期结果，非缺陷
- 「3 个关键点」判在布局层（kpt_channels=9/每类 3 点），记录层受 postprocess_types.h:104-105 单点契约限制只暴露点 0 —— 与方案 :83 修订一致
- 门①/门② 数值不可互换：门① 走真实图片输入（无 npy），门② 走 npy 固定输入；门① 只判结构，门② 判逐值/结构
- LOW-5 判已闭合：t13b_notask_pose.log / t13b_task_pose.log 的 CMD 行已补 --image，单独 --npy-input 实测 EXIT=1 ERR 提示需要 --image
- 本轮未重建二进制：源码 mtime 均早于 exe，exe 未变，全部复跑值与首轮逐位一致

## 验证方式与结果
本轮逐门实跑复核（全部 EXIT=0）：门①无 --task pose 51 行、records=2×3、kp 非 null、kpt_channels=9/每类 3 点、V3P1 零命中；门②两臂同 npy（fnv1a64=15984778463476286400）：class1 逐位同 [1166.444825394,742.223959985]/0.999986529，class2 结构等价但数值 2.7897e-5 vs 0.999907613、n_vetoed 4 vs 2、vision_pass 1 vs 2；门③test_pose_e2e 4/4 PASSED + 台账 5 值全等；门④t10 plan_hash=105b9b343de0834a/#0 ae21d4cf168e96a1/#1 fc9c06627d04c0bb/failures=0、acceptance office_plan_hash=041c8bda42cf7007/三帧 checksum=15335827622202720576/ALL PASSED、parallel 15/15 且 5 处 memcmp_fail=0；门⑤office plan_hash=3438dcde6ccf0240、checksum=0x15805033282177875803、无 [V3 pose] 行；门⑥4 文件 mtime 19:41:29–19:42:14 且 sha256 与首轮一致（内容级未改）；门⑦exe 内 分段计时/[e2e]/MYLIB_V3_E2E_PROFILE_CSV 均 False；门⑧demo.md mtime 16:08:49 未改、T13-C 痕迹全无、新增行无 printf。总判 9/9 PASS。

## 未完成项
- T13-C：启动期 fail-fast 取代逐帧 WARN（MED-3）、V3P1001 降一次 WARN、det 子集兜底、LOW-4 static 缓存改键
- T13-D：demo.md 写入门② 三条口径（B1 强制项）
- 清理 4 个探针文件（需高完整性会话）
- K>3 / grass_c 覆盖（LOW-7）
- 首轮 qa2 日志中 qa2_t13b_gate3/4 部分为关键行转写（全量行可用同命令复现），如需逐行原文需以高完整性会话重跑并重定向

## 遗留风险
- MED-3 逐帧 WARN 未修（run_yolov8.cpp:2679 首次 LOG_ERROR + :3604 每帧 LOG_WARN，无启动期 exit）→ 转 T13-C
- LOW-4 static 缓存 generic_pose_spec / generic_pose_spec_error（run_yolov8.cpp:2646-2647）无键、非线程安全 → 建议 T13-C 一并收口
- LOW-6 探针残留仍在（_probe_write.txt、qa/_wtest2.txt、qa/_t13bqa_probe.txt、qa2/_qa2_probe.txt），本会话 Low IL 无法删除，需高完整性会话清理
- LOW-7 K>3 通用 spec 与 grass_c 有框场景未覆盖，建议 T13-C/D 补 K=2 用例
- T13-D 必须在 demo.md 明示三条口径（布局层 3 点/记录层点 0；槽≠0 类取点 0 致 vis 不可比；要各物种点 1/点 2 须走 --task），否则 B1 裁决的文档义务未履行
- 本会话 pwsh 为 Low 完整性级别，无法向 build/ 写文件（日志改用写工具落盘，与首轮验证方法学存在「落盘方式差异」，非数据差异）

## 下一步建议
T13-B 收敛并进入 T13-C：按「启动期 fail-fast + 一次 WARN + det 子集兜底 + static 缓存改键」四项实施；同时启动 T13-D 的 demo.md 口径同步。
