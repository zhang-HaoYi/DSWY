# v3/frontend/onnx（ONNX → IR，v3 规则驱动 matcher + 标准导出）

> 模块文件：include/AI/neural_network/v3/frontend/onnx/matcher.h（v3 matcher 入口）、src/AI/neural_network/v3/frontend/onnx/matcher.cpp（实现）、src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp（前端管道）、include/AI/neural_network/v3/frontend/onnx/export_ir.h（IR→ONNX 导出）
> 职责：标准 ONNX **直接 lowering 到 IR**（不落盘中间 ONNX）；结构匹配由 **v3 自有 matcher** 完成并由注册表 `OnnxRuleDesc::pattern` 驱动（**不调用 v1 ultralytics_recognizer**）；单/多图输入按源图边绑定并去重、多输出 lowering；标准 ONNX 导出（多输出、canonical 化 metadata、复合算子 c2f/sppf/detect_head/pose_head **全部标准域展开**、**单 ONNX 标注协议**）与 IR→ONNX→IR round-trip（含 det+kpt 双输出 pose 回读）。
> 构建目标：`ai_neural_network_v3_frontend`（target 前缀 `mylib_`，src/AI/neural_network/CMakeLists.txt:189）
> 交叉链接：[frontend_json.md](./frontend_json.md)、[compile.md](./compile.md)、[registry.md](./registry.md)、[ir.md](./ir.md)、[multitask.md](./multitask.md)

## 目录

- [1. 管道（全程内存）](#1-管道全程内存)
- [2. 规则驱动 matcher（C6 / T5-A）](#2-规则驱动-matcherc6-t5-a)
- [3. 命名规范化与端口序](#3-命名规范化与端口序)
- [4. CBS 折叠（规则化，不翻 operator_fusion）](#4-cbs-折叠规则化不翻-operator_fusion)
- [5. 权重：按名字+形状配对与回填](#5-权重按名字形状配对与回填)
- [6. 支持形态与明确不支持](#6-支持形态与明确不支持)
- [7. 错误码](#7-错误码)
- [8. 测试索引](#8-测试索引)
- [9. 实测取证](#9-实测取证)
- [10. 与 v1 识别器的关系（T5 已解除委托）](#10-与-v1-识别器的关系t5-已解除委托)
- [11. 标准 ONNX 导出与 round-trip](#11-标准-onnx-导出与-round-trip)

## 1. 管道（全程内存）

| 步骤 | 实现位置 | 说明 |
|---|---|---|
| ① ONNX 解析 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:365 | 自研 `parser::onnx::parse_from_file`；路径按 **UTF-8** 传（parser 内部转宽字符），错误 ⇒ V3C1020 |
| ② v3 结构匹配 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:251 | 调 `match_onnx_model`（v3 matcher，规则驱动）；**不调用 v1 识别器**；失败 ⇒ V3C1021 + 未识别节点清单 |
| ③ 规则契约闸门 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:263 | 匹配结果每个内部算子必须在注册表登记 onnx_expand 规则；缺失 ⇒ V3C1022（与 matcher 内部 pattern 校验双保险） |
| ④ 配置→IR 搬运 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:270 | 与 JSON 前端同一 `lower_network_config`；保证端口序/outputs 语义同源 |
| ⑤ 图输入绑定/去重 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:280 | `bind_graph_inputs`：按源图边把每个源节点 input_00 绑到正确的图输入 value；同一图输入只留**一个** IR 输入；真实名字 + 声明序（§6.2） |
| ⑥ 多输出顺序还原 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:289 | 多输出时按 ONNX graph.output 声明序重排 IR.outputs（匹配器记录源输出 → 内部算子） |
| ⑦ canonicalize | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:312 | 与 JSON 前端同一实现（`canonicalize_ir`：`n00…`/`v_nXX`/IR.name=network） |
| ⑧ 权重装载 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:321 | 匹配权重按 canonical 节点名装进 `by_source` 索引后写入 `WeightBundle`（按名字配对，不依赖发射序） |

**不落盘**：ONNX 前端管道中没有任何 `to_file` / `save_recognized_onnx` / `ofstream` 调用；测试用源码 grep + 目录清单断言（禁用写盘标记清单见 tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:695）。标准导出走独立模块且由调用方显式给路径（§11）。

## 2. 规则驱动 matcher（C6 / T5-A）

T5 起结构识别由 **v3 自有 matcher** 完成（include/AI/neural_network/v3/frontend/onnx/matcher.h:134 的 `match_onnx_model`），匹配骨架由注册表 `OnnxRuleDesc::pattern` 推导：

| 项 | 说明 | 位置 |
|---|---|---|
| matcher 入口 | `match_onnx_model`：ONNX model + 注册表 → `matched_network`（内存 config + 权重 + 图输入清单） | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2878 |
| 规则序列推导 | `verify_rule_sequence`：CBS = conv2d/batch_norm/silu 三条规则 pattern 拼接；c2f/sppf 由 CBS 原子 + 复合 pattern；detect_head 的 DFL/出口原子必须在 pattern 内 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:429 |
| 图输入形态核对 | `check_graph_inputs`：真实名字/声明序 + 一个图输入只能作为源节点首输入 + 未被消费/混合形态确定性拒绝 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:487 |
| 图输入清单 | `matched_network::inputs`（真实名字 + 消费者内部算子名），供前端绑定与去重 | include/AI/neural_network/v3/frontend/onnx/matcher.h:130 |
| 规则 matcher/expander 键 | `OnnxRuleDesc::matcher = "v3.match.<op>"` / `expander = "v3.expand.<op>"`（进快照 ⇒ RuleSetVersion 可区分） | include/AI/neural_network/v3/registry/registry.h:157 |
| 内置登记 | `add_onnx_rule` 统一写 matcher/expander 键 | src/AI/neural_network/v3/registry/builtin_rules.cpp:286 |
| pattern 参与匹配 | 删掉 c2f pattern 的 `Split` ⇒ 官方模型被确定性拒绝并报「pattern 缺少标准算子 Split」（拒绝细节见 src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2731） | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:362 |

**分派口径（措辞更正）**：pattern 由规则声明（`OnnxRuleDesc::pattern`），**分派按内部算子 op_key**——`verify_rule_sequence` 的 if 链按 `op_type` 分形态，未覆盖的 op_key ⇒ V3C1022「matcher 键未知」（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2801）。`matcher` / `expander` 字段是**快照声明键**（进 RuleSetVersion），不是运行期分派依据。

**grep 证据**：`src/AI/neural_network/v3/frontend/onnx/` 下无 `ultralytics_recognizer` 引用（t5_v3_logs/evidence_summary.txt 的 A 项闭环记录）。v1 识别器文件零 diff。

## 3. 命名规范化与端口序

与 JSON 前端共用 `canonicalize_ir`（src/AI/neural_network/v3/frontend/frontend.cpp:65）：

- 节点名 `n00…`、节点输出 `v_nXX`、图输入 `input`、`input_1…`（按「首个消费者 canonical 序, 源名」排序）、`IR.name=network`；
- **图输入真实名字不丢**：lowering + `bind_graph_inputs` 先把 IR 图输入按源图 `graph.input` 的**真实名字与声明序**命名（同一输入喂多个源节点时只留一个 value），canonicalize 再统一改名以保两前端同 hash；真实名字与顺序保留在 `FrontendDiagnostics::source_inputs`（include/AI/neural_network/v3/frontend/frontend.h:58）与 `CanonicalMap::value`（canonical → 源名，src/AI/neural_network/v3/frontend/frontend.cpp:270）；
- DFS 从 `outputs` 声明序出发、按端口名有序递归 ⇒ 只依赖图边与端口序，不依赖 ONNX 原值名（官方 `/model.0/conv/Conv` 与 JSON `conv_1` 因此对齐）；
- 端口序来源：matcher 写出的 `NetworkConfig.connections` 全部 `input_index=-1`，列表序 = ONNX 节点输入序 = v1 `DAGBuilder` 口径；JSON 侧同序（两前端同图时 IR 逐字节一致）。

## 4. CBS 折叠（规则化，不翻 operator_fusion）

CBS（Conv→[BN]→SiLU）在**两条前端**都以 3 个独立算子进 IR（conv2d / batch_norm / silu），随后由编译期**注册表融合规则**折叠：

| 项 | 内容 |
|---|---|
| 规则 | `fold_cbs_conv_bn_silu`，pattern `{conv2d, batch_norm, silu}` → `conv_bn_silu`（src/AI/neural_network/v3/registry/builtin_rules.cpp:306） |
| 校验 | `validate_conv_bn_silu` 按名字读 `out_channels`/`num_features` 并要求相等（src/AI/neural_network/v3/registry/builtin_rules.cpp:33） |
| 为什么不是翻布尔 | v1 `DAGBuilder` 只在 `operator_fusion==true` 时折 CBS；V3 的解法是两条前端都走同一注册表融合规则，IR 中不存在 `operator_fusion` 字段（C11） |
| 折叠效果 | 37 节点 → 23 节点，`conv_bn_silu`×7；与 v1 fused 路径同口径（`fold_cbs_conv_bn_silu` 规则，src/AI/neural_network/v3/registry/builtin_rules.cpp:141；`dag` 算子数 23 断言见 tests/ai/neural_network/test_yolov8_e2e.cpp:157） |
| 源 BN 的 `eps`（T9） | `BatchNormalization.epsilon` 属性 → IR `batch_norm` 参数 `eps`（可选 float64；仅当值 ≠ 缺省 1e-5 时写键，src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2415）；导出端把 `eps` 写回 `epsilon`（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:386）。缺省 eps 不写键 ⇒ 既有 JSON/ONNX 计划 `ir_hash` / `plan_hash` 口径不变；IR→ONNX→IR 保留非缺省 eps（tests/ai/neural_network/v3/test_op_parity_fusion.cpp:484），细节见 [parity.md](./parity.md) §7.1 |

## 5. 权重：按名字+形状配对与回填

| 载体 | 位置 | 说明 |
|---|---|---|
| `WeightTensor` / `NodeWeights` / `WeightBundle` | include/AI/neural_network/v3/frontend/frontend.h:72 | canonical 节点名 → `params`（与 `parameters()` 同序）+ 递归 BN running 统计 |
| `bind_frontend_weights` | include/AI/neural_network/v3/frontend/weight_bind.h:49 | 按 canonical 名配对；逐张量校验元素数、应用 `weight_axis_perm`、回填 BN running 统计；T9 起 `plan.fusions` 非空时按溯源三源合成（`weight_fold`） |
| `collect_bns` | src/AI/neural_network/v3/frontend/weight_bind.cpp:30 | 递归树 BN 遍历（BN 自身命中即停；复合算子按 sub_operators() DFS），与 CheckpointIO 契约同源 |
| 优先级 | include/AI/neural_network/v3/frontend/weight_bind.h:11 | compile 的 IR 参数槽注入先发生，**回填后发生并覆盖**统计 |

## 6. 支持形态与明确不支持

### 6.1 支持

- ultralytics yolov8 检测系列（三尺度 CBS/C2f/SPPF/Detect + 两次 nearest 上采样）；
- 单输出拼接形态 `output0 = [1, 4+nc, 8400]`（官方 office ONNX 实测 84 = 4+80）；
- **pose（T2/T3 起支持，原「确定性拒绝」口径已作废）**：出口 `Concat(axis=1)` 三输入 `[0]=dbox  [1]=cls(Sigmoid)  [2]=kpt` 时，kpt 分支整段（cv4 三尺度 CBS + 逐尺度 Reshape/Concat/Slice/Mul/Add/Sigmoid + 末 Reshape，实测 50 个源节点）被 `recognize_kpt_branch` 完整识别并吸收为**单个 `pose_head` 节点**，与 `detect_head` 并列发射、共用三尺度 deps（形态判据 src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1562、识别入口 src/AI/neural_network/v3/frontend/onnx/matcher.cpp:971、发射 src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1854）；库内魔改 pose 资产实测 `lower_onnx_file ok=1 nodes=38 outputs=2`（`v_n36=detect_head`、`v_n37=pose_head`）；**T2 修复轮补齐双输出形态**：`graph.output.size()==2` 且一路为 2 输入检测出口 `Concat(dbox, cls_prob)`、另一路为 `Reshape[0|1, 3K, -1]` 的 kpt 根时，两路分别识别为 `detect_head` / `pose_head` 并回填 `source_outputs` 声明序（导出件即此形态，见 §11）；契约与不支持面见 §6.3/§6.4；
- **多输出 ONNX 导入**：`graph.output.size() > 1` 时，命中「det+kpt 双输出 pose 形态」（2 输出；一路 2 输入检测出口 `Concat` 且 cls 侧为 `Sigmoid`，另一路为 `Reshape[0|1, 3K, -1]` 的 kpt 根）走 `recognize_detect_head(detect_out, kpt_out)` 发射 `detect_head` + `pose_head`（T2 修复轮）；其余多输出逐输出发射数据流叶子（CBS/Concat/Resize），保持 ONNX 声明序（src/AI/neural_network/v3/frontend/onnx/matcher.cpp）；`detect_head` 不是可逐叶发射的形态：多输出图上 detect 结构（非 pose 双输出形态）会走通用叶子路径并在 DFL 解码段确定性拒绝（T12 口径更正见 §6.2；用例名 `detect_model_with_extra_graph_output_rejected`）。**本版本没有专门的「detect_head 多输出拆分张量」识别路径**；pose 双输出形态由 `test_pose_head_export`（合成 K=2 与真实魔改 pose 资产）覆盖。
- **多图输入导入（P1）**：`graph.input` 的真实名字与声明序保留；每个源节点按源图边绑定到它消费的图输入；**同一图输入喂多个源节点时 IR 只建一个输入（去重）**；两输入/一输入喂两源两类形态实测可编译+可执行（tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:391 / :468）；
- 多输出形态在 IR/ExecPlan 层完全支持（tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:232 / :351 两形态取证：`single_output_concat_form` / `multi_output_form`）。
- **独立 BN 的 epsilon 入 IR**（`batch_norm.eps` 参数；非 1e-5 才写键，缺省按 v1 的 1e-5）；**复合算子（c2f/sppf/detect_head）内部 BN 的 epsilon 固定 1e-5、不可注入**，源模型非缺省时前端确定性拒绝（V3C1021，报文含节点名与实测 eps），绝不静默按 1e-5 计算（哲学修复轮 M2，见 §6.2）。
- **单 ONNX 导出支持全部复合算子为标准域子图（T12；T4-A/T4-B1/T4-B2）**：`c2f`（T4-A）、`sppf`（T4-B1）、`detect_head`（T4-B2）都导出为**标准算子子图**（Conv / BatchNormalization / Sigmoid / Mul / Split / Add / MaxPool / Reshape / Transpose / Softmax / Concat，逐层对齐算子 setup/forward），导出件里**没有任何自定义域节点**（`OnnxExportReport::custom_nodes` 恒 0，opset_import 不含 `com.mylib.v3`）。导出件同时携带标注协议（tasks/head spec/后处理链/位图声明），见 §11.1。

### 6.2 明确不支持（确定性拒绝，不猜、不落盘）

| 形态 | 结果 | 位置 |
|---|---|---|
| detect_head 的多输出拆分张量（**无专门识别路径**：本行只指 detect 多输出**拆张量**形态——多输出图上 detect 结构在 DFL 解码段 `Mul` 处因「不是 SiLU 形态」确定性拒绝，用例名已按真实原因更正；pose 不走这条路径，它以三输入 `Concat` 形态被 `pose_head` 支持，见 §6.1） | V3C1021 + 未识别清单 | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:554 |
| 图输入与算子输出**混合**作为同一节点输入（图输入非源节点唯一数据输入） | V3C1021 + 节点/输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:548 |
| 一个节点同时吃**两个图输入** | V3C1021 + 节点/输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:520 |
| 图输入不在节点**首输入位**（lowering 只绑 input_00） | V3C1021 + 节点/输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:525 |
| 图输入**未被任何节点消费** | V3C1021 + 输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:503 |
| 允许集合外的标准算子 | V3C1021 `unsupported_op` + 节点清单 | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:369 |
| 顶层裸 Conv / 非登记形态叶子（含「图输入直接当 graph.output」） | V3C1021 + 节点清单 | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:418 |
| 四尺度（P2）detect、yolov8-**seg** 官方模型、其他 backbone、动态 batch>1、分组/膨胀卷积、非 nearest 上采样（**pose 已从本行移除**：三输入出口由 `pose_head` 支持，§6.1；原生 17 点官方资产未入库，支持面证据为库内魔改 pose + 受控图形手术 fixture，见 [acceptance.md](./acceptance.md) §10） | V3C1021 / V3C1022 | 同 matcher 各形态闸门 |
| **复合算子内部 BN 的 `epsilon ≠ 1e-5`**（c2f/sppf/detect_head 的 CBS 内 BatchNormalization；哲学修复轮 M2） | V3C1021 + 节点名/实测 eps 清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp（`require_composite_bn_eps`）/ tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:548 |

不支持形态的清单都在 `FrontendDiagnostics::unrecognized`（节点名 / op_type / 原因），调用方可直接展示；失败路径不写任何文件。

### 6.3 pose_head 契约（T2 前端发射 / T3 注册表登记）

`pose_head` 是与 `detect_head` 同款的**复合算子**（D2）：把 cv4 三尺度 CBS + 图内 `kpts_decode` 段整段吸收成一个 IR 节点，det 侧零改动。

| 项 | 口径 | 位置 |
|---|---|---|
| 形态判据 | 出口 `Concat(axis=1)` 恰 3 输入 ⇒ `pose_form`；第三路必须被 `recognize_kpt_branch` 完整识别，识别不了**不做弱条件放行**（确定性拒绝 + 节点清单） | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1562 / src/AI/neural_network/v3/frontend/onnx/matcher.cpp:971 |
| 发射与参数 | `add_op("pose_head", deps)` 与 detect_head 并列（同一组三尺度 deps），参数 `kpt_channels` / `kpt_shape` / `strides` / `in_channels_list` / `decode_folded=true` / `branch_depth` / `cbs_channels` 共 7 项，**全部无条件写出**（新增算子每个键都是 schema 必填构造项，不存在「不写键=兼容结构」的分支） | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1854 / src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1871 |
| 权重序 | 30 个权重张量按「cv4 逐尺度 CBS×n + 1×1 尾」逐尺度推入，序与 detect_head 同构（`cbs_channels` 为 **scale-major** 展平，每尺度 `branch_depth` 项，末层 = 3K） | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1874 |
| 注册表契约 | `OperatorDesc`：`params_schema` 7 项**全 required**、`backends={"cpu"}`、`gpu_backends` 空、**operator 级 `snapshot_visible=false`**（⇒ 不进 `rule_set_version`，既有 5 个 plan_hash 逐字不变） | src/AI/neural_network/v3/compile/lower.cpp:370 |
| 参数语义校验 | `pose_head_shape_fn`：`kpt_shape=[K,3]` 且 `kpt_channels==3K`（K 无关）、`strides`/`in_channels_list` 各 3 项、`decode_folded` 必须 true、`cbs_channels` 长度 = `branch_depth×3` 且逐尺度尾层 = 3K；任一不符 ⇒ 确定性拒绝（`shape_mismatch`/V3IR3001 族） | src/AI/neural_network/v3/compile/lower.cpp:177 / src/AI/neural_network/v3/compile/lower.cpp:378 |
| 图输出派生 | `lower` 的 outputs 派生按 `op_key` 收集：`detect_head` 在前、`pose_head` 在后；det-only 图（无 pose_head）走同一分支，字节不变 | src/AI/neural_network/v3/compile/lower.cpp:587 |
| onnx_expand 规则 | `v3.match.pose_head` / `v3.expand.pose_head` 登记在 `lower.cpp`（`builtin_rules.cpp` 不在该轮允许面），规则随所属算子的 `snapshot_visible` 一起隐藏；**T2 修复轮起标准域导出实现落在 export_ir.cpp**（CBS 分支 + 逆解码段全部标准算子展开，见 §11.1），expander 键本身仅作注册表存在性声明 | src/AI/neural_network/v3/compile/lower.cpp:387 / src/AI/neural_network/v3/frontend/onnx/export_ir.cpp |
| 前端负例 | 末路不可识别 ⇒ `V3C1021[unrecognized_pattern]`（第三路不是 Reshape）；删 kpt 末段 Reshape 目标形状常量（缺 `kpt_shape`）⇒ `V3C1021[bad_tensor]` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:577 / tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:602 |

### 6.4 已解码约定（C7：解码不重复执行）

| 约定 | 内容 | 位置 |
|---|---|---|
| 输出布局 | `pose_head` 输出 **3D `[N, 3K, A]`**（N 取输入批，实跑 N=1；A = 三尺度 anchor 累加，实测 8400），通道序 `k0_x,k0_y,k0_vis,k1_x,…` | src/AI/neural_network/operators/pose_head_operator.cpp:416 |
| 坐标已是 letterbox 像素 | 图内完成 `x=(2*pred+col)*stride`、`y=(2*pred+row)*stride` ⇒ 下游不得再做 dist2bbox/DFL 反算 | src/AI/neural_network/operators/pose_head_operator.cpp:454 |
| vis 已 sigmoid | 图内一次 `sigmoid(vis)`，值域 (0,1)；**下游不得再 sigmoid** | src/AI/neural_network/operators/pose_head_operator.cpp:414 |
| 载体参数 | `decode_folded=true` 是该约定的图上载体；`decode_folded=false` 被 `pose_head_shape_fn` 确定性拒绝 | src/AI/neural_network/v3/compile/lower.cpp:245 |
| 负向自检 | `check_vis_not_resigmoided` 断言 gather 取出的 conf 与 raw 存储 vis **逐位相等**（传入已 sigmoid 的 vis 时不做任何二次变换）；`check_decode_op` 要求 det 侧走 DFL 而 kpt 侧不走 | src/AI/neural_network/v3/run/processors/decode.cpp:211 / include/AI/neural_network/v3/run/processors/decode.h:176 |
| 消费侧 | `merge_det_kpt` 的 3D 路径只在「计划含 pose_head 且 `decode_folded=true`」时走已解码直取；4D 走旧逐像素 gather；矛盾 ⇒ `V3P1001` 确定性失败 | include/AI/neural_network/v3/run/raw_merge.h:100 |

> 原生 17 点 fixture 的口径（受控图形手术、数值不当原生真值、K 无关性仅形式成立、三处标注不得撤）以 [acceptance.md](./acceptance.md) §10 为主落点。

## 7. 错误码

| 前缀 | 触发 | 位置 |
|---|---|---|
| `V3C1020` | ONNX 文件解析失败（路径/格式） | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:365 |
| `V3C1021` | ONNX 结构匹配失败（不支持算子/图形态/图输入形态/未识别节点）；诊断携带节点清单 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:251 |
| `V3C1022` | 注册表缺 onnx_expand 规则 / pattern 与观察序列不一致 / matcher 键未知 / canonicalize 失败 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2801 |
| `V3C1023` | 任务配置（task_config JSON）解析失败：非对象/缺 `tasks[]`/缺字段/类型不符/文件打不开/head spec 应用失败 | src/AI/neural_network/v3/frontend/json/task_config.cpp:86 |
| `V3C1030` | 导出：支持面外节点（如 nms；c2f/sppf/detect_head/pose_head 都已走标准域分解，都不走本码）、IR 含 bridge、图输入数 ≠ 1、IR 无法 canonicalize、IR 无输出 | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp |
| `V3C1031` | 导出：形状推导失败（输入维不足/输出维非正/节点输出无形状/复合算子缺结构参数） | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp |
| `V3C1032` | 导出：缺权重包 / 权重槽数或元素数与结构不符 / 复合算子权重 initializer 形状与元素数不符 / detect_head 的 `block_order=reg_first`（标准子图不承载 raw 块顺序，见 §11.1）/ pose_head 结构参数不自洽（`decode_folded=false`、`kpt_shape` 非 `[K,3]`、`kpt_channels!=3K`、`strides` 非三尺度严格递增、`in_channels_list` 非三尺度、`branch_depth`/`cbs_channels` 长度不符、尾层 != 3K、权重槽数不符、特征图尺寸与输入维/stride 不自洽或图输入维非静态） | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp |
| `V3C1033` | 导出写盘失败（自研 writer 报错） | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:802 |
| `V3W1001`-`V3W1004` | 回填：缺同名节点 / 参数个数不等 / 形状不符 / 轴置换非法 | include/AI/neural_network/v3/frontend/weight_bind.h:14 |

错误码总表见 [compile.md](./compile.md) §5。

## 8. 测试索引

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `office_onnx_vs_json_same_ir` | tests/ai/neural_network/v3/test_frontend_onnx_parity.cpp:291 | 官方 ONNX vs 手写 JSON：节点/typed params/端口/outputs/value 逐字段相等；`ir_hash`/`plan_hash` 相同 |
| `weights_onnx_vs_json_checkpoint` | tests/ai/neural_network/v3/test_frontend_onnx_parity.cpp:438 | 两臂权重逐项：354 张量 / 3,173,072 元素 memcmp=0 |
| `cbs_fold_both_frontends` | tests/ai/neural_network/v3/test_frontend_onnx_parity.cpp:554 | 两前端 37→23、`conv_bn_silu`×7、融合 plan_hash 相同 |
| `recognizes_official_model_via_rules` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:338 | v3 matcher 独立识别：37 节点 / 262 源节点全消费；快照含 `v3.match.*` / `v3.expand.*` |
| `broken_c2f_pattern_is_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:363 | c2f pattern 缺 Split ⇒ V3C1022 + 未识别清单（pattern 参与匹配） |
| `missing_rules_v3c1022` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:380 | 空注册表 ⇒ V3C1022 |
| `multi_input_two_sources_bound_and_executed` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:392 | 两图输入各喂一源节点：IR 恰好 2 个图输入、`in_a`/`in_b` 名字与序正确、边绑定正确、解释器执行 diff=0 |
| `shared_input_dedup_single_ir_input` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:469 | 同一图输入喂两个源节点：IR 恰好 **1** 个图输入（去重）、两源共享同一 value、执行 diff=0 |
| `detect_model_with_extra_graph_output_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:538 | 官方 detect 图追加图输出 ⇒ 多输出逐叶路径下 DFL 解码段 `Mul`（非 SiLU 形态）确定性 V3C1021 + 清单（**不是** dedicated 拆张量检查；T12 更名并降级表述） |
| `pose_exit_concat_third_path_unrecognized`（T7） | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:577 | pose 出口 `Concat` 第三路改成 `Mul` ⇒ `V3C1021[unrecognized_pattern]`「第三路不是 Reshape」+ 未识别节点清单（识别不了不弱条件放行） |
| `pose_missing_kpt_shape_constant_rejected`（T7） | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:602 | 删 kpt 末段 Reshape 目标形状常量（缺 `kpt_shape`）⇒ `V3C1021[bad_tensor]`「目标形状不是整型常量」；本用例与 main 的 `[SKIP]`+77 前置分支同文件 |
| `single_output_concat_form` | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:232 | IR→ONNX→IR 单输出拼接：图同构、权重逐位、plan_hash 相同、metadata canonical hash 断言 |
| `multi_output_form` | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:351 | 多输出导出/导入：2 输出、图同构、权重逐位、metadata canonical hash 断言 |
| `export_surface_rejections_v3c1030` | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:441 | 导出正例（本原语集合）+ 反例：支持面外算子 `nms` ⇒ V3C1030 + 节点清单；多图输入 ⇒ V3C1030（T12 起复合算子不再走本码；c2f/sppf 的标准域正向导出见下行） |
| `unsupported_multi_input_forms_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:443 | 图输入混合 / 一节点吃两图输入 / 未消费图输入 / **不在首输入位**（T12 补第 4 类）⇒ V3C1021 + 节点/输入名清单 |
| `sppf_bn_epsilon_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:536 | 完整合成 sppf：cv1/cv2 非缺省 ε ⇒ V3C1021（含算子名+节点名+实测 eps）；缺省 ε 正常 lowering（T9 残余②/T12） |
| `detect_head_bn_epsilon_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:587 | 官方 office 检测头分支注入 BN：ε≠1e-5 ⇒ V3C1021（detect_head + eps）；ε=1e-5 ⇒ 正常 lowering、IR 37 节点（T9 残余②/T12） |
| `c2f_standard_decomposition_parity_shortcut` / `..._plain`（T4-A） | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:924 / :968 | c2f 标准域分解：`custom_nodes=0`、算子集合含 Conv/BN/Sigmoid/Mul/Split/Concat/Add、重导入回吸成 1 节点、完整张量 `max_abs=0` |
| `sppf_standard_decomposition_parity`（T4-B1） | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:1060 | sppf 标准域分解：`custom_nodes=0`、算子集合含 Conv/BN/Sigmoid/Mul/**MaxPool**/Concat（12 个标准节点）、重导入回吸成 1 节点、`ir_hash`/`plan_hash` 不变、完整张量 `max_abs=0` |
| `detect_head_standard_decomposition_parity_depth1` / `..._depth3`（T4-B2） | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:1205 / :1239 | detect_head 标准域分解（分支深度 1 / 3 两形态）：三路 custom 统计（导出报告 / 读回 domain 非空 / opset 声明）全 0、算子集合含 Conv（+BN/Sigmoid/Mul 于深度 3）/Reshape/Transpose/Softmax/Concat、导出节点数 33 / 81 逐层对上、重导入回吸成 1 个 detect_head 节点（IR 10→10）、`ir_hash`/`plan_hash` 逐字不变、完整张量 `max_abs=0` |
| `synthetic_pose_two_output_roundtrip`（T2 修复轮） | tests/ai/neural_network/v3/test_pose_head_export.cpp | 合成 det+kpt（K=2、branch_depth=3、三尺度通道 8/12/16、64 输入）：导出件 **0 自定义域**、73 节点、2 输出 `[1,8,84]`/`[1,6,84]`、算子含 Conv/BN/Sigmoid/Mul/Reshape/Concat/Slice/Add、恰好 2 个 Slice + 1 个 Add；回读得到 pose_head/detect_head 且 7 项 pose 参数逐项相等、`ir_hash`/`plan_hash` 同值、权重逐位、两输出 `max_abs=0` |
| `metadata_tasks_and_species_slots`（T2 修复轮） | tests/ai/neural_network/v3/test_pose_head_export.cpp | det/kpt 任务声明进 `mylib_tasks_json`：tasks[] 名称/kind/outputs/post_processor 与 IR 一致；kpt `head_spec.params.species_slots=[-1,-1,0,1]` 保留、`derived=true`、`kpt_shape=[1,3]`、`kpt_channels=6`、class 2/3 的 `class_kpt_offset`/`class_kpt_channels` 与槽位一致 |
| `real_pose_asset_export_and_reimport`（T2 修复轮） | tests/ai/neural_network/v3/test_pose_head_export.cpp | 真实魔改 pose 资产：IR 38 节点/2 输出 → 导出 318 节点、0 自定义域、415 initializer；回读 38 节点、`ir_hash` 逐字相同、权重逐位、pose_head 参数相等；同一 640 输入两输出 `max_abs=0` |
| `standard_pose_preset_export_roundtrip`（T2 修复轮） | tests/ai/neural_network/v3/test_pose_head_export.cpp | 标准 pose 预设（`YOLOV8N_POSE_JSON`，K=17/51 通道、detect nc=2）经 `lower_json_config` → 导出 321 节点/0 自定义域/2 输出 → 回读 `ir_hash`/`plan_hash` 同值、pose_head 参数 `kpt_shape=[17,3]`/`kpt_channels=51` 逐项相等、两输出 `max_abs=0` |
| `training_one_epoch_snapshot_export`（T2 修复轮） | tests/ai/neural_network/v3/test_pose_head_export.cpp | 辣椒苗 DSWY 真实数据训练 1 轮：Artifacts 写出 `_best` 快照 + 主产物 + `_final`（均成功，无 V3TR1027）；metadata tasks kpt `species_slots=[0,1,2]`、`kpt_channels=9`；导出件经 v3 前端回读（pose_head 7 参数含 `kpt_shape=[3,3]`、`strides=[8,16,32]`）、重编译并前向成功 |
| `office_real_asset_single_onnx` | tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:397 | office 37 节点 → 单 ONNX：**自定义域节点数 0**（C2f/Sppf/DetectHead 全部标准分解）、initializer 元素=权重+Resize scales+DFL anchor、标注协议键、输出 dims `[1,84,8400]` |
| `synthetic_det_kpt_single_onnx` | tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:524 | 合成 nc=4 det+kpt → 单 ONNX：tasks/head spec/位图标注逐字段、输出声明序、自定义域节点数 0、initializer 27 条（含 4 个整型形状常量）、两次导出字节一致 |
| `bitmap_space_and_max_pool2d_single_onnx`（T12） | tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:725 | 位图空间正向：IR value 显式声明 channel/spatial/gemm ⇒ `plan.bitmap.entries` 逐节点一致、导出 `space` 非 none；同时覆盖 **max_pool2d** 本原语导出（MaxPool + kernel_shape/strides/pads/ceil_mode、checker PASS） |

## 9. 实测取证

2026-11-15 T5 实现轮 + 修复轮（t5_v3_logs/matcher_rules.out、roundtrip4.out、r2_test_*.out）：

| 项 | 值 |
|---|---|
| v3 matcher 官方识别 | nodes=37，source_nodes=262，consumed=262，unrecognized=0 |
| 两前端同 IR（T3 基线不退化） | JSON = ONNX，plan_hash=`bb0067336ec62d80`（同一注册表；~~实现轮中间日志的 `969dca6530f92a38`~~ 为 14:59 中间值，最终口径为 `bb00…`）。**T9 复核：逐字未变**——该臂注册表不含融合规则，`enable_fusion` 缺省翻 `true` 对它零影响（T9 实跑 ledger 的 onnx_parity 行仍为 `bb0067336ec62d80`） |
| CBS 折叠 | 两前端 37→23，`conv_bn_silu`=7，fused plan_hash 相同（T9 起 `enable_fusion` 缺省 `true`，显式 `false` 可关；融合规则仍需注册表声明，见 [registry.md](./registry.md) §4） |
| 权重逐项 | 354 张量 / 3,173,072 元素 memcmp=0；回填 240 张量 / 57 BN memcmp=0 |
| 单输出 round-trip | graph_diff=0，ir_hash=`10553db8d8191dc6` 两侧相同，权重 18 张量/386 元素 mismatch=0，plan_hash 相同 |
| 多输出 round-trip | graph_diff=0，ir_hash=`ede211a22a3b3b0d` 两侧相同，权重 mismatch=0，plan_hash 相同 |
| metadata（P2） | `mylib_ir_hash` == 导入后 canonical `ir_hash`（10553db8… / ede211a2… 实测相等）；`mylib_source_ir_hash` = 调用方传入 IR 的哈希（fab26b3e… 等） |
| 多输入（P1） | 两输入：ir_inputs=2、map input→`in_a`、input_1→`in_b`、解释器 diff=0/896 elems；一输入两源：ir_inputs=1、两源共享 value、diff=0 |
| 导出拒绝（P2） | 复合算子清单 `[c2f_1(c2f), sppf_1(sppf), det_1(detect_head)]` ⇒ V3C1030（**T5 时代口径**；T12 起复合算子改为正向导出，T4-A/T4-B1/T4-B2 起全部标准域分解，见下表） |

取证命令：`test_frontend_onnx_matcher` / `test_onnx_roundtrip`（t5_v3_logs/r2_test_*.out）。

2026-11-18 T12 收口前置（实现轮；日志 `t12_v3_logs/`）：

| 项 | 值 |
|---|---|
| office 单 ONNX（T4-B2 实测） | IR 37 节点 → ONNX **281 节点**（**自定义域节点 0**；c2f/sppf/detect_head 全部标准分解）、initializer 361 条 / 3,173,096 元素（权重 3,173,072 + 2×Resize scales×4 + DFL anchor 16；另有 4 条整型形状常量不计入元素口径）、输出 `[1,84,8400]`、canonical `ir_hash=ae23ba85600eea4a`、`plan_hash=bb0067336ec62d80`（**与 T4-B1 口径逐字相同 ⇒ 导出形态变化不影响 IR/计划**；T12 时代的「213 节点 / 1 个自定义域节点」「44 节点 / 10 个自定义域节点」均已作废） |
| 合成 nc=4 det+kpt 单 ONNX（T4-B2 实测） | 26 节点（**0 个自定义域节点**）、27 条 initializer / 3,990 元素（权重 + DFL anchor 16；4 条整型形状常量不计元素）、2 输出声明序 `v_n04,v_n05`、det `[1,8,12288]`、kpt `[1,18,64,64]`、两次导出**字节一致**（22,374 B） |
| 外部解析（python onnx 1.23.2） | `onnx.load` + `onnx.checker.check_model` **PASS** 3/3（office / 合成 multitask / 位图空间正向件）；`CHECKS=181 FAILED=0 VERDICT=PASS`（`t12_v3_logs/external_parse_check.out`；生成命令 `python t12_v3_logs/external_parse_check.py --dir t12_v3_logs --out t12_v3_logs/external_parse_check.out`） |
| 位图声明 | version/hash 来自编译结果（office `00d2fec441a14819`；合成 `c49bc414796a51d8`）；**space 如实为 none**：office 38 项 / 合成 7 项全部 `"none"`、`spaces=[]`——根因是生产 lowering 把前端 value 的 `bitmap_space` 一律置 none（src/AI/neural_network/v3/compile/lower.cpp:342/358），且内置注册表未声明 `required_out_space`（validate 只在声明时才校验，src/AI/neural_network/v3/ir/validate.cpp:533），**不是协议缺失** |
| 位图空间非 none 正向证据（T12 质量轮 M1） | 合成 `space_maxpool_export.onnx`（IR 显式声明 channel/spatial/gemm）：`space` 4 项中 `v_n00=channel` / `v_n01=spatial` / `v_n02=gemm`、`spaces={"channel","gemm","spatial"}`、plan bitmap=`9e590e2390aca4c2`；外部脚本逐键断言 PASS（值 ∈ {channel,spatial,gemm}）；**协议支持非 none，真实前端/内置计划的 none 是声明缺失而非能力缺失** |
| T5 残留①/②/④/⑥ | 非首输入位用例已补（`conv_shift` ⇒ V3C1021）；detect 多输出用例更名并降级表述；SCALE=492 旧值已更新；多输出/多输入声明已按实际支持面更正 |

## 10. 与 v1 识别器的关系（T5 已解除委托）

T3 曾把结构识别委托给 v1 冻结识别器；**T5 起解除委托**：

1. 结构匹配由 v3 自有 `matcher` 类完成（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:267），v3 前端源码无 `ultralytics_recognizer` 引用（模块头声明见 src/AI/neural_network/v3/frontend/onnx/matcher.cpp:12；grep 证据见 t5_v3_logs/evidence_summary.txt A 项）；
2. 匹配骨架来自 v3 注册表 `OnnxRuleDesc::pattern` 与 matcher/expander 键（§2），pattern 缺失/不符即确定性拒绝；
3. 权重按 initializer/节点输入**名字 + 形状**配对（不依赖拓扑序 == 发射序）；
4. v1 识别器文件零 diff，v1/v2 生产路径不受影响（C1）。

残留（如实记录、不静默降级）：v3 matcher 的 c2f/sppf/detect_head 拓扑判定仍按 yolov8 家族结构写成（与 v1 同一支持面），不是任意图匹配器；动态 batch、四尺度、**seg** 仍确定性拒绝——**pose 已不在此列**（T2/T3 起由三输入出口 + `recognize_kpt_branch` → `pose_head` 支持，见 §6.1/§6.3；旧的「把 pose 列进拒绝面」表述作废）。

## 11. 标准 ONNX 导出与 round-trip

`export_ir_to_onnx`（include/AI/neural_network/v3/frontend/onnx/export_ir.h:77）把 IR + 权重包写成标准 ONNX：

**导出支持面（T2 修复轮口径，取代 T4-B2 的「无 pose_head」口径）**：支持面 = conv2d / batch_norm / silu / concat / upsample / max_pool2d / **c2f / sppf / detect_head / pose_head**，其中四个复合算子**全部展开为标准算子子图**（§11.1）。

**自定义域计数已归零**：本导出器不再有自定义域算子（`custom_op_type` 为空表、`custom_nodes` 恒 0、opset_import 里不含 `com.mylib.v3`）。取证方式三路同断言：①`OnnxExportReport::custom_nodes == 0`；②读回文件的 `node.domain` 非空节点数 == 0；③读回文件的 `opset_import` 不含 `com.mylib.v3`。用例 `detect_head_standard_decomposition_parity_depth1/_depth3`（§8）、`office_real_asset_single_onnx`（真实 640×640 office 资产，281 节点全标准域）与 `synthetic_det_kpt_single_onnx` 都按这三路断言。

| 项 | 内容 |
|---|---|
| 头信息 | opset 13（标准域），**不再声明 `com.mylib.v3`**（自定义域计数恒 0，声明块保留但永不写入）、ir_version 7、producer 名/版本 |
| initializer | Conv 权重/偏置、BN γ/β/μ/σ²、Resize scales、**复合算子全部权重**（c2f/sppf/detect_head/pose_head 均按内部 CBS 逐槽 + running 统计逐项；形状 + float 数据完整，全 f32）；detect_head 另带 4 条**整型形状常量**（Reshape 目标形状）与 1 条 `arange(reg_max)` 的 DFL anchor 权重；pose_head 另带 5 条整型形状常量 + 8 条 Slice 整型常量（xy/vis 各 starts/ends/axes/steps）与 3 条 float 常量（`scale2` 标量 2.0、`anchor` `[2,A]` 网格、`strides` `[1,A]` 分段步长，A=各尺度特征图 H×W 之和） |
| 计数口径 | `OnnxExportReport::initializers` = 全部 initializer 条目（含整型形状常量）；`elements` = **float 载荷元素数**（权重 + Resize scales + DFL anchor），整型形状常量不进该口径 |
| I/O dims | 图输入的 NCHW 维（`OnnxExportOptions::input_dims`）；输出形状优先取 **IR `Value.shape`**，缺失时按算子结构推导（含 c2f/sppf/detect_head/pose_head；pose_head 输出 `[N,3K,ΣH_s·W_s]`），graph.output 的 dims 写全 |
| 多输出 | `IR.outputs` 声明序原样写 graph.output（单输出拼接与多输出同一路径） |
| 不支持 | 支持面外算子（如 nms）⇒ `V3C1030` + 节点清单；bridge / 多图输入 / 不可 canonicalize / 无输出同样 V3C1030；pose_head 参数/权重/特征图尺寸不自洽 ⇒ `V3C1032`（不静默错导，见 §11.1） |

### 11.1 复合算子导出形态（T4-A / T4-B1 / T4-B2 / T12）

`c2f`（T4-A）、`sppf`（T4-B1）、`detect_head`（T4-B2）、`pose_head`（T2 修复轮）**全部展开为标准算子子图**（结构与权重序逐层对齐算子 setup/forward，不按论文猜）；四条分解都只使用标准算子，导出件再导入时由 matcher 回吸成单个复合节点。

| 算子 | 导出子图（标准域） | 权重槽序 |
|---|---|---|
| c2f | cv1 CBS(Conv 1x1 → BN → SiLU) → Split(axis=1, 2 路) → n×Bottleneck(CBS 3x3 ×2 [+ Add 残差]) → Concat(axis=1, n+2 路) → cv2 CBS | 每 CBS 4 个参数（conv w / b + BN γ / β）+ running 各 1 项；序 = `CompositeOperator::parameters()` 递归序、running 按 BN 出现序（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:846） |
| sppf | cv1 CBS(Conv 1x1 → BN → SiLU) → mp1/mp2/mp3 三连串行 `MaxPool(k, stride=1, pads=k/2)` → Concat(axis=1, `[x0, x1, x2, x3]`) → cv2 CBS(Conv 4×mid → out) | 8 个参数（cv1 的 4 + cv2 的 4）+ 2 running（cv1/cv2 各一）；`cv1_act=false` 时 cv1 只发**裸 Conv**（该形态算子内本就不建 silu 子算子、BN 已折进权重，源图重导入仍还原成同一形态），见 src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:936 |
| detect_head（T4-B2） | 逐尺度 [cls 分支, reg 分支]：深度 1 = 单层 `Conv` 1x1（带 bias）；深度 3 = CBS(3x3, pad 1) → CBS(3x3) → `Conv` 1x1（末层无激活）→ 逐尺度展平 `Reshape`（reg `[0,4*reg_max,-1]`、cls `[0,nc,-1]`）→ 跨尺度 `Concat(axis=2)` → 单份 DFL（`Reshape [0,4,reg_max,-1]` → `Transpose perm=[0,2,1,3]` → `Softmax(axis=1)` → `Conv`(1x1, 权重 `arange(reg_max)`, 无 bias) → `Reshape [0,4,-1]` = dbox）→ cls `Sigmoid` → 出口 `Concat([dbox, cls], axis=1)` | scale-major、每尺度先 cls 再 reg：深度 1 每支 (w,b) 2 个参数；深度 3 每支 CBS 的 (w,b,γ,β) ×2 + 末层 (w,b) = 10 个参数 + 2 running；序 = `CompositeOperator::parameters()` 递归序（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp） |
| pose_head（T2 修复轮） | 逐尺度分支：`branch_depth-1` 个 CBS(3x3/s1/p1) → `Conv` 1x1 尾（无激活，输出 3K 通道）→ 逐尺度 `Reshape [0,3K,-1]` → 跨尺度 `Concat(axis=2)` → `Reshape [0,K,3,-1]` → xy `Slice[0:2]`(axis=2) 与 vis `Slice[2:3]`(axis=2) → xy `Mul(2.0)` → `Add(anchor[2,A])` → `Mul(strides[1,A])`；vis `Sigmoid` → `Concat([xy, vis], axis=2)` → `Reshape [0,3K,-1]` = 节点输出 `[N,3K,A]` | scale-major：每尺度按 `cbs_channels[s*branch_depth + b]` 展开；权重序 = 每尺度各 CBS (w,b,γ,β) + running 各 1（BN 出现序），末层 1×1 尾 (w,b)；总参数 3×((bd-1)×4+2)、running 3×(bd-1)；序 = `CompositeOperator::parameters()` 递归序（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp） |

detect_head 的分解有三条必须说清的边界：

1. **结构与识别同源**：展平/DFL 的目标形状常量与 anchor 权重取 `graph_ir` 的 `detect_reg_flat_shape` / `detect_cls_flat_shape` / `dfl_reshape_in_shape` / `dfl_reshape_out_shape` / `dfl_anchor`，即 matcher `recognize_detect_head` 逐项校验的同一组函数（导出与识别不得各写一套）。
2. **block_order（raw 块顺序）不被标准子图承载**：算子 `forward_multi` 的 1D raw 拼接按 `block_order`（`cls_first` / `reg_first`）决定块序，而标准域出口固定是 `Concat(dbox(4), cls(nc))`，且识别侧不写 `block_order` 键（缺省 `cls_first`）。因此导出**只支持缺省 `cls_first`**；`reg_first` 确定性拒绝（`V3C1032`，报文写明「不静默丢 raw 块顺序」），不自行添加自定义域例外。最小替代方案（后续轮次可选）：为 raw 形态另开一条「不闭合 DFL/Sigmoid」的导出分支，或在 matcher 里补 `block_order` 的写键路径——两者都要动识别侧，不属本轮范围。
3. **解码段被吸收而非复现**：标准出口是**闭合形态**（cls 已 Sigmoid、box 已 DFL 解码），IR 的 `detect_head` 节点语义是**未解码 raw 拼接**（`forward_multi` 的输出）。因此导出件与算子前向不是逐元素同值的两条路径——数值对拍走的是「同一份权重经导出件重导入后仍是同一个复合算子」（§11.3 的 round-trip，`ir_hash`/`plan_hash` 逐字相同、`max_abs=0`）。这与识别侧登记的形态一致（builtin_rules.cpp 的 `onnx_detect_head` 规则：cls/reg 分支 + DFL 表达 + 三尺度 Concat）。

| 项 | 值 |
|---|---|
| 内部 BN 的 epsilon | 固定 **1e-5**（c2f/sppf/detect_head/pose_head 算子内部 BatchNormalization 的缺省 eps_，不可注入；与 matcher `require_composite_bn_eps` 同口径），写成显式 `epsilon` 属性 |
| pose_head 的形状/解码常量 | 逐尺度展平 `[0,3K,-1]`、展开 `[0,K,3,-1]`、xy/vis 切片规格、`2.0` 系数、anchor 网格 `[2,A]`、strides `[A]` 全部取自 graph_ir 共享函数 `pose_kpt_flat_shape` / `pose_kpt_mid_shape` / `pose_kpt_xy_slice` / `pose_kpt_vis_slice` / `kPoseKptCenterScale` / `pose_anchor_grid` / `pose_stride_values`（与 matcher 识别判据同源，导出与识别不各写一套） |
| pose_head 的导出边界 | 只支持 `decode_folded=true`（标准子图表达图内已解码：letterbox 像素 x=(2*x_raw+col)*stride、y=(2*y_raw+row)*stride、vis=sigmoid；`decode_folded=false` 确定性 `V3C1032`）；`strides` 须三尺度严格递增且与图输入维/特征图尺寸自洽（H_s=H_in/stride_s、W_s=W_in/stride_s，识别侧锚点/步长自证要求；图输入维必须静态），不自洽 `V3C1032`；matcher 分支深度仅支持 1/3（导出按 IR `branch_depth` 通用展开，回吸侧仍受 matcher 限制）；参数、权重槽、`cbs_channels` 尾层通道任一不符 `V3C1032` |
| sppf 的 MaxPool padding | `pads=[k/2]×4`、`strides=[1,1]`、`ceil_mode=0`；ONNX MaxPool 的 pads 越界位置按 -inf 参与比较，与该算子「窗口内越界位置跳过」在 p<k 时逐位等价；same padding + stride 1 ⇒ 输出 H/W 不变 |
| detect_head 的分支中间通道 | 深度 3 时取 IR `cls_branch_channels` / `reg_branch_channels`（逐尺度）；缺键或非正值按 `DetectHeadOperator::setup` 的同一公式补算（reg = max(16, in/4, reg_max)、cls = max(in, min(nc,100))，src/AI/neural_network/operators/detect_head_operator.cpp:349）；通道与权重元素数不符 ⇒ `V3C1032` |
| detect_head 的尺度数 | 导出按 IR 的 `in_channels_list` 与数据输入个数发射（结构对任意尺度数成立）；**识别侧只接受 3 尺度**（matcher 的硬判据），故库内可回吸的导出件为三尺度 |
| 张量名 | 分解出的中间张量一律 `<节点名>.<scope>...`（如 `<node>.cv1.convout` / `<node>.mp1.out` / `<node>.s0.cls.out` / `<node>.dfl.out`）；`<node>` 的**输出张量名不变** ⇒ 消费方无需知道分解 |
| 报告 | `OnnxExportReport`：nodes / initializers / elements / outputs / **custom_nodes（恒 0）** / ir_hash |
| 回吸 | matcher 对上述标准子图有对应形态判定 ⇒ 导出件再导入仍是**单个** c2f / sppf / detect_head / pose_head 节点（ir_hash、plan_hash 与导出前逐字相同），口径同 §11.3；det+kpt 图导出为**两个图输出**（detect 出口 `Concat(dbox,cls)` 与 kpt 分支），回读走 §6.1 的双输出 pose 识别 |

**导入侧不再有自定义域缺口**（T4-B2 起闭合）：v3 matcher 对**非标准域**节点（源节点 `domain` 非空）仍确定性拒绝（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2506），但本导出器已不产出任何自定义域节点，因此「导出件 → 库再导入」覆盖**全部支持面**（本原语集合 + c2f / sppf / detect_head / pose_head）。

### 11.2 标注协议（外部可解析，metadata 一律 string）

固定键名（`mylib_annotation_protocol="v3-single-onnx-1"`；`mylib_export_schema="2"`）：

| metadata 键 | 内容 |
|---|---|
| `mylib_graph_form` | 固定 `v3-standard` |
| `mylib_ir_hash` | **导出前 canonicalize 后的哈希 = 再导入后的 canonical `ir_hash`**（消费方可直接校验） |
| `mylib_source_ir_hash` | 调用方传入 IR 的哈希（来源可追） |
| `mylib_rule_set_version` | 编译所用注册表版本（可空） |
| `mylib_export_schema` | `"2"`（T5 时代为 `"1"`：无标注协议/位图声明） |
| `mylib_annotation_protocol` | 固定 `v3-single-onnx-1` |
| `mylib_tasks_json` | IR `tasks[]` 全字段（name/kind/outputs/head_spec/post_processor/loss/metrics）的确定性 JSON；head_spec 含 **nc、物种表 `species[]`、slot 映射 `class_species`、KPT_SHAPE `kpt_shape`、`det_channels` / `reg_channels` / `cls_channels` / `kpt_channels` / `class_kpt_offset` / `class_kpt_channels` / `loss_mask_shape` / `embedding_shape`**，并用 `params` 原样带出 T5 task_config 字段（一个不丢；kpt 稀疏槽位 `species_slots` 随 `params` 保留） |
| `mylib_postprocess_chain_json` | 每任务处理器链声明：`[{task, processors:[{key}]}]`；`Task.post_processor` 按逗号/分号/空白切分（与运行期 `split_processor_spec` 同口径），无处理器写空数组；stage 由注册表解析期补全，IR 只声明 key |
| `mylib_bitmap_json` | `{"space":{value:space_name,...},"spaces":[...],"version":"...","hash":"..."}`；`space` 为 per-value 映射（`OnnxExportOptions::bitmap_space` 可覆盖，空则取 IR `Value.bitmap_space`），`version`/`hash` 由调用方从编译结果传入（`ExecPlan::bitmap_version`；本库 version 本身即 fnv1a64_hex，故哈希与版本同值），未传入时为空串——**该键此时仅声明空间**；`spaces` 只汇总非 `none` 名（真实前端/内置注册表未声明空间 ⇒ 两个主交付件 `spaces=[]`，非 `none` 由调用方传 `bitmap_space`，正向件见 §9） |

JSON 全部确定性（键序固定、无时间戳/指针）；名字口径 = **导出件图里的名字**（调用方 IR 的节点/value 名；本库前端产出的 IR 已是 canonical 名）。

**无 task 声明的模型**（如 office 真实资产）：`mylib_tasks_json=[]`，该模型的 head 语义只在 `detect_head` 节点的 IR `params`（`in_channels_list` / `num_classes` / `reg_max` / `branch_depth` / `cls_branch_channels` / `reg_branch_channels`）里，导出后由标准子图的结构本身承载（T4-B2 起导出件里已没有 DetectHead 自定义节点，`head_spec_json` / `mylib_op_key` / `params_json` 三个自定义属性一并消失）；有 task 时 head spec 的唯一载体是 `mylib_tasks_json`（`tasks[].head_spec`）。

### 11.3 round-trip 与外部核验

round-trip 验收（tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:232 起）：IR→compile→执行→export→自家 parser 读回→v3 matcher 导入→canonicalize，比较节点/算子/参数/端口/outputs/ir_hash 全等、权重 memcmp==0、重编译 plan_hash 相同，并断言 `metadata.ir_hash == 导入后 canonical ir_hash`（两形态）。复合算子分解件走同一路径：导出件的标准子图被 matcher 回吸成**单个** c2f/sppf/detect_head 节点，`ir_hash`/`plan_hash` 逐字不变、完整张量 `max_abs=0`（用例 `c2f_standard_decomposition_parity_*`（T4-A）/ `sppf_standard_decomposition_parity`（T4-B1）/ `detect_head_standard_decomposition_parity_depth1|_depth3`（T4-B2））。detect_head 的 round-trip 件是「三尺度 CBS 特征图链 + 单个 detect_head」共 10 个 IR 节点，两形态实测 `ir_hash`（`b5b74778f67b5949` / `300a14f6c7e8e53d`）与 `plan_hash`（`d4aae6f65f7bfbb0` / `0deb11e0f621d42b`）导出前后逐字相同、`max_abs=0`、输出长度 6720。T12 另把当前二进制的本原语导出件重导到 `t12_v3_logs/roundtrip_*.onnx`（T5 的 `t5_v3_logs/export_*.onnx` 是 schema=1 时代文件，metadata 口径已过期；T4-B2 之前的导出件含 `DetectHead` 自定义节点，属旧口径）。

**pose_head 导出 round-trip（T2 修复轮）**：`tests/ai/neural_network/v3/test_pose_head_export.cpp` 五用例——① 合成 det+kpt（K=2、branch_depth=3、三尺度通道 8/12/16）导出 73 节点/0 自定义域/2 输出，回读后 `ir_hash`=`6f44d0139efcf77f` 前后相同、权重逐位、两输出 `max_abs=0`；② 同图挂 det/kpt 任务的 metadata：tasks/head_spec/`species_slots=[-1,-1,0,1]`/派生通道逐项与 IR 一致；③ 真实魔改 pose 资产（640 输入）IR 38 节点 → 318 ONNX 节点、0 自定义域、415 initializer，回读 38 节点且 `ir_hash` 相同、权重逐位、同一 640 输入两输出 `max_abs=0`；④ 辣椒苗 DSWY 真实数据训练 1 轮：`_best` 快照、主产物、`_final` 三个 ONNX 均导出成功（无 V3TR1027），metadata 中 kpt `species_slots=[0,1,2]`、`kpt_channels=9`，导出件再经 v3 前端回读（pose_head `kpt_shape=[3,3]`、`strides=[8,16,32]`、`branch_depth=3`）、重编译并前向成功；⑤ 标准 pose 预设（K=17/51 通道）导出/回读同构、参数 `kpt_shape=[17,3]`、两输出 `max_abs=0`。双输出形态的识别判据与回读证据见 §6.1。

外部可加载性用**独立脚本**验证（非门禁，不注册 ctest）：`python t12_v3_logs/external_parse_check.py --dir t12_v3_logs` —— onnx.load + checker.check、图算子集合、tasks/head spec/位图逐键断言，结论落 `t12_v3_logs/external_parse_check.out`。该脚本与 `.out` 是 T12 时代的证据件（当时断言「含自定义域 + DetectHead 属性」）；T4-B2 起导出件不再有自定义域，脚本里那几条自定义域断言已与现行导出面不符，重跑前需按本轮口径改为断言「自定义域计数 0」——脚本属证据残留、不在构建或测试门禁内。

多任务发布形态见 [multitask.md](./multitask.md) §8。
