# T15-pose-builder-质量轮

生成时间：2026-12-10T14:20:12.598Z
> 会话：s-6e661c47ed

## 本轮目标
独立验收 T15「补 pose_head builder」实现轮：只读复跑覆盖门与三层对拍、回读 builder 与 lower.cpp 契约、确认既有 13 键判据未被放宽、19 target 全回归与必保 4 值 + bench 两档。

## 变更文件
- 无文件改动：本轮回合全程只读（未临时改开关，无哈希还原事项）

## 关键决策
- A 覆盖闭环成立：实跑 [coverage] registry_operator_keys=14，missing_builders=0 extra_builders=0，清单含 pose_head
- B 真跑成立：row.cases=6（解释器参照 1 + kExecCfgs 5 档），5 行 [pose_head] 全 bit_equal=YES diff=0；elems=1008 = 84 锚点(8x8+4x4+2x2) x 12 通道；blocks=4/4 是单复合节点在 thread_budget=4 下的块派发/完成计数（detect_head 同为 4/4，单块算子为 1/1），不是子算子数
- B 非占位：pose_head_operator.cpp:216-269 按 branch_depth 真建 3 尺度 x（branch_depth-1 层 ConvBnSiLU 3x3 + 1 层 1x1 Conv 尾）= 3x2 = 6 个子算子，add_sub_operator 递归收集权重
- C 契约逐条相容：shape_fn 的 11 项校验全部通过（kpt_channels>0、kpt_shape 长度2、K>=1、kpt_shape[1]=3、kpt_channels=3K=12、strides 3 项且正、in_channels_list 3 项且正、decode_folded=true、branch_depth>=1、cbs_channels 长度=2x3=6、每尺度末项=12）
- C 3K 互洽成立 4x3=12；三尺度通道 8/16/32 互异，forward_multi:326-349 用 taken[] 对重复命中直接拒绝，唯一匹配
- D 红线未放宽：-5 删除行为 2 行 13->14 计数注释、1 行 kBuilderKeys（插入 pose_head）、2 行属并行 T9/T6 的 inline_intraop 参数化（make_input 160 -> hw、case_name office37@160 -> @hw）；无任何既有断言/容差被删
- D pose_head 走同一对拍入口 run_operator_case：同一 compile/Interpreter/compare_outputs/块计数闭合断言，无旁路
- E 19 target 逐个自跑全 exit 0；test_gpu_net_fusion_parity 与 test_gpu_parity_fallback 均 DX12 真跑 ALL PASSED hard_failures=0（非 SKIP 77）
- F 必保 4 值全部命中：dc1972e3b1876bbb / 9e329b655bcbb / bb0067336ec62d80；bench budget=2 -> 5952f002b21f1ab6 + 1d023c569bc19417 equal=1，budget=4 -> bb0067336ec62d80 + 00d2fec441a14819 equal=1
- G 归属：T15 自身 3 个 hunk（头注释/build_case/BuilderKeys）新增行无 ** 无反引号；同文件另有约 114 行属于并行 T9/T6 的 inline_intraop 记账代码，其中 11 行新增注释含 ** 与反引号（非 T15 引入，提交前需整改）
- G CMake 红线：tests/ai/neural_network/CMakeLists.txt 有 +236/-129 差异但 mtime 为 2026-12-03 20:58，早于本会话（T15 编辑时刻 12-10 20:47），不可归因 T15；lower.cpp(12-02 19:29)、registry.*(12-02)、bench_inference_v1v2.cpp(12-02 17:25) 均未在会话内被改
- 遗留风险：pose_head_shape_fn 的 anchors 用 ceil(H/stride) 推，而 forward_multi 视输入为已降采样特征图用 H*W；对 8/4/2 输入两式分别给 3 与 84。当前 v3 IR 不携带 Value::shape 故不触发，但一旦前端声明形状会撞 shape_mismatch

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
留给主控：T15 通过；建议在提交前清理同文件内 T9/T6 遗留的 inline_intraop 注释违规（** 与反引号 11 行），并评估 pose_head_shape_fn 的 anchors 语义与 forward_multi 口径统一。
