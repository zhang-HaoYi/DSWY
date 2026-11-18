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

## 1. 多任务在 IR 中的位置

`Ir::tasks[]` 与 `Ir::outputs[]` 从 T1 起就是 IR 字段（include/AI/neural_network/v3/ir/ir.h:79）；T5 填充其语义：

| 字段 | 语义 | 位置 |
|---|---|---|
| `Task.kind` | 任务名 / 注册表 task kind（det / kpt / det+kpt；task kind 登记见 lower.cpp） | include/AI/neural_network/v3/ir/ir.h:81 |
| `Task.outputs` | 该任务的输出 value 名（必须同时在 `Ir::outputs` 声明） | include/AI/neural_network/v3/ir/ir.h:82 |
| `Task.head_spec` | 声明式 head 规格（类型化参数，见 §2） | include/AI/neural_network/v3/ir/ir.h:83 |
| `Task.post_processor` / `loss` / `metrics` | 后处理/损失/指标键（T6/T7 消费） | include/AI/neural_network/v3/ir/ir.h:84 |

task kind 是注册表契约：内置登记在 `ensure_builtin_registered`（src/AI/neural_network/v3/compile/lower.cpp:150；task kind 登记块见 :240 起的 `add_kind`），新增种类只改注册表（C6）。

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

`derive_head_layout`（src/AI/neural_network/v3/ir/multitask.cpp:112）由 head spec 派生 `HeadLayout`：

| 量 | 公式 | 位置 |
|---|---|---|
| det_channels | `4 + num_classes`（box 4 + cls nc，单输出拼接口径） | src/AI/neural_network/v3/ir/multitask.cpp:127 |
| reg_channels | `4 * reg_max`（DFL 两侧 × sides=4） | src/AI/neural_network/v3/ir/multitask.cpp:128 |
| kpt_channels | `Σ_species 3*K_s`，仅被类别引用的非作物物种（按草种独立通道） | src/AI/neural_network/v3/ir/multitask.cpp:188 |
| class_kpt_channels | 每类：作物类 = 0；杂草类 = 3*K_species | src/AI/neural_network/v3/ir/multitask.cpp:186 |
| class_kpt_offset | 每类关键点通道起点；-1 = 无 | src/AI/neural_network/v3/ir/multitask.cpp:184 |
| embedding_shape | `{nc, embed_dim}`（embed_dim=0 ⇒ 空，表示不做 embedding） | src/AI/neural_network/v3/ir/multitask.cpp:191 |
| loss_mask_shape | `{nc, 3*maxK}`（maxK = 被引用杂草物种的最大关键点数） | src/AI/neural_network/v3/ir/multitask.cpp:189 |

「按草种独立通道」与「类别 embedding」两者都做：前者把每个杂草物种的 3K_s 个关键点通道分配到独立区间；后者为每类声明一条 embed_dim 维参数（形状 `{nc, embed_dim}`，学习量在 T7 训练任务）。类别条件 gather 由 T6 后处理按 `class_kpt_offset`/`class_kpt_channels` 消费。

## 4. 一级作物：结构上无关键点通道

双防线中的**结构防线**（T5）：

- 物种级：`SpeciesKpt.crop == true` ⇒ `keypoints` 必须为 0，否则 `derive_head_layout` 确定性拒绝 `V3T1003`（src/AI/neural_network/v3/ir/multitask.cpp:139）；作物物种的 `species_kpt_channels` 恒为 0（src/AI/neural_network/v3/ir/multitask.cpp:148）。
- 类别级：`class_kpt_channels[作物类] == 0`，布局里根本没有这些通道（src/AI/neural_network/v3/ir/multitask.cpp:186）。
- 校验 pass：`validate_task_head_specs` 再断言「映射到作物物种的类别 kpt 通道 == 0」（函数入口 src/AI/neural_network/v3/ir/multitask.cpp:354；作物类 `class_kpt_channels` 断言 :409）。

这是**结构上无通道**，不是运行时过滤：作物类不会产出关键点张量通道，后处理（T6）的 veto 是第二道防线。kpt 任务若所有物种都是作物 ⇒ `V3T1004`（src/AI/neural_network/v3/ir/multitask.cpp:326）。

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

## 6. 应用到 IR 与校验

`apply_task_head_specs`（src/AI/neural_network/v3/ir/multitask.cpp:268）把布局写进分支节点参数：

| 任务种类 | 分支节点算子 | 写入参数 |
|---|---|---|
| det | `detect_head` | `num_classes` / `reg_max` / `branch_depth` / `strides` / `det_channels` / `task_kind` |
| kpt | `conv2d`（1×1 关键点分支） | `out_channels = kpt_channels` / `class_kpt_offset` / `class_kpt_channels` / `species_kpt_channels` / `embedding_shape` / `loss_mask_shape` |

节点算子种类不符 ⇒ `V3T1005`（src/AI/neural_network/v3/ir/multitask.cpp:307）。校验 pass 入口 `validate` 调用 `validate_task_head_specs`（src/AI/neural_network/v3/ir/validate.cpp:646），诊断码 `bad_head_spec` = 5004（include/AI/neural_network/v3/ir/validate.h:45）。只对**含 `branch_node` 的 head spec** 生效 ⇒ T1 的自由 metadata 不被误判。

## 7. 共享 backbone 单实例

IR 的节点只存一份，两个任务的 branch_node 共享同一上游节点 ⇒ 编译后 plan 仍每节点一份实例（`plan.operators.size() == plan.nodes.size()`）。测试断言：

- IR 中 `stem` 节点计数 == 1；
- plan 中 `stem` 节点计数 == 1；
- 两个任务的 `task_upstream_nodes` 都含 `stem`（include/AI/neural_network/v3/ir/multitask.h:83）。

## 8. 导出/执行支持矩阵

| 形态 | 编译/执行 | ONNX 导出 | ONNX 导入（v3 matcher） |
|---|---|---|---|
| det + kpt 双任务（合成 IR） | ✅ 解释器执行，2 输出（det 拼接 + kpt `[1,kpt_channels,H,W]`） | ✅ **单 ONNX**：`detect_head` 以自定义域节点 `DetectHead` 导出 + 标注协议（T12） | ❌（自定义域节点不在导入支持面；该缺口已在 §7 台账登记） |
| 单输出拼接（本原语 IR） | ✅ | ✅ | ✅ round-trip 权重逐位 |
| 多输出（本原语 IR） | ✅ | ✅ 多输出 | ✅ 多输出导入 |

### 8.1 多任务发布形态：单 ONNX + 外部可解析标注（T12）

方案 §7（2026-11-15 用户裁定「单 ONNX 为唯一主路径」）要求：多任务模型必须能导出为**一个**标准 ONNX 文件，且 `tasks[]` / head spec / 位图声明可被外部解析。落地口径：

| 项 | 内容 |
|---|---|
| 图形态 | 同一张图（共享 backbone 单实例）；复合算子（c2f/sppf/detect_head）以 `com.mylib.v3` 域节点导出，其余本原语照常展开 |
| tasks/head spec | metadata `mylib_tasks_json`：每任务全字段 + head spec 全参数 + 派生通道口径（`nc` / `species` / `class_species` / `kpt_shape` / `det_channels` / `reg_channels` / `class_kpt_offset` / `class_kpt_channels` / `loss_mask_shape`） |
| 后处理链 | metadata `mylib_postprocess_chain_json`：每任务处理器 key 声明（stage 由注册表解析期补全） |
| 位图 | metadata `mylib_bitmap_json`：per-value space + 非 none 空间集（`spaces`）+ 编译期 version/hash。**合成件 space 全 none、spaces=[]**：生产 lowering 未声明 value 空间、内置注册表也无 `required_out_space`（src/AI/neural_network/v3/compile/lower.cpp:342/358）；协议本身支持非 none，由正向件证明（frontend_onnx.md §9、位图空间用例 tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:725） |
| 无 task 声明 | 本页用例有 tasks ⇒ `head_spec_json == tasks[0].head_spec`；office 等**无 task 模型** `head_spec_json="{}"`，head 语义只在 `params_json`（frontend_onnx.md §11.2） |
| 外部核验 | 独立脚本 `t12_v3_logs/external_parse_check.py`（python onnx 1.23.2）：load + checker PASS、算子集合、标注逐键断言；**不注册 ctest**、不要求 onnxruntime 可执行 |
| 已知缺口 | 自定义域节点由库自己解释；**导出件不能再由 v3 matcher 导入**（导入只支持标准域），该缺口在方案 §7 台账登记 |
| tasks 生产 wiring 未做（T12 精确表述） | `tasks[]` 的挂接仍走 `attach_task_config`（include/AI/neural_network/v3/frontend/json/task_config.h:47），**目前只有用例/测试调用方**；JSON 前端不会自动消费 task_config，合成用例按 canonical 名手工构造并断言 canonicalize 幂等。⇒ 标注协议能「声明」tasks，但生产链路的自动挂接尚未打通 |
| post_processor stage/validate 口径不一致（T12 精确表述） | IR / 标注里的 `Task.post_processor` **只声明处理器 key**（stage 由处理器注册表解析期补全）；运行期按逗号/分号/空白切分整串再逐 key 查表，而 validate 侧只对**单 key** 查注册（`find_processor`）⇒ 「逗号链声明」在标注里可读、在运行期可执行，但校验口径与运行期切分口径不完全一致。如实登记，不宣称「标注即已可执行」 |

导出实现见 [frontend_onnx.md](./frontend_onnx.md) §11（自定义域节点、initializer 命名、标注协议键名）。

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
| `V3T1001` | head spec 参数缺失 / 类型不是 int64 或 string（`head_spec_from_params`） | src/AI/neural_network/v3/ir/multitask.cpp:56 |
| `V3T1002` | 类别→物种映射非法：`class_species` 长度 ≠ num_classes、物种下标越界、缺 class_species | src/AI/neural_network/v3/ir/multitask.cpp:155 |
| `V3T1003` | 作物物种声明了关键点（结构冲突）/ 关键点数为负 | src/AI/neural_network/v3/ir/multitask.cpp:139 |
| `V3T1004` | kpt 任务没有任何关键点通道 | src/AI/neural_network/v3/ir/multitask.cpp:326 |
| `V3T1005` | 任务分支节点缺失 / 算子种类与任务不符 | src/AI/neural_network/v3/ir/multitask.cpp:307 |
| `V3T1006` | num_classes ≤ 0 / reg_max ≤ 0 / embed_dim < 0 | src/AI/neural_network/v3/ir/multitask.cpp:116 |
| `V3C1023` | task_config JSON 解析失败（非对象/缺 `tasks[]`/缺字段/类型不符/文件打不开/head spec 应用失败） | src/AI/neural_network/v3/frontend/json/task_config.cpp:86 |

校验 pass 侧的 `bad_head_spec` = 5004（include/AI/neural_network/v3/ir/validate.h:45）把这些不一致收进 `ValidateReport`（见 [ir.md](./ir.md) §5）。
