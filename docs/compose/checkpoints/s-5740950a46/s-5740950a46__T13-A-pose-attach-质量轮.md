# T13-pose-attach-qa-质量轮

生成时间：2026-12-05T08:27:57.889Z
> 会话：s-5740950a46

## 本轮目标
T13-A 验收：IR 暴露 pose 事实（PoseFacts 不入 plan_hash）+ 修死判据②（run_yolov8 后处理形态推导改读 plan.pose_facts.present）

## 变更文件
- 只读，无变更（唯一写入：build/t14_pose_evidence/t13/qa/ 下的 QA 报告与 6 个运行日志）

## 关键决策
（无）

## 验证方式与结果
7/7 PASS，只读复跑，证据在 build/t14_pose_evidence/t13/qa/（REPORT_T13A_QA.md + 6 个日志）。1) plan_hash 隔离：exec_plan.cpp 中 pose_facts 0 命中，canonical_json:189 / plan_hash:320-321 仅对白名单字段序列化；test_pose_e2e EXIT=0 PASSED 4，5 台账 dc1972e3b1876bbb/3438dcde6ccf0240/041c8bda42cf7007/bb0067336ec62d80/9e329b572655bcbb 全对；demo office --frames 1 plan_hash=3438dcde6ccf0240 且依据=IR tasks[] 无 kpt 任务、plan 无 pose 事实。2) 事实正确：pose 日志 kpt_channels=9、kpt_shape=[3,3]、head=n37；office present=false；compile.cpp:856-873 扫 plan.nodes op_key=="pose_head" 且 kpt_shape 取自 params get_if（非硬编码），get_if 判空无 UB，validate/lower 的 pose_head_shape_fn 已把类型错误变成编译期拒绝。3) 判据②：run_yolov8.cpp:2327-2351 ①tasks kpt→②pose_facts.present→③outputs>=2→兜底，旧子串判据仅剩注释:2309-2311；WARN 分两支 :3221-3234 实跑命中 pose 分支。4) 四门我本人重跑均 EXIT=0：t10_pose_prof(--frames 5, plan_hash=105b9b343de0834a, out#1 [1,9,8400] fnv1a64=fc9c06627d04c0bb, failures=0)、test_pose_e2e(PASSED 4)、test_v3_acceptance(plan_identity=041c8bda42cf7007, 3 帧 checksum=15335827622202720576, ALL PASSED failures=0)、test_parallel_inference(PASSED 15, T13 memcmp_fail=0 elems=27216)；exe 均新于源码未重建，无 msbuild/cl/link。5) 范围：T13-A 标识仅 3 文件；decode.cpp 等 5 文件 0 命中（decode.cpp 的 +58 行属 T12-C7）；git diff --cached 为空。6) C5：T13-A hunk 无计时宏，#if MYLIB_V3_E2E_PROFILE 只挂在 run_yolov8_e2e（CMakeLists.txt:99）；v3_derive_post_shape 仅 :3207 每 run 一次，v3_ints_text 仅 basis 串与 WARN 分支。7) 预期失败：pose 无 --task 报 V3P1001 raw.kpt_channels=9 与 head.kpt_channels=0 不一致、零框（v3_decode_det_only:2246-2250 早退 return {}）、EXIT=0，且出现 结论=单任务 det-only 依据=命中 IR pose 事实(…)，与 decode 未动的基线同路径，非新 bug。

## 未完成项
- T13-B 未做：无 --task 的 pose 通用 kpt spec（把 plan.pose_facts 事实接成可解码的 HeadSpec）尚未实现，缺该 spec 时 pose 仍然 det-only + V3P1001 零框
- 本 QA 未覆盖 GPU/DX12 路径（非 T13-A 判据面），亦未重跑其它会话并行改动涉及的测试

## 遗留风险
- compile.cpp:858 先置 present=true 再读参数：若 pose_head 节点缺 kpt_channels/kpt_shape（validate 的 shape_fn 已拦截、实际不可达）会呈 present=true 且零值事实；建议 T13-B 前把 present 设点后移或缺失即 false
- run_yolov8.cpp:3221 的 WARN 依赖 shape.multitask && !kpt_spec；T13-B 接入 --task 后需复查该 WARN 是否对带 spec 的 pose 误报
- 工作树有其它并行会话改动，T13-A 与 T12 计时 hunk 同文件（run_yolov8.cpp），归因靠 T13-A 标识内容而非文件名；后续验收仍需按 hunk 判归属

## 下一步建议
T13-B
