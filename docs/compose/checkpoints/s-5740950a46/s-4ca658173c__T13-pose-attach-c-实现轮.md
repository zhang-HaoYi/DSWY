# T13-pose-attach-c-实现轮

生成时间：2026-12-05T14:42:54.382Z
> 会话：s-4ca658173c

## 本轮目标
T13-C：把 MED-3 逐帧刷屏改成启动期 fail-fast / 运行期单次 ERROR 中止；新增 det 子集兜底（raw.kpt_channels>0 且 head.kpt_channels==0 时只解框、WARN 只一次）；去掉无键 static 缓存改本次运行状态对象 + nc 一致性键；补 K=2 与 det_only_view 单测。四门位级不变、--task 逐值不变、通用 spec 既有行为不变。

## 变更文件
- include/AI/neural_network/v3/run/processors/decode.h +102（det_only_view:126、needs_det_only_fallback:149、OnceNotice:156；纯加法，decode.cpp 未动）
- include/AI/neural_network/v3/compile/exec_plan.h +46（pose_facts_consistency_error:107，口径逐条对齐 head_spec_from_pose）
- examples/yolov8_demo/run_yolov8.cpp：V3PoseRunState:2217、v3_build_generic_pose_spec_once:2237、C-2 兜底段:2321-2346、V3FrameOutcome::fatal:2679、签名:2704、一次性构造+nc 键:2745-2778、启动期 fail-fast:3383-3389、状态变量:3625-3626、fatal 去重:3713-3720、三处 aborted break:3761/3837/3947、中止退出:4045-4053
- tests/ai/neural_network/v3/test_multitask_head_spec.cpp +171（pose_facts_generic_spec_k2、pose_facts_consistency_gate）
- tests/ai/neural_network/v3/test_postprocess_decode.cpp +107（det_subset_view_drops_kpt_segment）
- build/t14_pose_evidence/t13/t13c_gates.log、t13c_demo_arms.log、t13c_fallback_failfast.log、t13c_diff_tests_c5.log

## 关键决策
- pose_facts_consistency_error 只做「闸放行 ⇔ head_spec_from_pose 可构造」的四条校验，不加 kpt_shape.size()==2 / [1]==3 —— 否则会把 T13-B 现能跑的 IR（如 {2,2}）变成启动期退出，违反「既有行为不变」
- head_node 为空这类构造期失败归「可恢复」⇒ 走 det 子集兜底，不 fail-fast，符合 C-2 的「可恢复 det 子集兜底不许做成 fail-fast」
- static 缓存改为每次运行的 V3PoseRunState（mutex 双检 + atomic 快路径 + nc 一致性键），构造仍是首帧一次且带日志只一行
- det 子集判定放在 v3_decode_det_only（head 由 v3_det_only_spec 派生、kpt 通道结构性为 0）里用 raw 侧事实判断，正常多任务路径不经过，office 天然不触发

## 验证方式与结果
GATE1 t10_pose_prof EXIT=0 plan_hash=105b9b343de0834a / #0 ae21d4cf168e96a1 / #1 fc9c06627d04c0bb / failures=0；GATE2 test_pose_e2e 4 PASSED + 五值 dc1972e3b1876bbb、3438dcde6ccf0240、041c8bda42cf7007、bb0067336ec62d80、9e329b572655bcbb + grass_a kp_conf=0.999986529 / grass_b kp=[381.249660764,524.307405828] conf=0.999907613；GATE3 test_v3_acceptance EXIT=0 checksum=15335827622202720576 ALL PASSED；GATE4 test_parallel_inference EXIT=1 6 FAILED（memcmp_fail=1 max_abs_diff=5.404/5.412），依赖图证明该 target 不链 v3 库、与本次改动不可达，干净 Rebuild 复现原值 ⇒ 既有代码问题，待裁决；demo：无 --task EXIT=0 无 V3P1001 records=2/帧 n_records=6 n_vetoed=4；带 --task EXIT=0 kp=[381.249660764,524.307405828] conf=0.999907613 n_vetoed=2；office EXIT=0 plan_hash=3438dcde6ccf0240；探针复现：pose_facts_bad ⇒ EXIT=1 单行 ERROR 不进循环、spec_fail ⇒ EXIT=0 单行 WARN 只解框无 V3P1001、nc_fatal ⇒ EXIT=1 单行 ERROR + 中止行；新测试 7/7 与 11/11 PASSED；C5 findstr 计时符号与 MYLIB_V3_E2E_PROFILE 全 0 命中，通用 spec 日志 3 帧只 1 行。

## 未完成项
- GATE4 test_parallel_inference 仍 6 FAILED（V1 同步 vs V2 continuation 位级差异 5.404/5.412），归属另方会话/既有代码，需父会话或用户裁决
- t13c_tmp/ 临时目录（探针期备份与运行日志）在收尾时删除

## 遗留风险
- gate4 失败若被误判为 T13-C 回归会阻塞交付：证据链（依赖图 + mtime 扫描 + 干净 Rebuild 复现 + 我的 hunk 全是纯加法）应足以排除，但最终归属需裁决
- run_yolov8.cpp 工作树里有并行会话未提交的重构（整文件 diff 1734 行），本轮 hunk 是 13 处 [T13-C] 标记；合并/提交流程需按标记拆分
- run_yolov8.cpp 里 det 兜底门每帧一次两整数比较（noexcept inline），det_only_view 的分配只在命中时发生（正常三臂 0 次）

## 下一步建议
质量轮：独立复核四门与三臂、复跑两个新测试、核对 fail-fast/兜底探针证据、检查 decode.cpp 与 plan_hash 未动；gate4 需先裁决归属（T13-C 无力修，红线禁止改 decode.cpp 数值与 T11 挂账）。
