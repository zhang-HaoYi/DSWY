# T13-pose-attach-实现轮

生成时间：2026-12-05T08:17:38.644Z
> 会话：s-5740950a46

## 本轮目标
T13-A IR 暴露 pose 事实 + 修死判据②

## 变更文件
- include/AI/neural_network/v3/compile/exec_plan.h:90-101 — 新增 struct PoseFacts{bool present; int64 kpt_channels; vector<int64> kpt_shape; string head_node}，注释声明不入 canonical_json/plan_hash（先例：fusions / block_kernel_kind）
- include/AI/neural_network/v3/compile/exec_plan.h:150-151 — ExecPlan 新增只读成员 PoseFacts pose_facts
- src/AI/neural_network/v3/compile/compile.cpp:855-869 — plan 组装后扫 nodes 找 op_key==pose_head，取 kpt_channels/kpt_shape（std::get_if）与 head_node；不生成 Task/HeadSpec、不派生草种表；det-only 无 pose_head ⇒ present=false
- examples/yolov8_demo/run_yolov8.cpp:2317 — 新增 v3_ints_text() 打印 [3,3]
- examples/yolov8_demo/run_yolov8.cpp:2335-2340 — 判据②从「节点名子串含 kpt」（恒不命中）改为读 plan.pose_facts.present
- examples/yolov8_demo/run_yolov8.cpp:3224-3229 — 推导后 WARN 分两支：命中 IR pose 事实时打印 kpt_channels/kpt_shape/head 并说明按 det-only 执行

## 关键决策
（无）

## 验证方式与结果
四门实跑逐字不变：t10_pose_prof 612f9d8d2ad056b9?? 实为 ae21d4cf168e96a1/fc9c06627d04c0bb（EXIT=0）；test_pose_e2e 5 plan_hash dc1972e3b1876bbb/3438dcde6ccf0240/041c8bda42cf7007/bb0067336ec62d80/9e329b572655bcbb 全等（4 tests PASSED）；test_v3_acceptance checksum 15335827622202720576（ALL PASSED failures=0）；test_parallel_inference memcmp_fail=0（15 tests PASSED）。demo pose 无 --task 日志「后处理形态推导: 结论=单任务 det-only 依据=命中 IR pose 事实（kpt_channels=9、kpt_shape=[3,3]、head=n37）」，随后 V3P1001 raw.kpt_channels=9 与 head.kpt_channels=0 不一致（A 阶段预期，未改 decode）。office 无 --task 日志「依据=IR tasks[] 无 kpt 任务、plan 无 pose 事实、图输出 1 个 ⇒ 单任务 det-only」，plan_hash=3438dcde6ccf0240 与台账一致。证据 build/t14_pose_evidence/t13/{t13a_gates.log,t13a_planhash.log,t13a_derive_pose.log,t13a_office.log,t13a_diff.txt}。

## 未完成项
- A2/B 属 T13-B/C；本阶段 pose 无 --task 仍因 head.kpt_channels=0 失败 V3P1001（预期）

## 遗留风险
- 新增字段是否影响 plan_hash 已实测：5 值逐字不变（canonical_json 未改，pose_facts 不入 hash）
- t10_pose_prof 总 plan_hash=105b9b343de0834a 与 demo 一致，未受字段影响

## 下一步建议
质量轮

---

# T13-pose-attach-实现轮

生成时间：2026-12-05T08:17:42.577Z
> 会话：s-5740950a46

## 本轮目标
T13-A IR 暴露 pose 事实 + 修死判据②

## 变更文件
- include/AI/neural_network/v3/compile/exec_plan.h:90-101 — 新增 struct PoseFacts{bool present; int64 kpt_channels; vector<int64> kpt_shape; string head_node}，注释声明不入 canonical_json/plan_hash（先例：fusions / block_kernel_kind）
- include/AI/neural_network/v3/compile/exec_plan.h:150-151 — ExecPlan 新增只读成员 PoseFacts pose_facts
- src/AI/neural_network/v3/compile/compile.cpp:855-869 — plan 组装后扫 nodes 找 op_key==pose_head，取 kpt_channels/kpt_shape（std::get_if）与 head_node；不生成 Task/HeadSpec、不派生草种表；det-only 无 pose_head ⇒ present=false
- examples/yolov8_demo/run_yolov8.cpp:2317 — 新增 v3_ints_text() 打印 [3,3]
- examples/yolov8_demo/run_yolov8.cpp:2335-2340 — 判据②从「节点名子串含 kpt」（恒不命中）改为读 plan.pose_facts.present
- examples/yolov8_demo/run_yolov8.cpp:3224-3229 — 推导后 WARN 分两支：命中 IR pose 事实时打印 kpt_channels/kpt_shape/head 并说明按 det-only 执行

## 关键决策
（无）

## 验证方式与结果
四门实跑逐字不变（EXIT=0）：t10_pose_prof ae21d4cf168e96a1 / fc9c06627d04c0bb；test_pose_e2e 5 plan_hash dc1972e3b1876bbb / 3438dcde6ccf0240 / 041c8bda42cf7007 / bb0067336ec62d80 / 9e329b572655bcbb（4 tests PASSED）；test_v3_acceptance checksum 15335827622202720576（ALL PASSED failures=0）；test_parallel_inference memcmp_fail=0（15 tests PASSED）。demo pose 无 --task：「后处理形态推导: 结论=单任务 det-only 依据=命中 IR pose 事实（kpt_channels=9、kpt_shape=[3,3]、head=n37）」，随后 V3P1001 raw.kpt_channels=9 与 head.kpt_channels=0 不一致（A 阶段预期，未改 decode）。office 无 --task：「依据=IR tasks[] 无 kpt 任务、plan 无 pose 事实、图输出 1 个 ⇒ 单任务 det-only」，plan_hash=3438dcde6ccf0240 与台账一致。证据 build/t14_pose_evidence/t13/{t13a_gates.log,t13a_planhash.log,t13a_derive_pose.log,t13a_office.log,t13a_diff.txt}。

## 未完成项
- A2/B 属 T13-B/C；本阶段 pose 无 --task 仍因 head.kpt_channels=0 失败 V3P1001（预期）

## 遗留风险
- 新增字段是否影响 plan_hash 已实测：5 值逐字不变（canonical_json 未改，pose_facts 不入 hash）
- t10_pose_prof 与 demo 的 plan_hash=105b9b343de0834a 一致，未受字段影响

## 下一步建议
质量轮
