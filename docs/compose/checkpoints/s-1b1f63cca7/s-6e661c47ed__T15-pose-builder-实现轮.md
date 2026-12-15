# T15-pose-builder-实现轮

生成时间：2026-12-10T12:53:47.231Z
> 会话：s-6e661c47ed

## 本轮目标
在 test_op_parity_operators.cpp 的 build_case 里补 pose_head builder（13 键扩 14 键），使 registry_operator_coverage 从 13/14 恢复到 14/14，target exit 0，19 target 全回归绿，4 个红线 hash 逐字未变。

## 变更文件
- tests/ai/neural_network/v3/test_op_parity_operators.cpp: build_case 新增 pose_head 分支，照 detect_head 结构写（三尺度输入 + 1 输出），7 项参数按 lower.cpp 的 pose_head OperatorDesc 与 pose_head_shape_fn 契约填全：kpt_channels=12 / kpt_shape=[4,3] / strides=[8,16,32] / in_channels_list=[8,16,32] / decode_folded=true / branch_depth=2 / cbs_channels=[16,12,16,12,32,12]（scale-major，每尺度末项=12）；输入 3 尺度 [1,8,8,8] [1,16,4,4] [1,32,2,2]，seed 17/18/19。
- tests/ai/neural_network/v3/test_op_parity_operators.cpp: kBuilderKeys 加入 pose_head（按字典序排在 max_pool2d 与 silu 之间），14 项。
- tests/ai/neural_network/v3/test_op_parity_operators.cpp: 文件头注释的覆盖清单从「当前 13 个」改为「当前 14 个」并补 pose_head。

## 关键决策
- 照 detect_head 的 builder 结构写（同一 build_case 分支、同一 make_value/add_node 小工具、同一 c.ir.outputs 单输出、同一 seed 递增的 make_input 口径），不新增任何对拍逻辑分支。
- K 取 4、branch_depth 取 2，让该档真正走复合子算子链（每尺度 1 层 ConvBnSiLU + 1 个 1x1 Conv 尾，共 6 个子算子），不退化成单层直通——对应 lower.cpp 注释里「cv4 三尺度 CBS + 图内 kpts_decode 段整段折叠」的真实形态。
- 三尺度输入通道 8/16/32 与 in_channels_list 一一对应且互不相同，满足 pose_head_operator.cpp forward_multi 的「按通道数唯一匹配尺度、重复命中即拒绝」契约，避免构造期就被算子拒绝。
- 没有改动 rows/cases/failed 计数口径：新键走既有 run_operator_case 的同一路径，自动产出 1 行 row、6 个 case（解释器 1 + 执行器 5 档 Config）。

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- pose_head 是新登记的复合算子，其 plan_hash 与 bitmap_version（6ef1dc12892def80 / 1dc98176f56633de）不由 4 个红线台账覆盖——台账只钉 det-only office 图，pose 图 hash 属新增事实，未被任何既有台账约束。
- 本档 elems=1008 较小（三尺度 8x8+4x4+2x2=84 锚点 × 12 通道），位级门的强度不如 office 37 节点整网档；它证明的是「pose_head 算子本身两臂位级一致」，不是端到端 pose 图。test_pose_e2e 已单独覆盖端到端。
- 既有 13 键中并无其它多输入复合算子的 builder 可直接复用（detect_head 是唯一同款），pose_head 的参数自洽校验（shape_fn）比 detect_head 更严——若日后 lower.cpp 的 pose_head 契约新增必填键，本 builder 会同步失配（属预期耦合，需随契约一起改）。

## 下一步建议
质量轮独立复跑：重跑 test_op_parity_operators 确认 registry_operator_keys=14 / missing_builders=0 / extra_builders=0 / pose_head 行 PASS，并按 19 target 顺序复跑取 exit 码；复核 4 个红线 hash 与 bench 两档 equal=1。
