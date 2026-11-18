# v3/frontend/onnx（ONNX → IR，v3 规则驱动 matcher + 标准导出）

> 模块文件：include/AI/neural_network/v3/frontend/onnx/matcher.h（v3 matcher 入口）、src/AI/neural_network/v3/frontend/onnx/matcher.cpp（实现）、src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp（前端管道）、include/AI/neural_network/v3/frontend/onnx/export_ir.h（IR→ONNX 导出）
> 职责：标准 ONNX **直接 lowering 到 IR**（不落盘中间 ONNX）；结构匹配由 **v3 自有 matcher** 完成并由注册表 `OnnxRuleDesc::pattern` 驱动（**不调用 v1 ultralytics_recognizer**）；单/多图输入按源图边绑定并去重、多输出 lowering；标准 ONNX 导出（多输出、canonical 化 metadata、复合算子自定义域、**单 ONNX 标注协议**）与 IR→ONNX→IR round-trip。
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

**不落盘**：ONNX 前端管道中没有任何 `to_file` / `save_recognized_onnx` / `ofstream` 调用；测试用源码 grep + 目录清单断言（禁用写盘标记清单见 tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:415）。标准导出走独立模块且由调用方显式给路径（§11）。

## 2. 规则驱动 matcher（C6 / T5-A）

T5 起结构识别由 **v3 自有 matcher** 完成（include/AI/neural_network/v3/frontend/onnx/matcher.h:115 的 `match_onnx_model`），匹配骨架由注册表 `OnnxRuleDesc::pattern` 推导：

| 项 | 说明 | 位置 |
|---|---|---|
| matcher 入口 | `match_onnx_model`：ONNX model + 注册表 → `matched_network`（内存 config + 权重 + 图输入清单） | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2188 |
| 规则序列推导 | `verify_rule_sequence`：CBS = conv2d/batch_norm/silu 三条规则 pattern 拼接；c2f/sppf 由 CBS 原子 + 复合 pattern；detect_head 的 DFL/出口原子必须在 pattern 内 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:418 |
| 图输入形态核对 | `check_graph_inputs`：真实名字/声明序 + 一个图输入只能作为源节点首输入 + 未被消费/混合形态确定性拒绝 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:473 |
| 图输入清单 | `matched_network::inputs`（真实名字 + 消费者内部算子名），供前端绑定与去重 | include/AI/neural_network/v3/frontend/onnx/matcher.h:111 |
| 规则 matcher/expander 键 | `OnnxRuleDesc::matcher = "v3.match.<op>"` / `expander = "v3.expand.<op>"`（进快照 ⇒ RuleSetVersion 可区分） | include/AI/neural_network/v3/registry/registry.h:157 |
| 内置登记 | `add_onnx_rule` 统一写 matcher/expander 键 | src/AI/neural_network/v3/registry/builtin_rules.cpp:286 |
| pattern 参与匹配 | 删掉 c2f pattern 的 `Split` ⇒ 官方模型被确定性拒绝并报「pattern 缺少标准算子 Split」（拒绝细节见 src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1390） | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:362 |

**分派口径（措辞更正）**：pattern 由规则声明（`OnnxRuleDesc::pattern`），**分派按内部算子 op_key**——`verify_rule_sequence` 的 if 链按 `op_type` 分形态，未覆盖的 op_key ⇒ V3C1022「matcher 键未知」（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2133）。`matcher` / `expander` 字段是**快照声明键**（进 RuleSetVersion），不是运行期分派依据。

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
| 规则 | `fold_cbs_conv_bn_silu`，pattern `{conv2d, batch_norm, silu}` → `conv_bn_silu`（src/AI/neural_network/v3/registry/builtin_rules.cpp:89） |
| 校验 | `validate_conv_bn_silu` 按名字读 `out_channels`/`num_features` 并要求相等（src/AI/neural_network/v3/registry/builtin_rules.cpp:32） |
| 为什么不是翻布尔 | v1 `DAGBuilder` 只在 `operator_fusion==true` 时折 CBS；V3 的解法是两条前端都走同一注册表融合规则，IR 中不存在 `operator_fusion` 字段（C11） |
| 折叠效果 | 37 节点 → 23 节点，`conv_bn_silu`×7；与 v1 fused 路径同口径（`fold_cbs_conv_bn_silu` 规则，src/AI/neural_network/v3/registry/builtin_rules.cpp:141；`dag` 算子数 23 断言见 tests/ai/neural_network/test_yolov8_e2e.cpp:157） |
| 源 BN 的 `eps`（T9） | `BatchNormalization.epsilon` 属性 → IR `batch_norm` 参数 `eps`（可选 float64；仅当值 ≠ 缺省 1e-5 时写键，src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1782）；导出端把 `eps` 写回 `epsilon`（src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:386）。缺省 eps 不写键 ⇒ 既有 JSON/ONNX 计划 `ir_hash` / `plan_hash` 口径不变；IR→ONNX→IR 保留非缺省 eps（tests/ai/neural_network/v3/test_op_parity_fusion.cpp:484），细节见 [parity.md](./parity.md) §7.1 |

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
- **多输出 ONNX 导入**：`graph.output.size() > 1` 时逐输出发射数据流叶子（CBS/Concat/Resize），保持 ONNX 声明序（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1900）；`detect_head` 不是可逐叶发射的形态：多输出图上 detect 结构会走通用叶子路径并在 DFL 解码段确定性拒绝（T12 口径更正见 §6.2；用例名 `detect_model_with_extra_graph_output_rejected`）。**本版本没有专门的「detect_head 多输出拆分」识别路径**，也没有真实 pose 多头资产用例（T5 残留②按「更名用例 + 手册降级表述」收口，生产语义未改）。
- **多图输入导入（P1）**：`graph.input` 的真实名字与声明序保留；每个源节点按源图边绑定到它消费的图输入；**同一图输入喂多个源节点时 IR 只建一个输入（去重）**；两输入/一输入喂两源两类形态实测可编译+可执行（tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:391 / :468）；
- 多输出形态在 IR/ExecPlan 层完全支持（tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:232 / :351 两形态取证：`single_output_concat_form` / `multi_output_form`）。
- **独立 BN 的 epsilon 入 IR**（`batch_norm.eps` 参数；非 1e-5 才写键，缺省按 v1 的 1e-5）；**复合算子（c2f/sppf/detect_head）内部 BN 的 epsilon 固定 1e-5、不可注入**，源模型非缺省时前端确定性拒绝（V3C1021，报文含节点名与实测 eps），绝不静默按 1e-5 计算（哲学修复轮 M2，见 §6.2）。
- **单 ONNX 导出支持复合算子（T12）**：c2f / sppf / detect_head 以**自定义域节点**导出（domain=`com.mylib.v3`、opset import=1、op_type=C2f/Sppf/DetectHead），不做猜测性展开；导出件同时携带标注协议（tasks/head spec/后处理链/位图声明），见 §11。

### 6.2 明确不支持（确定性拒绝，不猜、不落盘）

| 形态 | 结果 | 位置 |
|---|---|---|
| detect_head 的多输出拆分张量（**无专门识别路径**：真实 pose 多头资产缺失，无法合成真正的拆张量形态；多输出图上 detect 结构在 DFL 解码段 `Mul` 处因「不是 SiLU 形态」确定性拒绝；用例名已按真实原因更正） | V3C1021 + 未识别清单 | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:528 |
| 图输入与算子输出**混合**作为同一节点输入（图输入非源节点唯一数据输入） | V3C1021 + 节点/输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:534 |
| 一个节点同时吃**两个图输入** | V3C1021 + 节点/输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:506 |
| 图输入不在节点**首输入位**（lowering 只绑 input_00） | V3C1021 + 节点/输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:511 |
| 图输入**未被任何节点消费** | V3C1021 + 输入名清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:487 |
| 允许集合外的标准算子 | V3C1021 `unsupported_op` + 节点清单 | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:369 |
| 顶层裸 Conv / 非登记形态叶子（含「图输入直接当 graph.output」） | V3C1021 + 节点清单 | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:418 |
| 四尺度（P2）detect、yolov8-seg/pose 官方模型、其他 backbone、动态 batch>1、分组/膨胀卷积、非 nearest 上采样 | V3C1021 / V3C1022 | 同 matcher 各形态闸门 |
| **复合算子内部 BN 的 `epsilon ≠ 1e-5`**（c2f/sppf/detect_head 的 CBS 内 BatchNormalization；哲学修复轮 M2） | V3C1021 + 节点名/实测 eps 清单 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp（`require_composite_bn_eps`）/ tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:548 |

不支持形态的清单都在 `FrontendDiagnostics::unrecognized`（节点名 / op_type / 原因），调用方可直接展示；失败路径不写任何文件。

## 7. 错误码

| 前缀 | 触发 | 位置 |
|---|---|---|
| `V3C1020` | ONNX 文件解析失败（路径/格式） | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:365 |
| `V3C1021` | ONNX 结构匹配失败（不支持算子/图形态/图输入形态/未识别节点）；诊断携带节点清单 | src/AI/neural_network/v3/frontend/onnx/frontend_onnx.cpp:251 |
| `V3C1022` | 注册表缺 onnx_expand 规则 / pattern 与观察序列不一致 / matcher 键未知 / canonicalize 失败 | src/AI/neural_network/v3/frontend/onnx/matcher.cpp:2133 |
| `V3C1023` | 任务配置（task_config JSON）解析失败：非对象/缺 `tasks[]`/缺字段/类型不符/文件打不开/head spec 应用失败 | src/AI/neural_network/v3/frontend/json/task_config.cpp:86 |
| `V3C1030` | 导出：支持面外节点（如 nms；复合算子自 T12 起以自定义域导出，不再走本码）、IR 含 bridge、图输入数 ≠ 1、IR 无法 canonicalize、IR 无输出 | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:342 |
| `V3C1031` | 导出：形状推导失败（输入维不足/输出维非正/节点输出无形状/复合算子缺结构参数） | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:418 |
| `V3C1032` | 导出：缺权重包 / 权重槽数或元素数与结构不符 / 复合算子权重 initializer 形状与元素数不符 | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:651 |
| `V3C1033` | 导出写盘失败（自研 writer 报错） | src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:802 |
| `V3W1001`-`V3W1004` | 回填：缺同名节点 / 参数个数不等 / 形状不符 / 轴置换非法 | include/AI/neural_network/v3/frontend/weight_bind.h:14 |

错误码总表见 [compile.md](./compile.md) §5。

## 8. 测试索引

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `office_onnx_vs_json_same_ir` | tests/ai/neural_network/v3/test_frontend_onnx_parity.cpp:291 | 官方 ONNX vs 手写 JSON：节点/typed params/端口/outputs/value 逐字段相等；`ir_hash`/`plan_hash` 相同 |
| `weights_onnx_vs_json_checkpoint` | tests/ai/neural_network/v3/test_frontend_onnx_parity.cpp:438 | 两臂权重逐项：354 张量 / 3,173,072 元素 memcmp=0 |
| `cbs_fold_both_frontends` | tests/ai/neural_network/v3/test_frontend_onnx_parity.cpp:554 | 两前端 37→23、`conv_bn_silu`×7、融合 plan_hash 相同 |
| `recognizes_official_model_via_rules` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:337 | v3 matcher 独立识别：37 节点 / 262 源节点全消费；快照含 `v3.match.*` / `v3.expand.*` |
| `broken_c2f_pattern_is_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:362 | c2f pattern 缺 Split ⇒ V3C1022 + 未识别清单（pattern 参与匹配） |
| `missing_rules_v3c1022` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:379 | 空注册表 ⇒ V3C1022 |
| `multi_input_two_sources_bound_and_executed` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:391 | 两图输入各喂一源节点：IR 恰好 2 个图输入、`in_a`/`in_b` 名字与序正确、边绑定正确、解释器执行 diff=0 |
| `shared_input_dedup_single_ir_input` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:468 | 同一图输入喂两个源节点：IR 恰好 **1** 个图输入（去重）、两源共享同一 value、执行 diff=0 |
| `detect_model_with_extra_graph_output_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_matcher.cpp:528 | 官方 detect 图追加图输出 ⇒ 多输出逐叶路径下 DFL 解码段 `Mul`（非 SiLU 形态）确定性 V3C1021 + 清单（**不是** dedicated 拆张量检查；T12 更名并降级表述） |
| `single_output_concat_form` | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:232 | IR→ONNX→IR 单输出拼接：图同构、权重逐位、plan_hash 相同、metadata canonical hash 断言 |
| `multi_output_form` | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:351 | 多输出导出/导入：2 输出、图同构、权重逐位、metadata canonical hash 断言 |
| `export_surface_rejections_v3c1030` | tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:441 | 导出正例（本原语集合）+ 反例：支持面外算子 `nms` ⇒ V3C1030 + 节点清单；多图输入 ⇒ V3C1030（T12 起复合算子改为自定义域正向导出，见下行） |
| `unsupported_multi_input_forms_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:443 | 图输入混合 / 一节点吃两图输入 / 未消费图输入 / **不在首输入位**（T12 补第 4 类）⇒ V3C1021 + 节点/输入名清单 |
| `sppf_bn_epsilon_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:536 | 完整合成 sppf：cv1/cv2 非缺省 ε ⇒ V3C1021（含算子名+节点名+实测 eps）；缺省 ε 正常 lowering（T9 残余②/T12） |
| `detect_head_bn_epsilon_rejected` | tests/ai/neural_network/v3/test_frontend_onnx_failures.cpp:587 | 官方 office 检测头分支注入 BN：ε≠1e-5 ⇒ V3C1021（detect_head + eps）；ε=1e-5 ⇒ 正常 lowering、IR 37 节点（T9 残余②/T12） |
| `office_real_asset_single_onnx` | tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:397 | office 37 节点 → 单 ONNX：自定义域 C2f/Sppf/DetectHead、initializer 元素=权重+scales、标注协议键、输出 dims `[1,84,8400]` |
| `synthetic_det_kpt_single_onnx` | tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:524 | 合成 nc=4 det+kpt → 单 ONNX：tasks/head spec/位图标注逐字段、输出声明序、自定义节点数、两次导出字节一致 |
| `bitmap_space_and_max_pool2d_single_onnx`（T12） | tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:725 | 位图空间正向：IR value 显式声明 channel/spatial/gemm ⇒ `plan.bitmap.entries` 逐节点一致、导出 `space` 非 none；同时覆盖 **max_pool2d** 本原语导出（MaxPool + kernel_shape/strides/pads/ceil_mode、checker PASS） |

## 9. 实测取证

2026-11-15 T5 实现轮 + 修复轮（t5_v3_logs/matcher_rules.out、roundtrip4.out、r2_test_*.out）：

| 项 | 值 |
|---|---|
| v3 matcher 官方识别 | nodes=37，source_nodes=262，consumed=262，unrecognized=0 |
| 两前端同 IR（T3 基线不退化） | JSON = ONNX，plan_hash=`bb0067336ec62d80`（同一注册表；~~实现轮中间日志的 `969dca6530f92a38`~~ 为 14:59 中间值，最终口径为 `bb00…`） |
| CBS 折叠 | 两前端 37→23，`conv_bn_silu`=7，fused plan_hash 相同 |
| 权重逐项 | 354 张量 / 3,173,072 元素 memcmp=0；回填 240 张量 / 57 BN memcmp=0 |
| 单输出 round-trip | graph_diff=0，ir_hash=`10553db8d8191dc6` 两侧相同，权重 18 张量/386 元素 mismatch=0，plan_hash 相同 |
| 多输出 round-trip | graph_diff=0，ir_hash=`ede211a22a3b3b0d` 两侧相同，权重 mismatch=0，plan_hash 相同 |
| metadata（P2） | `mylib_ir_hash` == 导入后 canonical `ir_hash`（10553db8… / ede211a2… 实测相等）；`mylib_source_ir_hash` = 调用方传入 IR 的哈希（fab26b3e… 等） |
| 多输入（P1） | 两输入：ir_inputs=2、map input→`in_a`、input_1→`in_b`、解释器 diff=0/896 elems；一输入两源：ir_inputs=1、两源共享 value、diff=0 |
| 导出拒绝（P2） | 复合算子清单 `[c2f_1(c2f), sppf_1(sppf), det_1(detect_head)]` ⇒ V3C1030（**T5 时代口径**；T12 起复合算子改为自定义域正向导出，见下表） |

取证命令：`test_frontend_onnx_matcher` / `test_onnx_roundtrip`（t5_v3_logs/r2_test_*.out）。

2026-11-18 T12 收口前置（实现轮；日志 `t12_v3_logs/`）：

| 项 | 值 |
|---|---|
| office 单 ONNX | IR 37 节点 → ONNX 44 节点（10 个自定义域节点：C2f/Sppf/DetectHead）、initializer 356 张量 / 3,173,080 元素（权重 3,173,072 + 2×Resize scales×4）、输出 `[1,84,8400]`、canonical `ir_hash=ae23ba85600eea4a` |
| 合成 nc=4 det+kpt 单 ONNX | 6 节点（1 个自定义域 DetectHead）、22 initializer / 3,974 元素、2 输出声明序 `v_n04,v_n05`、det `[1,8,12288]`、kpt `[1,18,64,64]`、两次导出**字节一致**（21,109 B） |
| 外部解析（python onnx 1.23.2） | `onnx.load` + `onnx.checker.check_model` **PASS** 3/3（office / 合成 multitask / 位图空间正向件）；`CHECKS=181 FAILED=0 VERDICT=PASS`（`t12_v3_logs/external_parse_check.out`；生成命令 `python t12_v3_logs/external_parse_check.py --dir t12_v3_logs --out t12_v3_logs/external_parse_check.out`） |
| 位图声明 | version/hash 来自编译结果（office `00d2fec441a14819`；合成 `c49bc414796a51d8`）；**space 如实为 none**：office 38 项 / 合成 7 项全部 `"none"`、`spaces=[]`——根因是生产 lowering 把前端 value 的 `bitmap_space` 一律置 none（src/AI/neural_network/v3/compile/lower.cpp:342/358），且内置注册表未声明 `required_out_space`（validate 只在声明时才校验，src/AI/neural_network/v3/ir/validate.cpp:533），**不是协议缺失** |
| 位图空间非 none 正向证据（T12 质量轮 M1） | 合成 `space_maxpool_export.onnx`（IR 显式声明 channel/spatial/gemm）：`space` 4 项中 `v_n00=channel` / `v_n01=spatial` / `v_n02=gemm`、`spaces={"channel","gemm","spatial"}`、plan bitmap=`9e590e2390aca4c2`；外部脚本逐键断言 PASS（值 ∈ {channel,spatial,gemm}）；**协议支持非 none，真实前端/内置计划的 none 是声明缺失而非能力缺失** |
| T5 残留①/②/④/⑥ | 非首输入位用例已补（`conv_shift` ⇒ V3C1021）；detect 多输出用例更名并降级表述；SCALE=492 旧值已更新；多输出/多输入声明已按实际支持面更正 |

## 10. 与 v1 识别器的关系（T5 已解除委托）

T3 曾把结构识别委托给 v1 冻结识别器；**T5 起解除委托**：

1. 结构匹配由 v3 自有 `matcher` 类完成（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:256），v3 前端源码无 `ultralytics_recognizer` 引用（模块头声明见 src/AI/neural_network/v3/frontend/onnx/matcher.cpp:12；grep 证据见 t5_v3_logs/evidence_summary.txt A 项）；
2. 匹配骨架来自 v3 注册表 `OnnxRuleDesc::pattern` 与 matcher/expander 键（§2），pattern 缺失/不符即确定性拒绝；
3. 权重按 initializer/节点输入**名字 + 形状**配对（不依赖拓扑序 == 发射序）；
4. v1 识别器文件零 diff，v1/v2 生产路径不受影响（C1）。

残留（如实记录、不静默降级）：v3 matcher 的 c2f/sppf/detect_head 拓扑判定仍按 yolov8 家族结构写成（与 v1 同一支持面），不是任意图匹配器；动态 batch、四尺度、pose/seg 仍确定性拒绝。

## 11. 标准 ONNX 导出与 round-trip

`export_ir_to_onnx`（include/AI/neural_network/v3/frontend/onnx/export_ir.h:77）把 IR + 权重包写成标准 ONNX：

| 项 | 内容 |
|---|---|
| 头信息 | opset 13（标准域）+ `com.mylib.v3`=1（仅当含复合节点）、ir_version 7、producer 名/版本 |
| initializer | Conv 权重/偏置、BN γ/β/μ/σ²、Resize scales、**复合算子全部权重**（形状 + float 数据完整，全 f32） |
| I/O dims | 图输入的 NCHW 维（`OnnxExportOptions::input_dims`）；输出形状优先取 **IR `Value.shape`**，缺失时按算子结构推导（含 c2f/sppf/detect_head），graph.output 的 dims 写全 |
| 多输出 | `IR.outputs` 声明序原样写 graph.output（单输出拼接与多输出同一路径） |
| 不支持 | 支持面 = conv2d / batch_norm / silu / concat / upsample / max_pool2d / **c2f / sppf / detect_head**；其余（如 nms）⇒ `V3C1030` + 节点清单；bridge / 多图输入 / 不可 canonicalize / 无输出同样 V3C1030 |

### 11.1 复合算子 = 自定义域节点（T12）

复合算子**不展开**成标准算子图（避免猜测性展开破 C1/位级口径），以自定义域节点导出：

| 项 | 值 |
|---|---|
| domain / opset | `com.mylib.v3`，opset import version = **1**（`kCustomDomain`，src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:34） |
| op_type | `C2f` / `Sppf` / `DetectHead`（`custom_op_type`，src/AI/neural_network/v3/frontend/onnx/export_ir.cpp:288） |
| 属性 | `mylib_op_key`（string，IR op_key）、`params_json`（string，IR params 的确定性 JSON）；detect_head 另带 `head_spec_json`（与 metadata `mylib_tasks_json` 里同一份 head spec 序列化） |
| 权重 | WeightBundle 的 params / running_mean / running_var **全部**写成 initializer：`<node>.param.<i>` / `<node>.mean.<i>` / `<node>.var.<i>`；dims 与元素数逐一校验（不符 ⇒ V3C1032）；挂在该自定义节点 inputs 上（第 0 个仍是数据输入） |
| 报告 | `OnnxExportReport`：nodes / initializers / elements / outputs / **custom_nodes** / ir_hash |

**导入侧不接自定义域**（T12 如实登记的缺口）：v3 matcher 对非标准域节点确定性拒绝（src/AI/neural_network/v3/frontend/onnx/matcher.cpp:1871），因此「导出件 → 库再导入」只覆盖本原语集合；自定义域节点语义由库自己解释，外部只要求可解析（不要求可执行）。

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
| `mylib_tasks_json` | IR `tasks[]` 全字段（name/kind/outputs/head_spec/post_processor/loss/metrics）的确定性 JSON；head_spec 含 **nc、物种表 `species[]`、slot 映射 `class_species`、KPT_SHAPE `kpt_shape`、`det_channels` / `reg_channels` / `cls_channels` / `kpt_channels` / `class_kpt_offset` / `class_kpt_channels` / `loss_mask_shape` / `embedding_shape`**，并用 `params` 原样带出 T5 task_config 字段（一个不丢） |
| `mylib_postprocess_chain_json` | 每任务处理器链声明：`[{task, processors:[{key}]}]`；`Task.post_processor` 按逗号/分号/空白切分（与运行期 `split_processor_spec` 同口径），无处理器写空数组；stage 由注册表解析期补全，IR 只声明 key |
| `mylib_bitmap_json` | `{"space":{value:space_name,...},"spaces":[...],"version":"...","hash":"..."}`；`space` 为 per-value 映射（`OnnxExportOptions::bitmap_space` 可覆盖，空则取 IR `Value.bitmap_space`），`version`/`hash` 由调用方从编译结果传入（`ExecPlan::bitmap_version`；本库 version 本身即 fnv1a64_hex，故哈希与版本同值），未传入时为空串——**该键此时仅声明空间**；`spaces` 只汇总非 `none` 名（真实前端/内置注册表未声明空间 ⇒ 两个主交付件 `spaces=[]`，非 `none` 由调用方传 `bitmap_space`，正向件见 §9） |

JSON 全部确定性（键序固定、无时间戳/指针）；名字口径 = **导出件图里的名字**（调用方 IR 的节点/value 名；本库前端产出的 IR 已是 canonical 名）。

**无 task 声明的模型**（如 office 真实资产）：`mylib_tasks_json=[]`，DetectHead 自定义节点上的 `head_spec_json` 为 **`"{}"`**——该模型的 head 语义只在同一节点的 `params_json`（IR `params` 原样序列化）；有 task 时 `head_spec_json == tasks[0].head_spec`（外部脚本对两形态分别断言）。

### 11.3 round-trip 与外部核验

round-trip 验收（tests/ai/neural_network/v3/test_onnx_roundtrip.cpp:232 起）：IR→compile→执行→export→自家 parser 读回→v3 matcher 导入→canonicalize，比较节点/算子/参数/端口/outputs/ir_hash 全等、权重 memcmp==0、重编译 plan_hash 相同，并断言 `metadata.ir_hash == 导入后 canonical ir_hash`（两形态）。T12 另把当前二进制的本原语导出件重导到 `t12_v3_logs/roundtrip_*.onnx`（T5 的 `t5_v3_logs/export_*.onnx` 是 schema=1 时代文件，metadata 口径已过期）。

外部可加载性用**独立脚本**验证（非门禁，不注册 ctest）：`python t12_v3_logs/external_parse_check.py --dir t12_v3_logs` —— onnx.load + checker.check、图算子集合（含自定义域）、tasks/head spec/位图/自定义节点属性逐键断言，结论落 `t12_v3_logs/external_parse_check.out`。

多任务发布形态见 [multitask.md](./multitask.md) §8。
