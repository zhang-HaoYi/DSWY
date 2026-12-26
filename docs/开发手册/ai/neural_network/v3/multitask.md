# v3/ir/multitask（多任务 IR 一等 / head spec / 草种表）

> 模块文件：include/AI/neural_network/v3/ir/multitask.h（结构 + 派生 + 校验）、src/AI/neural_network/v3/ir/multitask.cpp（实现）、include/AI/neural_network/v3/frontend/json/task_config.h（JSON 任务配置）
> 职责：让 `tasks[]` / `outputs[]` 成为 IR 一等公民；用**声明式 head spec** 描述检测/关键点任务的通道布局；关键点按草种独立通道 + 类别 embedding；一级作物结构上无关键点通道；草种表来自 JSON 配置（改表零代码）。
> 构建目标：`ai_neural_network_v3`（src/AI/neural_network/CMakeLists.txt:161）+ `ai_neural_network_v3_frontend`（task_config）
> 交叉链接：[ir.md](./ir.md)、[registry.md](./registry.md)、[frontend_onnx.md](./frontend_onnx.md)、[compile.md](./compile.md)、[executor.md](./executor.md)

## 目录

- [1. 多任务在 IR 中的位置](#1-多任务在-ir-中的位置)
- [2. head spec 字段](#2-head-spec-字段)
- [3. 通道布局派生](#3-通道布局派生)
- [4. 一级作物：结构上无关键点通道](#4-一级作物结构上无关键点通道)
- [5. 草种表来自 JSON（改表零代码）](#5-草种表来自-json改表零代码)
- [6. 应用到 IR 与校验](#6-应用到-ir-与校验)
- [7. 共享 backbone 单实例](#7-共享-backbone-单实例)
- [8. 导出/执行支持矩阵](#8-导出执行支持矩阵)
- [9. 测试索引与实测](#9-测试索引与实测)
- [10. 错误码](#10-错误码)
- [11. 易错点（pose 接入，T8 登记）](#11-易错点pose-接入t8-登记)

## 1. 多任务在 IR 中的位置

`Ir::tasks[]` 与 `Ir::outputs[]` 从 T1 起就是 IR 字段（include/AI/neural_network/v3/ir/ir.h:79）；T5 填充其语义：

| 字段 | 语义 | 位置 |
|---|---|---|
| `Task.kind` | 任务名 / 注册表 task kind（det / kpt / det+kpt；task kind 登记见 lower.cpp） | include/AI/neural_network/v3/ir/ir.h:81 |
| `Task.outputs` | 该任务的输出 value 名（必须同时在 `Ir::outputs` 声明） | include/AI/neural_network/v3/ir/ir.h:82 |
| `Task.head_spec` | 声明式 head 规格（类型化参数，见 §2） | include/AI/neural_network/v3/ir/ir.h:83 |
| `Task.post_processor` / `loss` / `metrics` | 后处理/损失/指标键（T6/T7 消费） | include/AI/neural_network/v3/ir/ir.h:84 |

task kind 是注册表契约：内置登记在 `ensure_builtin_registered`（src/AI/neural_network/v3/compile/lower.cpp:297；task kind 登记块见 :434 起的 `add_kind`），新增种类只改注册表（C6）。

## 2. head spec 字段

| 字段 | 类型 | 说明 | 位置 |
|---|---|---|---|
| `kind` | string | 任务种类（与 Task.kind 一致） | include/AI/neural_network/v3/ir/multitask.h:39 |
| `branch_node` | string | 产出该任务输出的 IR 节点名 | include/AI/neural_network/v3/ir/multitask.h:40 |
| `num_classes` | int64 | 类别数（≥1） | include/AI/neural_network/v3/ir/multitask.h:41 |
| `reg_max` | int64 | DFL 回归口径（reg 通道 = 4×reg_max） | include/AI/neural_network/v3/ir/multitask.h:42 |
| `strides` | int64 list | 检测头尺度步长（缺省 8/16/32） | include/AI/neural_network/v3/ir/multitask.h:44 |
| `species[]` | 草种表 | `{name, keypoints, crop}`（结构体 SpeciesKpt）；作物 keypoints 必须 0 | include/AI/neural_network/v3/ir/multitask.h:45 |
| `class_species[]` | int64 list | 每类 → 物种下标；-1 = 无关键点 | include/AI/neural_network/v3/ir/multitask.h:46 |
| `embed_dim` | int64 | 类别 embedding 维度（0 = 不做 embedding） | include/AI/neural_network/v3/ir/multitask.h:47 |
| `outputs[]` | string list | 任务输出 value 名 | include/AI/neural_network/v3/ir/multitask.h:48 |

IR 中 `Task.head_spec` 用**类型化参数**编码（`head_spec_to_params` / `head_spec_from_params`，include/AI/neural_network/v3/ir/multitask.h:69）；物种名列表用 `;` 连接，其余为 int64 / int64_list ⇒ 规范化序列化与 plan_hash 天然确定。

## 3. 通道布局派生

`derive_head_layout`（src/AI/neural_network/v3/ir/multitask.cpp:139）由 head spec 派生 `HeadLayout`：

| 量 | 公式 | 位置 |
|---|---|---|
| det_channels | `4 + num_classes`（box 4 + cls nc，单输出拼接口径） | src/AI/neural_network/v3/ir/multitask.cpp:154 |
| reg_channels | `4 * reg_max`（DFL 两侧 × sides=4） | src/AI/neural_network/v3/ir/multitask.cpp:155 |
| kpt_channels | `Σ_species 3*K_s`，仅被类别引用的非作物物种（按草种独立通道） | src/AI/neural_network/v3/ir/multitask.cpp:215 |
| class_kpt_channels | 每类：作物类 = 0；杂草类 = 3*K_species | src/AI/neural_network/v3/ir/multitask.cpp:213 |
| class_kpt_offset | 每类关键点通道起点；-1 = 无 | src/AI/neural_network/v3/ir/multitask.cpp:186 |
| embedding_shape | `{nc, embed_dim}`（embed_dim=0 ⇒ 空，表示不做 embedding） | src/AI/neural_network/v3/ir/multitask.cpp:218 |
| loss_mask_shape | `{nc, 3*maxK}`（maxK = 被引用杂草物种的最大关键点数） | src/AI/neural_network/v3/ir/multitask.cpp:216 |

「按草种独立通道」与「类别 embedding」两者都做：前者把每个杂草物种的 3K_s 个关键点通道分配到独立区间；后者为每类声明一条 embed_dim 维参数（形状 `{nc, embed_dim}`，学习量在 T7 训练任务）。类别条件 gather 由 T6 后处理按 `class_kpt_offset`/`class_kpt_channels` 消费。

## 4. 一级作物：结构上无关键点通道

双防线中的**结构防线**（T5）：

- 物种级：`SpeciesKpt.crop == true` ⇒ `keypoints` 必须为 0，否则 `derive_head_layout` 确定性拒绝 `V3T1003`（src/AI/neural_network/v3/ir/multitask.cpp:166）；作物物种的 `species_kpt_channels` 恒为 0（src/AI/neural_network/v3/ir/multitask.cpp:175）。
- 类别级：`class_kpt_channels[作物类] == 0`，布局里根本没有这些通道（src/AI/neural_network/v3/ir/multitask.cpp:213）。
- 校验 pass：`validate_task_head_specs` 再断言「映射到作物物种的类别 kpt 通道 == 0」（函数入口 src/AI/neural_network/v3/ir/multitask.cpp:469；作物类 `class_kpt_channels` 断言 :548）。

这是**结构上无通道**，不是运行时过滤：作物类不会产出关键点张量通道，后处理（T6）的 veto 是第二道防线。kpt 任务若所有物种都是作物 ⇒ `V3T1004`（src/AI/neural_network/v3/ir/multitask.cpp:415）。

## 5. 草种表来自 JSON（改表零代码）

任务/草种表配置由 JSON 驱动（include/AI/neural_network/v3/frontend/json/task_config.h:41）：

```json
{
  "species": [
    {"name": "asparagus", "keypoints": 0, "crop": true},
    {"name": "pepper",    "keypoints": 0, "crop": true},
    {"name": "weed_a",    "keypoints": 8, "crop": false},
    {"name": "weed_b",    "keypoints": 10, "crop": false}
  ],
  "class_species": [0, 1, 2, 3],
  "tasks": [
    {"name": "det", "kind": "det", "outputs": ["v_head_det"],
     "head": {"branch_node": "head_det", "num_classes": 4, "reg_max": 16,
              "branch_depth": 1, "strides": [8,16,32], "embed_dim": 8}},
    {"name": "kpt", "kind": "kpt", "outputs": ["v_head_kpt"],
     "head": {"branch_node": "head_kpt", "num_classes": 4, "embed_dim": 8}}
  ]
}
```

| 步骤 | 入口 | 位置 |
|---|---|---|
| 解析 JSON → tasks[] | `parse_task_config_json` | include/AI/neural_network/v3/frontend/json/task_config.h:41 |
| 挂到 IR + 注入通道参数 | `attach_task_config` | include/AI/neural_network/v3/frontend/json/task_config.h:47 |
| 读文件 | `attach_task_config_file` | include/AI/neural_network/v3/frontend/json/task_config.h:48 |

「零代码」指**无 C++ 改动**：改 JSON 中的 `keypoints` / `class_species` / `embed_dim` 后重新 attach + 重编译，通道数与 mask 形状随之变化；编译器和执行器零改动。实例：`weed_a` 8→6 ⇒ `kpt_channels` 54→48、`class_kpt_channels[weed_a]` 24→18（tests/ai/neural_network/v3/test_multitask_head_spec.cpp:246）。

### 5.1 类别表新口径（C6；nc=4 是历史版本）

| 约束 | 新口径 | 落点 |
|---|---|---|
| 保护作物 | **无关键点**，且 **≥ 1 类**（`crop=true` ⇒ `keypoints` 必须 0，否则 `V3T1003`） | src/AI/neural_network/v3/ir/multitask.cpp:166 |
| 打击作物（草种） | **有且只有 1 个关键点**，且 **≥ 0 类**（配置里可以一个都没有） | src/AI/neural_network/v3/data/schema.cpp:379 |
| 类别数 | 代码**不硬编码 4 或草种数**；改 JSON 类别表重编译即可（「多任务一等」；报文走 `DataError::config_invalid` ⇒ `V3D3009`） | src/AI/neural_network/v3/data/schema.cpp:386 |
| slot 独占 | 每类恰好独占 1 个 slot；slot 被多类占用 ⇒ 既有 `V3D3011` | src/AI/neural_network/v3/data/schema.cpp:381 |
| 最小 schema | 1 作物 + 0 打击 ⇒ `kpt_channels=0` ⇒ attach 确定性拒绝 `V3C1023 … V3T1004`（不静默通过、不崩） | src/AI/neural_network/v3/ir/multitask.cpp:415 |

**`V3D3009` 与 `V3T1007` 的关系（不同层、不重叠）**：

| 码 | 层 | 判什么 | 位置 |
|---|---|---|---|
| `V3D3009` | **数据层配置**（`schema.cpp` 的 `DataError::config_invalid`） | 类别表/数据集配置自身是否合法：`nc≥1`、`class_names`/`class_kpt_slot` 长度、每类恰好 1 个 slot、**保护作物 ≥1 且打击作物 ≥0 的新口径**（报文原文带新口径） | src/AI/neural_network/v3/data/schema.cpp:55 / src/AI/neural_network/v3/data/schema.cpp:388 |
| `V3T1007` | **IR attach 层**（`apply_task_head_specs` / `validate_task_head_specs`） | 配置**派生**的 `kpt_channels` 是否等于**图声明** `kpt_shape=[K,3]` 的 3K —— 配置不得改写图结构事实（C11：图上的事实优先） | src/AI/neural_network/v3/ir/multitask.cpp:431 |

⇒ 先后关系：配置自身不合法 ⇒ `V3D3009`（数据层，进不了 IR）；配置合法但与图声明冲突 ⇒ `V3T1007`（attach/validate 两侧同判据）。**真 pose 图改类别表会被 `V3T1007` 拒**是有意语义——`kpt_shape` 是前端读图写死的图事实，草种表只能与之相符，不能改写它。

## 6. 应用到 IR 与校验

`apply_task_head_specs`（src/AI/neural_network/v3/ir/multitask.cpp:355）把布局写进分支节点参数：

| 任务种类 | 分支节点算子（**集合，T4 放宽**） | 写入参数（按种类分键） |
|---|---|---|
| det | `detect_head` | `num_classes` / `reg_max` / `branch_depth` / `strides` / `det_channels` / `task_kind` |
| kpt | `conv2d`（1×1 关键点分支）**或** `pose_head`（复合关键点头） | 两类分支共写：`kpt_channels` / `class_kpt_offset` / `class_kpt_channels` / `species_kpt_channels` / `loss_mask_shape`（+ `embedding_shape`，embed 非空时）；**conv2d 另写** `out_channels` / `kernel_size` / `padding` / `task_kind` / `num_classes` / `embed_dim`；**pose_head 不写 conv2d 专属键**（其 schema 没有这些键，写入只会污染 `ir_hash`） |

| kpt 分支判据（集合口径） | 内容 | 位置 |
|---|---|---|
| 集合定义 | `is_kpt_branch_op` = `op_key == "conv2d" \|\| op_key == "pose_head"`；判据是**图上的事实**（前端上报的 `op_key`），不存在「若模型是 X 则用 Y」的形态枚举（C11） | src/AI/neural_network/v3/ir/multitask.cpp:115 |
| 报文单一真源 | `kpt_branch_expected_ops()` = 「conv2d（1×1 关键点分支）或 pose_head（复合关键点头）」；apply 与 validate 共用同一份文本 | src/AI/neural_network/v3/ir/multitask.cpp:120 |
| 不符 ⇒ 拒绝 | `V3T1005`（dense / silu 分支实测各一条；报文含期望种类 + 实际 `op_key`） | src/AI/neural_network/v3/ir/multitask.cpp:409 |
| `V3T1007` | pose_head 分支：草种表派生 `kpt_channels` **必须等于**图声明 `kpt_shape=[K,3]` 的 3K，否则拒绝（「配置不得改写图结构事实」）；apply 与 validate 同判据 | src/AI/neural_network/v3/ir/multitask.cpp:431 / src/AI/neural_network/v3/ir/multitask.cpp:523 |
| K 无关性 | 判据不是只认 K=3/9：实测 **K=2（6==6）放行、K=17（51==51）放行**，仅「派生 ≠ 3K」（如 2+1 打击，3≠6）拒绝 | T4 质量轮自写探针（build/t14_pose_evidence/t4_qa_t4probe_run1.log D2 节） |
| 形态非法不重复判 | `kpt_shape` 缺键/长度≠2/D≠3 ⇒ 交给 `pose_head` 的 `shape_fn` 报错（`V3IR3001` 族），`V3T1007` 只判数值一致性 | src/AI/neural_network/v3/ir/multitask.cpp:128 |

### 6.1 pose_head 参数契约（7 项全 required + `shape_fn` 语义校验）

| 参数 | 类型 | 语义 |
|---|---|---|
| `kpt_channels` | int64 | 关键点通道数 = 3K |
| `kpt_shape` | int64_list | `[K, 3]`（D=3 = x/y/vis 通用契约），**图事实** |
| `strides` | int64_list | 三尺度步长（3 项，全正） |
| `in_channels_list` | int64_list | 三尺度输入通道（3 项，全正） |
| `decode_folded` | bool | 必须 `true`（C7：图内已完成 dist2bbox×stride 与 kpts_decode） |
| `branch_depth` | int64 | 每尺度分支层数（实测 3 = CBS×2 + 1×1 尾），由图上 cbs 个数推出 |
| `cbs_channels` | int64_list | scale-major 展平的逐尺度逐层输出通道，长度 = `branch_depth×3`，每尺度末层 = 3K |

| 契约项 | 口径 | 位置 |
|---|---|---|
| 登记 | `params_schema` 7 项**全 required**、`backends={"cpu"}`、`gpu_backends` 空、**operator 级 `snapshot_visible=false`**（不进 `rule_set_version` ⇒ 既有 5 个 plan_hash 逐字不变） | src/AI/neural_network/v3/compile/lower.cpp:370 |
| `shape_fn` | `pose_head_shape_fn` 做**参数间语义自洽**校验（`kpt_channels==3K`、三尺度长度、`decode_folded=true`、`cbs_channels` 与 `branch_depth` 互洽且尾层=3K）；任一不符 ⇒ `shape_mismatch` 确定性拒绝（`V3IR3001` 族） | src/AI/neural_network/v3/compile/lower.cpp:177 |
| 执行侧消费 | T5 的 `PoseHeadOperator::setup` 读同样 7 个键真建逐尺度子算子链；`kpt_shape` 被删 ⇒ `V3C1001 + V3IR2003`（T7 覆盖该路径） | tests/ai/neural_network/v3/test_pose_e2e.cpp:640 |
| 成本 | `exec_plan` 的 `node_cost` 给 `pose_head` 确定性整数成本 `Σ(in_channels_list)×kpt_channels×branch_depth×256+8192`（det-only 图无 pose_head ⇒ 既有 5 值不受影响） | src/AI/neural_network/v3/compile/exec_plan.cpp:124 |

校验 pass 入口 `validate` 调用 `validate_task_head_specs`（src/AI/neural_network/v3/ir/validate.cpp:646），诊断码 `bad_head_spec` = 5004（include/AI/neural_network/v3/ir/validate.h:45）。只对**含 `branch_node` 的 head spec** 生效 ⇒ T1 的自由 metadata 不被误判；apply 与 validate 共用同一集合判据与报文（src/AI/neural_network/v3/ir/multitask.cpp:448）。

## 7. 共享 backbone 单实例

IR 的节点只存一份，两个任务的 branch_node 共享同一上游节点 ⇒ 编译后 plan 仍每节点一份实例（`plan.operators.size() == plan.nodes.size()`）。测试断言：

- IR 中 `stem` 节点计数 == 1；
- plan 中 `stem` 节点计数 == 1；
- 两个任务的 `task_upstream_nodes` 都含 `stem`（include/AI/neural_network/v3/ir/multitask.h:106）。

## 8. 导出/执行支持矩阵

| 形态 | 编译/执行 | ONNX 导出 | ONNX 导入（v3 matcher） |
|---|---|---|---|
| det + kpt 双任务（合成 IR） | ✅ 解释器执行，2 输出（det 拼接 + kpt `[1,kpt_channels,H,W]`） | ✅ **单 ONNX**：`detect_head` 展开为标准算子子图（T4-B2）+ 标注协议（T12），导出件 0 个自定义域节点 | ✅（标准域子图可被 v3 matcher 回吸成 detect_head 节点；该缺口已在 T4-B2 关闭） |
| 单输出拼接（本原语 IR） | ✅ | ✅ | ✅ round-trip 权重逐位 |
| 多输出（本原语 IR） | ✅ | ✅ 多输出 | ✅ 多输出导入 |

### 8.1 多任务发布形态：单 ONNX + 外部可解析标注（T12）

方案 §7（2026-11-15 用户裁定「单 ONNX 为唯一主路径」）要求：多任务模型必须能导出为**一个**标准 ONNX 文件，且 `tasks[]` / head spec / 位图声明可被外部解析。落地口径：

| 项 | 内容 |
|---|---|
| 图形态 | 同一张图（共享 backbone 单实例）；复合算子（c2f/sppf/detect_head）全部**展开为标准算子子图**导出（T4-A/T4-B1/T4-B2），导出件里没有 `com.mylib.v3` 自定义域节点 |
| tasks/head spec | metadata `mylib_tasks_json`：每任务全字段 + head spec 全参数 + 派生通道口径（`nc` / `species` / `class_species` / `kpt_shape` / `det_channels` / `reg_channels` / `class_kpt_offset` / `class_kpt_channels` / `loss_mask_shape`） |
| 后处理链 | metadata `mylib_postprocess_chain_json`：每任务处理器 key 声明（stage 由注册表解析期补全） |
| 位图 | metadata `mylib_bitmap_json`：per-value space + 非 none 空间集（`spaces`）+ 编译期 version/hash。**合成件 space 全 none、spaces=[]**：生产 lowering 未声明 value 空间、内置注册表也无 `required_out_space`（src/AI/neural_network/v3/compile/lower.cpp:342/358）；协议本身支持非 none，由正向件证明（frontend_onnx.md §9、位图空间用例 tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:725） |
| 无 task 声明 | 本页用例有 tasks ⇒ head spec 唯一载体是 `mylib_tasks_json`（`tasks[].head_spec`）；office 等**无 task 模型** `mylib_tasks_json=[]`，head 语义只在 detect_head 节点的 IR params 里（T4-B2 起导出件不再有自定义节点，`head_spec_json`/`params_json` 属性随之消失，frontend_onnx.md §11.2） |
| 外部核验 | 独立脚本 `t12_v3_logs/external_parse_check.py`（python onnx 1.23.2）：load + checker PASS、算子集合、标注逐键断言；**不注册 ctest**、不要求 onnxruntime 可执行 |
| 已知缺口（T4-B2 起关闭） | ~~自定义域节点由库自己解释；导出件不能再由 v3 matcher 导入~~——detect_head 自 T4-B2 起标准域分解，导出件（含本页 det+kpt 形态）可由 v3 matcher 回吸成 detect_head / pose_head 节点；detect_head 侧仍有的限制是 `block_order=reg_first` 不能导出（标准出口固定 `[dbox, cls]`，确定性拒绝 V3C1032，见 frontend_onnx.md §11.1） |
| tasks 生产 wiring 未做（T12 精确表述） | `tasks[]` 的挂接仍走 `attach_task_config`（include/AI/neural_network/v3/frontend/json/task_config.h:47），**目前只有用例/测试调用方**；JSON 前端不会自动消费 task_config，合成用例按 canonical 名手工构造并断言 canonicalize 幂等。⇒ 标注协议能「声明」tasks，但生产链路的自动挂接尚未打通 |
| post_processor stage/validate 口径不一致（T12 精确表述） | IR / 标注里的 `Task.post_processor` **只声明处理器 key**（stage 由处理器注册表解析期补全）；运行期按逗号/分号/空白切分整串再逐 key 查表，而 validate 侧只对**单 key** 查注册（`find_processor`）⇒ 「逗号链声明」在标注里可读、在运行期可执行，但校验口径与运行期切分口径不完全一致。如实登记，不宣称「标注即已可执行」 |

导出实现见 [frontend_onnx.md](./frontend_onnx.md) §11（复合算子的标准域子图、initializer 命名、标注协议键名）。

## 9. 测试索引与实测

| 用例 | 位置 | 覆盖 |
|---|---|---|
| `shared_backbone_single_instance_and_layout` | tests/ai/neural_network/v3/test_multitask_head_spec.cpp:177 | 共享 backbone 实例计数 == 1；kpt 通道 54、作物类 0 通道；embedding `{4,8}`、mask `{4,30}`；validate ok + compile 2 输出 |
| `species_table_change_no_code` | tests/ai/neural_network/v3/test_multitask_head_spec.cpp:246 | weed_a 8→6：通道 54→48、class 通道 24→18、mask 不变（max 10）、重编译通过、plan_hash 可区分 |
| `crop_species_cannot_have_keypoints` | tests/ai/neural_network/v3/test_multitask_head_spec.cpp:277 | 作物物种声明关键点 ⇒ `V3T1003` 确定性拒绝 |
| `executes_synthetic_input_with_kpt_channels` | tests/ai/neural_network/v3/test_multitask_head_spec.cpp:292 | 合成输入执行，2 输出；kpt 张量通道 == 54 |
| `synthetic_det_kpt_single_onnx`（T12） | tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:524 | nc=4 det+kpt 合成 IR → **单 ONNX**：tasks/head spec（nc / 物种表 / slot 映射 / KPT_SHAPE / det_channels / reg_channels）/ 后处理链 / 位图标注逐字段、输出声明序、自定义节点数、两次导出字节一致 |

2026-11-18 T12 收口前置实测（`t12_v3_logs/`）：合成 nc=4 det+kpt（weed_a/weed_b 各 3 点）→ 单 ONNX **6 节点 / 22 initializer / 3,974 元素 / 2 输出**；det `[1,8,12288]`、kpt `[1,18,64,64]`；`class_kpt_offset=[-1,-1,0,9]`、`class_kpt_channels=[0,0,9,9]`、`loss_mask_shape=[4,9]`、`kpt_shape=[3,3]`；外部脚本 `CHECKS=181 FAILED=0 VERDICT=PASS`（`external_parse_check.out`，含 office / 合成 multitask / 位图空间正向件三类；生成命令 `python t12_v3_logs/external_parse_check.py --dir t12_v3_logs --out t12_v3_logs/external_parse_check.out`）；plan_hash=`79ab3d56ec8dbd14` / bitmap=`c49bc414796a51d8`（thread_budget=4）。位图 `space` 7 项全 `"none"`、`spaces=[]`，属**声明缺失**（生产 lowering/内置注册表未声明空间），非协议缺失——协议非 none 由空间正向件 `space_maxpool_export.onnx` 证明（`spaces={channel,gemm,spatial}`）。

2026-11-15 T5 实现轮实测（t5_v3_logs/multitask2.out）：

| 项 | 值 |
|---|---|
| 双任务 IR | 6 节点（stem/p3/p4/p5/head_det/head_kpt），2 输出 |
| det_channels / kpt_channels | 8 / 54 |
| embedding / mask 形状 | `{4,8}` / `{4,30}` |
| 解释器输出 | 输出 0 `52224`（3 尺度拼接）；输出 1 `[1,54,16,16]` |
| 改表（8→6） | plan_a=`e3615427f3de0418` vs plan_b=`26024f2db075b5e4` |

## 10. 错误码

确定性前缀 `V3T`（head spec 派生/应用）与 `V3C1023`（任务配置解析）；测试按前缀断言，总表见 [compile.md](./compile.md) §5。

| 前缀 | 触发 | 位置 |
|---|---|---|
| `V3T1001` | head spec 参数缺失 / 类型不是 int64 或 string（`head_spec_from_params`） | src/AI/neural_network/v3/ir/multitask.cpp:248 |
| `V3T1002` | 类别→物种映射非法：`class_species` 长度 ≠ num_classes、物种下标越界、缺 class_species | src/AI/neural_network/v3/ir/multitask.cpp:182 |
| `V3T1003` | 作物物种声明了关键点（结构冲突）/ 关键点数为负 | src/AI/neural_network/v3/ir/multitask.cpp:166 |
| `V3T1004` | kpt 任务没有任何关键点通道 | src/AI/neural_network/v3/ir/multitask.cpp:415 |
| `V3T1005` | 任务分支节点缺失 / 算子种类与任务不符（期望集合：`conv2d` 或 `pose_head`） | src/AI/neural_network/v3/ir/multitask.cpp:406 |
| `V3T1006` | num_classes ≤ 0 / reg_max ≤ 0 / embed_dim < 0 | src/AI/neural_network/v3/ir/multitask.cpp:143 |
| `V3T1007`（T4 新增） | pose_head 分支：草种表派生 `kpt_channels` ≠ 图声明 `kpt_shape` 的 3K ⇒ 拒绝（K 无关：K=2/17 放行，只拒「派生≠3K」） | src/AI/neural_network/v3/ir/multitask.cpp:431 |
| `V3C1023` | task_config JSON 解析失败（非对象/缺 `tasks[]`/缺字段/类型不符/文件打不开/head spec 应用失败）；最小 schema 的 `V3T1004` 也从这里带出 | src/AI/neural_network/v3/frontend/json/task_config.cpp:86 |
| `V3D3009` | 数据层配置非法（类别表新口径的报文在此：保护作物 ≥1 且打击作物 ≥0、每类恰好 1 个 slot）——与 `V3T1007` 的分层关系见 §5.1 | src/AI/neural_network/v3/data/schema.cpp:55 |

校验 pass 侧的 `bad_head_spec` = 5004（include/AI/neural_network/v3/ir/validate.h:45）把这些不一致收进 `ValidateReport`（见 [ir.md](./ir.md) §5）。

## 11. 易错点（pose 接入，T8 登记）

1. **`pose_head.shape_fn` 的输出形状推导是 latent 缺陷（挂账，T8 选择不修）**：`pose_head_shape_fn` 在三尺度输入形状齐备时按「输入尺寸 ÷ stride」推 anchors（src/AI/neural_network/v3/compile/lower.cpp:288），但 `pose_head` 的三个输入本来就是**特征图**（80/40/20），再除一次 stride 会得到错误的 anchors（带形状的合成 IR 实测推成 `[1,9,110]`）。**真实前端 IR 的 `Value.shape` 为空**（matcher 只给权重/BN 参数设 shape）⇒ 该分支实测**休眠**；一旦被「带 `Value.shape` 的序列化/手工 IR」触发，结果是 `V3IR3001 shape_mismatch` 的**确定性拒绝（fail-closed，不是静默错）**，会阻塞合法图。T8 判定为**挂账不修**：①`lower.cpp` 不在 T8 允许改动清单内；②修复需重编 + 重跑 pose/validate 用例取证，与本轮「不构建」纪律冲突；③当前无触发路径、失败方向安全。**修法已知**：anchors 应取 `H*W`（不再除 stride）。留 T9/后续修复轮。
2. **`V3T1007` 会拒绝「改类别表」**：真 pose 图的 `kpt_shape=[K,3]` 是前端读图写死的图事实，草种表派生通道必须等于 3K（§6）。因此**在真 pose 图上换一张类别表**（不改模型）会被确定性拒绝——这是有意语义（配置不得改写图结构事实），不是 bug；要换表必须换图。K 无关：K=2/17 都放行。
3. **四布局键不在 `pose_head` 的 `params_schema`**：`class_kpt_offset` / `class_kpt_channels` / `species_kpt_channels` / `loss_mask_shape` 由 `apply_task_head_specs` 写进节点参数（§6），但未登记进 `pose_head` 的 `params_schema` ⇒ 无类型校验、无 required 校验（validate 只遍历 schema、不拒未知键）。后处理/loss 若从 plan 节点参数读这些键，拼写/类型错会到使用点才暴露；补 schema 需改 `lower.cpp`，挂账留后续轮。
4. **注册表可查 ≠ v1 工厂可创建**：`pose_head` 的契约在 v3 注册表登记，但 v1 键工厂 `OperatorRegistry::create("pose_head")` 确定性失败（T5 取「v3 侧 `instantiate` + `setup_table`」路线，`builtin_registry.cpp` 零改动；与 `activation` 先例同构）。用例必须覆盖 v3 创建路径（tests/ai/neural_network/v3/test_pose_e2e.cpp:636），不要按「v1 工厂有同名键」验。
5. **`pose_head` 已有 GPU 入口（T2 起）**：`supports_gpu()=true`、`gpu_backends={"dx12"}`，GPU 前向 `forward_multi_device` 与 GPU 反向 `backward_gpu_multi_tensor` 常驻执行；GPU 失败仍按既有通道回退 CPU 并计数（`bwd_gpu_failed_nodes` / `bwd_cpu_nodes`），回退前 `sync_cpu_backward_cache_from_gpu` 从 `cached_raw_gpu_` 重建 `cached_raw_`。CPU↔GPU 对拍与故障注入回退断言见 [executor.md](./executor.md) §12.3 与 test_v3_pose_train。
