# T9-fusion-on-实现轮

生成时间：2026-12-09T14:51:09.717Z
> 会话：s-f77ebcc957

## 本轮目标
把 V3 的 CBS 融合（37→23 节点）从缺省关闭翻成缺省开启（B′ 三道门：编译开关 true + 只给生产装配点注册融合规则 + 绝不动 ensure_builtin_registered），并整批重录台账（7 个台账点 + 12 份文档），最后抽共享检测判据 + 19 target 全回归。

## 变更文件
- include/AI/neural_network/v3/compile/compile.h — S1 门一：`bool enable_fusion = false;` → `= true;`，并把 :60-66 注释改写为「缺省 true；显式 false 退回未融合；注册表未声明规则时开关开与不开产物逐字节相同」。
- tests/ai/neural_network/v3/test_fusion_weights.cpp — S2：3 处未融合臂补显式 `off.enable_fusion = false;`（fused_vs_unfused_memcmp_and_ulp、default_off_keeps_unfused_plan、fused_vs_unfused_well_conditioned_ulp），文件头 ④ 条目与 :471 小标题的「缺省 false」表述同步改口径；断言语义一行未动。
- tests/ai/neural_network/v3/test_op_parity_fusion.cpp — S2：office_37nodes_fusion_end_to_end 的未融合臂补 `off.enable_fusion = false;`；S6：新增 `#include "test_net_fusion_common.h"` 并在 net_cr 健全性界后追加 CPU 整网档检测级硬断言 `net_fusion::boxes_structure_equal(out_on, out_off, 80, 16)`（要求 ok==true + 位置数自洽）。
- tests/ai/neural_network/v3/test_frontend_json.cpp — 把 cbs_fold_via_registry 融合臂的注释从「缺省 false ⇒ 必须显式启用」改为「T9 起缺省 true；此处仍显式写出以与缺省值解耦」；代码行未改。
- examples/yolov8_demo/run_yolov8.cpp — S3 门二：:3190 追加 `v3r::ensure_builtin_fusion_rules(reg);`（在 ensure_builtin_onnx_rules 之后、ensure_builtin_processors 之前）+ 注释说明为何不并入 ensure_builtin_registered；S4：kDemoV3BaselineChecksum 15335827622202720576 → 12695833469466058055（含日志写法注释同步）。
- tests/ai/neural_network/v3/test_v3_acceptance.cpp — S3 门二：:1420 追加 `v3r::ensure_builtin_fusion_rules(reg);` 并更新 :1422 的 registry_combo 文案；S4：kOfficePlanHash 041c8bda42cf7007 → f8efbc7059e7284a、kOfficeFrameChecksum 15335827622202720576 → 12695833469466058055（含注释）。
- tests/ai/neural_network/v3/test_pose_e2e.cpp — S4：kLedgerDemoOffice 3438dcde6ccf0240 → 994217e5d4df800d、kLedgerAcceptOffice 041c8bda42cf7007 → f8efbc7059e7284a；新增 kRuleSetVersionFusion="a2065fe544f6ef8f"（保留原 kRuleSetVersion 给 e2e/native 两用例）；ledger 的 make_reg 增加 `with_fusion=false` 默认参数与 fusion 分支，只给 demo_office/accept_office 两行传 true，bb00/9e32/dc19 三行保持无融合；make_full_registry 一行未动（红线）。
- tests/ai/neural_network/v3/test_net_fusion_common.h — S6 新建：把 test_gpu_net_fusion_parity.cpp:92-143 的 BoxStructure + boxes_structure_equal 原文搬进 `namespace net_fusion`，补 `inline`（避免多 TU ODR 问题），依赖只有 core/tensor.h；照 test_op_parity_common.h:1 的「用例私有头、不单独成 target」先例。
- tests/ai/neural_network/v3/test_gpu_net_fusion_parity.cpp — S6：删掉本地 BoxStructure/boxes_structure_equal 定义，改为 `#include "test_net_fusion_common.h"`，调用点改 `net_fusion::BoxStructure` / `net_fusion::boxes_structure_equal`；文件头「缺省 false」表述同步改。
- docs/开发手册/ai/neural_network/v3/parity.md — :151 后新增「T9 之后的三组台账」整段；:153 附近 §9.4 整网行换为 T9 批实测（59347/75600、max_abs=1.90735e-05、max_ulp=131072）并保留历史批读数；§7 引言 :189「缺省仍为 false」→「缺省为 true，显式 false 是唯一退路」；:483 的 5 值台账段改为含换值说明；§10 第 7 条补 T9 前后缺省口径。
- docs/开发手册/ai/neural_network/v3/acceptance.md — §7 第 7 条整体改写为「融合 arm 缺省开启（T9 起）+ 整网数值豁免」并补第二道门（注册）说明与 T9 实测数值；:184 第 10 条 RuleSetVersion 补 a2065fe544f6ef8f；:240 pose_e2e.ledger 行整行换值（含 5 值 + rule_set_version + IR/plan 节点数区分）。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — :445 段后新增「T9 台账换代」引注块；§11.4 [PLAN] 行与 §11.5 门表补「本档 parity 注册表不含融合规则 ⇒ 不受影响」；§11.5 plan_hash 不变行换 demo 值；:596 的 bench/acceptance 台账换值并说明差异只由注册表组成决定。
- docs/开发手册/ai/neural_network/v3/frontend_onnx.md — :190 两前端同 IR 行补「T9 复核逐字未变」；:191 CBS 折叠行补「T9 起缺省 true、显式 false 可关、规则仍需注册表声明」。
- docs/开发手册/ai/neural_network/v3/frontend_json.md — :98 nofuse 行补「T9 复核逐字未变」；:100 CBS 折叠行标题改为「T9 起缺省 true」，并补该值未变的原因（用例装配已显式 enable_fusion=true）。
- docs/开发手册/ai/neural_network/v3/executor.md — :319 c2f 构成段补「T9 后两档 hash 仍逐字不变」；:351 第 ⑥① 条改写为「阈值仍挂账，但缺省已按授权翻 true」。
- docs/开发手册/ai/neural_network/v3/demo.md — :119 编译预算段换 T9 新 hash/bitmap/rule_set/nodes；:143 设备表换 plan_hash 与帧校验和（新旧并列）；:175/:176 两处实测行换校验和与 plan_hash，JSON 帧校验和按实跑换算为 0x16395558381906335156 / 0xe388b97b1fb495b4；:388 臂3 注释换值；:397/:398 编译预算与 CPU 定锚两条换值；:442-443 进制说明表换值；:510-513 验收断言 1/2/4 换值（断言 1 的注册表组合补 ensure_builtin_fusion_rules）；:519-520 D1-v3 实测表换值。
- docs/开发手册/ai/neural_network/v3/compile.md — :48 enable_fusion 行整体改写（缺省 true + 可逆性 + 注册表为空时无差异）；:67 后新增「T9 融合缺省开的第二道门（注册）」整段（含库依赖理由与三条实测口径）；:96 pass_fusion 行补「T9 起缺省 true」。
- docs/开发手册/ai/neural_network/v3/registry.md — :109 用途段后新增「T9 实测对照（融合规则注册与否）」整段。
- docs/开发手册/ai/neural_network/operators/batch_norm_operator.md — :310 plan_hash 两档行补「T9 后仍逐字不变」及理由。
- README.md — :58 plan_hash 台账行换为 994217e5d4df800d / f8efbc7059e7284a，并注明 T10 交付时的旧值与两条未变值。
- CHANGELOG.md — :393 plan_hash 台账行同步换值（保留 T10 交付时的旧值作历史对照）。

## 关键决策
- 采用 B′（父会话裁定，未改）：三道门分别是 ①compile.h:66 enable_fusion 缺省 true；②只在生产装配点（demo + acceptance）显式调 ensure_builtin_fusion_rules；③绝不并入 ensure_builtin_registered。
- 否决 A（只改开关不注册规则）：注册表无规则时 pass_fusion 零折叠 ⇒ 生产侧静默无效，唯一效果是把 4 处「靠缺省 false 造未融合臂」的测试改红（test_fusion_weights 3 例 + test_op_parity_fusion 1 例），改了也拿不到任何融合收益。
- 否决 B（把融合规则并入 ensure_builtin_registered）：架构上是循环依赖——builtin_rules.cpp 编进 ai_neural_network_v3_frontend（src/AI/neural_network/CMakeLists.txt:181），ensure_builtin_registered 在 ai_neural_network_v3（lower.cpp:297），而 frontend DEPENDS ai_neural_network_v3（:195）；且 RuleSetVersion 全变会连带 5 个 plan_hash + 帧校验和 + 导出 metadata，击穿 test_interpreter_vs_v1 / test_executor_parity / test_op_parity_operators / test_gpu_parity_fallback / test_pose_e2e nodes==38 等大面积真回归。
- pose_e2e 的 ledger 与 e2e/native 两套注册表按红线拆开：ledger 的 make_reg 新增 with_fusion 参数（默认 false），只给 demo_office/accept_office 两行传 true；make_full_registry 一行未改，故 :463/:1069 的 nodes==38 与 :474/:1077 的 nodes_bound==38 仍成立。
- 新增 kRuleSetVersionFusion 常量而不是直接改 kRuleSetVersion：e2e/native 两用例断言的是「无融合规则注册表」的 680b0be2f26cef6b，ledger 的 accept_office 断言的是「有融合规则注册表」的 a2065fe544f6ef8f，两者必须分开，否则会逼着给 make_full_registry 加融合规则（触红线）。
- S6 抽头时把 boxes_structure_equal 标为 inline：该头被两个 TU 同时 include，不 inline 会 ODR 冲突；这是相对「原文逐字搬迁」的唯一必要增补，判据逻辑与错误文案未改。
- CPU 整网档的检测级断言用 `bs.blocks_compared == net_cr.elems / 144` 而不是硬编码 8400：本档输入是 1×3×160×160（输出 75600 元素 ⇒ 525 位置），8400 是 GPU 档 640 输入的口径，硬编码会把正确结果判红。
- bench 一行未改（C10 纯追加约束）：bench_inference_v1v2.cpp:1339 早已显式 `opts.enable_fusion = fusion_arm`，缺省翻转对 bench 完全无影响——本轮实测两档 hash 与 bitmap 逐字不变，证明该约束被满足。
- 文档换值一律「新值 + 旧值并列 + 原因」，不直接抹掉旧值：并发写者与后续质量轮都需要能追溯口径变迁（尤其 demo.md 的进制说明表，必须同时保留新旧两个 uint64）。

## 验证方式与结果
【S1 门一】build test_fusion_weights → 运行：7 例中恰 3 例红（fused_vs_unfused_memcmp_and_ulp 3 failures、default_off_keeps_unfused_plan 4 failures、fused_vs_unfused_well_conditioned_ulp 1 failure），与预期完全一致 ⇒ 开关确已生效。

【S2 补显式 false】test_fusion_weights 7/7 PASSED（EXIT=0）；test_op_parity_fusion 7/7 PASSED（EXIT=0，T9-REPORT rows=9 cases=15 failed=0）。守护基线：test_plan_repro 打印 `[repro] plan_hash=dc1972e3b1876bbb cache_key=cccb11e5fc9bf0c9|536a6c13760b9735|7393acd6a1adf5ff`，4/4 PASSED；test_frontend_json 打印 `[json] plan_hash(nofuse)=9e329b572655bcbb`，3/3 PASSED。

【S3 门二】acceptance `--entry onnx --threads 4`：`plan_hash=f8efbc7059e7284a ir_hash=ae23ba85600eea4a rule_set_version=a2065fe544f6ef8f bitmap_version=35fc1a0fc5b372a8 nodes=23 outputs=1`。demo `--v3 --model yolov8n-office --frames 1`：`plan_hash=994217e5d4df800d ir_hash=ae23ba85600eea4a rule_set_version=a2065fe544f6ef8f bitmap_version=8a4c6bbd819af8ed nodes=23 outputs=1`。

【S4 台账重录 · 旧值→新值】
| # | 台账点 | 旧值 | 新值 | 来源 |
|---|---|---|---|---|
| 1 | test_pose_e2e.cpp:99 kLedgerDemoOffice（demo budget=32） | 3438dcde6ccf0240 | 994217e5d4df800d | ledger 实跑 + demo 实跑双证 |
| 2 | test_pose_e2e.cpp:100 kLedgerAcceptOffice（tests threads=4） | 041c8bda42cf7007 | f8efbc7059e7284a | ledger 实跑 + acceptance 实跑双证 |
| 3 | test_pose_e2e.cpp:97 rule_set_version | 680b0be2f26cef6b | a2065fe544f6ef8f（新增 kRuleSetVersionFusion；680b 保留给 e2e/native） | acceptance/demo 打印 |
| 4 | test_v3_acceptance.cpp:118 kOfficePlanHash | 041c8bda42cf7007 | f8efbc7059e7284a | acceptance 实跑 |
| 5 | test_v3_acceptance.cpp:121 kOfficeFrameChecksum | 15335827622202720576 | 12695833469466058055 | acceptance 实跑（frame=0/1/2 同值） |
| 6 | run_yolov8.cpp:1914 kDemoV3BaselineChecksum | 15335827622202720576 | 12695833469466058055 | demo 实跑（样本=3 与台账基线一致=3/3） |
| 7 | test_pose_e2e.cpp ledger make_reg 融合分支 | 无 | with_fusion 参数，只给 3438/041c 两行传 true | 代码改动 |

【必须保住的 4 值 · 逐字核对结果】
- test_plan_repro = `dc1972e3b1876bbb` ✅ 未变
- test_frontend_json = `9e329b572655bcbb` ✅ 未变
- test_pose_e2e kLedgerOnnxParity = `bb0067336ec62d80` ✅ 未变
- bench 缺省 budget=2 = `5952f002b21f1ab6` / bitmap `1d023c569bc19417` ✅ 未变（bench 一行未改）

【S4 验证】test_pose_e2e 4 用例全绿（e2e/native/crop/ledger，EXIT=0）；5 行 ledger 全部 actual==expected；`:463/:1069` 的 nodes==38 与 `:474/:1077` 的 nodes_bound==38 断言仍成立（e2e/native 两用例 PASSED）。acceptance 三入口全绿：onnx（ALL PASSED failures=0）、json（ALL PASSED failures=0）、`--multitask --frames 3`（ALL PASSED failures=0）。demo `--frames 3`：`校验和汇总: 样本=3 最近=0x12695833469466058055 与台账基线一致=3/3`。demo JSON 入口另取：`plan_hash=994217e5d4df800d`、帧校验和 `0x16395558381906335156`（acceptance JSON 入口 printf 十六进制 `0xe388b97b1fb495b4` = 16395558381906335156，已用 PowerShell 换算核实两臂同值）。

【S6 抽共享判据】test_op_parity_fusion 7/7 PASSED，新断言打印 `[office] boxes_structure: outputs=1 num_classes=80 reg_max=16 positions=525 equal=YES`（525 = 75600/144，160 输入口径，与断言 `net_cr.elems/144` 自洽）。test_gpu_net_fusion_parity 全绿（`=== ALL PASSED hard_failures=0 ===`），打印 `[NET-FUSION] boxes_structure: outputs=1 num_classes=80 reg_max=16 positions=8400 equal=YES` ⇒ **positions 数 8400 与改前一致**。CMake 零改动（新建的是私有头，未登记任何 target）。

【S7 全回归 · 19 target】test_ir_registry=0 / test_compile_passes=0 / test_plan_repro=0 / test_interpreter_vs_v1=0 / test_frontend_json=0 / test_frontend_onnx_parity=0 / test_frontend_onnx_matcher=0 / test_executor_parity=0 / **test_op_parity_operators=1（见未完成项）** / test_fusion_weights=0 / test_op_parity_fusion=0 / test_onnx_roundtrip=0 / test_onnx_export_multitask=0 / test_multitask_head_spec=0 / test_train_plan=0 / test_v3_acceptance=0 / test_pose_e2e=0 / test_gpu_net_fusion_parity=0 / test_gpu_parity_fallback=0 ⇒ **18/19 exit 0**。

【S7 bench 两档】
- 缺省 budget=2：`[BENCH-V3-PLAN] arm=manual nodes=37 plan_hash=5952f002b21f1ab6 bitmap=1d023c569bc19417 budget=2`、arm=onnx 同值、`[BENCH-V3-PLAN-EQ] equal=1` ✅
- MYLIB_V3_BUDGET=4：`plan_hash=bb0067336ec62d80 bitmap=00d2fec441a14819 budget=4`、两臂同值、`equal=1` ✅

【工作区】开工 git status --porcelain = 524 行；收尾 = 532 行。本轮新增 1 个未跟踪文件（test_net_fusion_common.h）；test_pose_e2e.cpp 与 test_gpu_net_fusion_parity.cpp 在 git 里本就是未跟踪（`??`），未做任何 add/checkout/clean/format。

## 未完成项
- test_op_parity_operators 回归 exit=1，**不是本轮引入**：唯一失败用例是 `op_parity_fixture.registry_operator_coverage`，报 `[coverage] registry_operator_keys=14` 而 `missing_builders=1` / `MISSING pose_head` / `builders.size()=13 vs keys.size()=14`（test_op_parity_operators.cpp:468/:470）。根因是**用户并行改动**：工作区 `src/AI/neural_network/v3/compile/lower.cpp` 有 199 行未提交新增，其中 `make_desc("pose_head", …)` 把 pose_head 加进了内置注册表（HEAD 版本该文件里 pose_head 计数为 0）；而 test_op_parity_operators.cpp 从 HEAD 到工作区都没有任何 pose_head 的 builder 覆盖（两版 grep 均为 0 命中）。本轮没有触碰 lower.cpp、registry.cpp、registry.h 或该测试文件，融合开关对该用例零影响（该用例不编译 office 图、不注册融合规则）。**判定：属用户并行改动的既有缺口，不是 T9 回归**；本轮未修（禁区：不改 registry 注册面、不替用户补 builder）。
- S5 文档里有一处我无法独立复核的既有矛盾（R1 遗留风险 1）未能闭环：`aaf06e9a7a6677b5`（old/t6_fusion_arm 的 operators+onnx+fusion 口径）与 `5952f002b21f1ab6` 在「plan_hash 依赖 rule_set_version」的机制下看起来互相矛盾。本轮实测证明 bench 缺省 budget=2 就是 `5952f002b21f1ab6`，因此**矛盾点在 aaf06e9a 那个旧记值本身，不在 bench 台账**；但 aaf06e9a 出自 old/ 历史日志，我未重建当时的注册表复现它，故未在文档里改写或删除该值，只在 gpu_backend.md 的 T9 引注里明确 bench 两档的当前实测值。
- docs/ 下还有并发写者的改动（rhi/vulkan、examples/灵渠、cv/stereo 等 50+ 份 .md）与本轮无关，未触碰、未回滚。`docs/compose/checkpoints/s-44fa8b5bcb/` 出现 12 个 `D`（删除）条目，**不是本轮所为**（本轮只写 %TEMP% 下的检查点与 docs/开发手册 的 v3 手册页），已在工作区纪律内如实登记、未做恢复。
- 未做 GPU fp16 轨的融合后复跑（T2 检查点 §遗留风险提到「fp16 链一致性未取证」）：本轮 test_gpu_net_fusion_parity 只跑 fp32 整网档，demo DX12 臂未跑。属 T2 就挂着的取证缺口，非本轮 S1-S7 要求项。

## 遗留风险
- test_op_parity_operators 的 pose_head builder 缺口会持续让该 target 红：用户并行改动已把 pose_head 推进内置注册表，但 13 键对拍框架没跟上。任何「全回归必须 19/19 全绿」的验收口径都会在这里卡住——需要用户裁定是补 builder（扩到 14 键）还是把 pose_head 从该用例的覆盖率断言里豁免。
- 整网融合阈值仍未裁定：T9 批实测 max_abs=1.90735e-05 恰好 ≤ 2e-5，但历史批曾 3.8147e-05。豁免继续按「挂账 + 单次豁免」处理，**不得**因为这一批恰好没超门就宣称整网位级或整网有门——换一张图/换预算/换 GPU 档都可能翻红。
- demo 与 acceptance 的帧校验和现在绑定在「融合缺省开 + 注册了融合规则」这一组合上：若将来有人只翻开关不加注册（回到改法 A），或把注册挪走，校验和会静默回到旧值而 demo 的「与台账基线一致=N/N」会变成 0/N —— 该失败模式不会报编译错，只会在运行期汇总行暴露。
- bench 侧的安全完全依赖 bench_inference_v1v2.cpp:1339 那一行显式赋值 `opts.enable_fusion = fusion_arm`。若后续有人把该行删掉或改成「仅置真」，缺省翻 true 会立刻污染 bench 两档 hash（5952/bb00），而 C10 约束禁止改 bench 断言，届时会出现「bench 红了但不许改断言」的僵局。
- 文档台账现在是新旧值并列的形态，体量变大；后续若再有台账换代，容易漏改其中一侧。建议下次换代前先 grep 旧值全集（3438dcde6ccf0240 / 041c8bda42cf7007 / 680b0be2f26cef6b / 15335827622202720576 / 0x850188d44681d62d）确认无遗漏。
- R1 遗留风险 1（aaf06e9a7a6677b5 vs 5952f002b21f1ab6）仍未闭环，acceptance.md 与 gpu_backend.md 里该旧记值仍在原处。质量轮若做台账一致性审计，这一条会被再次提出。

## 下一步建议
质量轮独立复核建议按此顺序：①复跑 19 target 并**单独裁定** test_op_parity_operators 的 pose_head 缺口归属（预期与本轮同结论：非 T9 引入）；②复跑 bench 两档确认 5952/bb00 与两个 bitmap 逐字不变；③逐条比对 7 个台账点的新旧值（本检查点已列表），并确认 test_pose_e2e 的 nodes==38 / nodes_bound==38 仍成立；④核对 test_net_fusion_common.h 与 test_gpu_net_fusion_parity.cpp 原定义是否**逐字**等价（本轮只加了 inline 与 namespace 包装）；⑤确认 CPU 整网档新断言的 525 位置数口径合理（160 输入），必要时要求改成按输出元素数推导而非硬编码；⑥文档侧抽查 parity.md §9.4 / acceptance.md §7-7 / demo.md 进制说明表三处，确认没有把「整网豁免」误写成「整网有门」。
