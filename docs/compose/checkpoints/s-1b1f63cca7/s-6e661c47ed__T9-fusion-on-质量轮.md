# T9-fusion-on-质量轮

生成时间：2026-12-10T10:55:02.011Z
> 会话：s-6e661c47ed

## 本轮目标
只读独立验收 T9-fusion-on 实现轮：实跑核对 7 行台账换值、4 个必保值、bench 两档、op_parity_operators 归属裁定、test_net_fusion_common.h 等价性、禁区与红线零改动、文档一致性；不采信实现者自述。

## 变更文件
- 本会话零仓库写入：仅只读 + 跑已构建 exe，未改任何源码/测试/文档/CMake，未暂存/回滚/清理。收尾 git status --porcelain = 533 行，与开工前一致。
- A 台账 7 行全部实测吻合：demo run_yolov8 --v3 --model yolov8n-office --frames 3 ⇒ plan_hash=994217e5d4df800d、rule_set_version=a2065fe544f6ef8f、bitmap=8a4c6bbd819af8ed、nodes=23、budget=32、校验和 0x12695833469466058055、与台账基线一致=3/3；acceptance --entry onnx --threads 4 ⇒ f8efbc7059e7284a（bitmap=35fc1a0fc5b372a8）、frame_checksum 三帧均 12695833469466058055、ALL PASSED failures=0 exit 0；pose_e2e --ledger exit 0，五值逐条 ==expected（9942/f8ef/bb00/9e32/dc19）。重点裁定成立：demo 994217e5d4df800d 与 acceptance f8efbc7059e7284a 确实不同（budget=32 vs 4）。
- A#3、A#7 源码核实：test_pose_e2e.cpp:97 保留 kRuleSetVersion=680b0be2f26cef6b（e2e/native 仍断言，:466 实测通过），新增 :99 kRuleSetVersionFusion=a2065fe544f6ef8f；:1360 make_reg 签名 (bool,bool,bool with_fusion=false)，:1365 仅当 true 才 ensure_builtin_fusion_rules；调用点 :1374/:1389 传 true（demo_office/accept_office），:1409/:1424/:1439 走缺省 false ⇒ 只两行开融合，申报属实。
- B 四值实跑全保住：test_plan_repro ⇒ dc1972e3b1876bbb（PASSED 4，exit 0）；test_frontend_json ⇒ [json] plan_hash(nofuse)=9e329b572655bcbb（PASSED 3）；test_pose_e2e ⇒ onnx_parity bb0067336ec62d80（PASSED 4）；bench 缺省 budget=2 ⇒ office manual/onnx 均 5952f002b21f1ab6、bitmap=1d023c569bc19417、[BENCH-V3-PLAN-EQ] equal=1；MYLIB_V3_BUDGET=4 ⇒ bb0067336ec62d80、bitmap=00d2fec441a14819、equal=1。bench 源 mtime 2026-12-02 17:25:44 早于 T9 全部改动。
- C 归属独立裁定：test_op_parity_operators exit 1，唯一失败 op_parity_fixture.registry_operator_coverage（2 failures），[coverage] registry_operator_keys=14、missing_builders=1、MISSING pose_head、extra_builders=0；14 例 87 用例 failed=0（[T9-REPORT] rows=14 cases=87 failed=0）。该 target 源码 ensure_builtin_fusion_rules 调用数=0（仅 v3c::ensure_builtin_registered），不注册融合规则；HEAD lower.cpp pose_head 计数=0，工作区=19（diff 199+/5-，hunk 落在 ensure_builtin_registered 内加 pose_head 契约）；lower.cpp mtime 2026-12-02 19:29:06，test_op_parity_operators.cpp mtime 2026-11-22 16:27:47，两者均早于 T9（12/9 21:35–22:14）。判定：非 T9 融合回归，根因是 pose_head 被推进内置注册表（用户并行/前序未提交改动）与 kBuilderKeys 13 项未同步。无修改权，只出结论。
- D 等价性：test_net_fusion_common.h 全 88 行逐行读过——切块 block=4*reg_max+num_classes（:59）、类别段取块尾 num_classes argmax（:65-80）、错误文案（输出张量数不同/元素数不同或为空/平铺长度…不被块长…整除/检测位置 p/positions 类别 argmax 不一致）与 blocks_compared 累加（:82）均在。实跑 test_gpu_net_fusion_parity exit 0 ALL PASSED hard_failures=0，[NET-FUSION] boxes_structure outputs=1 num_classes=80 reg_max=16 positions=8400 equal=YES；test_op_parity_fusion exit 0 PASSED 7，[office] boxes_structure positions=525 equal=YES，net_cr.elems=75600 ⇒ 525 == 75600/144 自洽（1×3×160×160，20²+10²+5²=525 与 GPU 640 档 8400 同源）。
- D 只允许 inline + namespace 的比对：HEAD 与全 git 树均无 test_gpu_net_fusion_parity.cpp / test_net_fusion_common.h（两文件均为 ?? 未跟踪），故「原文」无 git 基线可逐字比对——这是取证限制而非实现缺陷；改以 T2 基建检查点逐字记载的原文签名/行号/错误文案为准，全部吻合。唯一需登记观察：:60 的 n % block != 0 整除守卫是否原文即有，无法从 git 复原（其只会在布局假设失败时更严，实跑两档均整除，零行为影响）。
- E 禁区与红线：include/runtime、src/runtime、CMakeLists.txt、cmake/、include+src v3/run/processors、v3/data 确有工作区改动，但逐项 grep fusion/Fusion 新增行数=0（runtime 属 periodic_timer/gpu_discovery、CMake 属 Vulkan 接线、decode/schema 属 pose decode 口径），与 T9 无关且 mtime 均早于/独立于 T9 改动；infer_rev.h 零改动；v3/train、v3/loss 零条目。C10：git diff --numstat bench_inference_v1v2.cpp = 539/7，7 行删除本体为 T3 device_tag 重构（BENCH-ARM-STATE 加 %s、bind_arm_weights 替换、run_v3_round 增 device_tag 缺省参），删除行含 fusion 字样数=0，且 bench 源 mtime 12/02 早于 T9 ⇒ 非本谱系删除。ensure_builtin_registered 融合新增行=0（pose_head 9 处属他谱系）；ensure_builtin_fusion_rules 仍独立定义于 src/AI/neural_network/v3/registry/builtin_rules.cpp:302（文件头 :4 明写「不并入 ensure_builtin_registered」），未被并进缺省集；test_pose_e2e.cpp:135-142 make_full_registry 零融合调用（全文唯一融合调用在 make_reg 内 :1365）。
- F 文档：compile.md:48/:67/:96 已翻成「缺省 true、显式 false 是退回未融合的唯一入口」并给出三口径实测值；旧值 grep 逐行判读：dev手册(compile/parity/acceptance/demo/gpu_backend/executor)与 README:58、CHANGELOG:398 全部标注「T9 起/前/历史」，合规；仅 plans/ 历史方案与 README:1125 里程碑行、gpu_backend:445 未标注 T9（属 T9 前历史交付记录，不改数字，风险低）。parity.md §9.4 :311 记 59347/75600、max_abs=1.90735e-05、max_ulp=131072 与本轮实跑逐字一致，:313 明写「恰好 ≤2e-5 不构成整网门、豁免不取消」；acceptance.md §7-7 :181 同口径；demo.md :442 进制说明表保留新旧两个 uint64；T8 补做点 batch_norm_operator.md:310、acceptance.md:63/:240、gpu_backend.md:447/:489/:517/:522/:596 均已按 T9 补齐。

## 关键决策
- A 台账 7 行采信实测：demo 994217e5d4df800d 与 acceptance f8efbc7059e7284a 确为不同值（budget=32 vs 4），申报的关键裁定成立。
- C 裁定「非 T9 融合回归」：op_parity_operators 不注册融合规则（调用数 0），失败点在注册表键数 14 vs builders 13 且 MISSING pose_head；pose_head 由 lower.cpp 未提交 diff（199+/5-，mtime 12/02）推进，早于 T9 且零融合内容。
- D 采信「语义等价」而非「逐字等价」：原文件为未跟踪稿，无 git 基线；以 T2 检查点原文记载 + 实跑行为双向佐证，唯一不可复原点为 :60 整除守卫。
- E 禁区改动一律判为并发用户/他谱系所有（融合相关新增行 0、mtime 早于 T9），不记为本轮越界。
- F 未标注旧值仅存在于 docs/compose/plans/ 历史方案、README:1125 里程碑行与 gpu_backend:445，属历史交付档，记为低风险备注而非 FAIL。

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- op_parity_operators 现为红灯（exit 1）：虽非 T9 回归，但在工作区修复前该 target 无法全绿，任何「回归集全绿」的表述都不成立。
- test_net_fusion_common.h / test_gpu_net_fusion_parity.cpp 仍未跟踪：一旦他人重写该目录或清理未跟踪文件，抽头依据与原判据将不可复原。
- demo plan_hash 依赖运行期池核数（本机 32），跨机不可复现；台账值只在同机同池成立。
- 整网融合数值仍是挂账+单次豁免（max_abs=1.90735e-05 恰 ≤2e-5，跨批曾 3.81e-5），无整网门。

## 下一步建议
把通过/未通过与 A–F 结论回报父会话；不修改任何文件。
