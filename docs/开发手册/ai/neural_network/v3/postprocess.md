# v3/run/processors（后处理注册化 + 七步管线 + per-stream 时序状态处理器 + 结构化候选输出）

> 模块文件：include/AI/neural_network/v3/run/processors/（postprocess_types.h、postprocess_config.h、safety_zone.h、decode.h、processor.h、stream_state.h、builtin_processors.h、pipeline.h）、src/AI/neural_network/v3/run/processors/（同名 .cpp）
> 职责：把「后处理」从执行器里的分支逻辑变成**注册表契约**（`registry::ProcessorDesc`），并用一条**顺序固定**的七步管线产出结构化候选（`FrameDocument` / `Record`）；识别侧只做第一层门控，`fire_allowed` 等三个字段归控制侧。
> 构建目标：`ai_neural_network_v3_processors`（src/AI/neural_network/CMakeLists.txt:247）
> 阶段：**T6 第二阶段**——第 1–5、7 步无状态处理器 + 第 6 步 per-stream 时序状态处理器（含状态生命周期、有序推进、乱序/丢帧、并发契约）全部实现（见 §9）。
> 真源（逐字对齐，不得自创字段名或阈值）：
> - `E:\文档\work_space\python\除草机-框选-关键点模型\docs\阈值表.md` §1（后处理安全链路全部参数，含占位值与责任方）
> - 同工程 `docs\控制接口文档.md`（字段契约 / 六类 veto / priority 定档 / D1–D3 修复后语义 / 产区作物红线）
> - 同工程 `docs\安全需求文档.md`（识别侧边界与 C4 责任划分）
> - 同工程 `docs\数据集格式要求.md`（唯一真源 `src/keypoint_schema.py`：nc=4，class 0 asparagus 只框无点，1/2/3 草各独占 1 slot，KPT_SHAPE=(3,3)，vis 只用 0/1）
> - 同工程 `src\temporal.py` + `src\postprocess.py` 第 6/7 步（**时序语义唯一依据**：关联三条件、single_frame_mode、豁免标记、priority floor 方向）
> 交叉链接：[multitask.md](./multitask.md)、[registry.md](./registry.md)、[ir.md](./ir.md)、[executor.md](./executor.md)

## 目录

- [1. 模块职责与边界](#1-模块职责与边界)
- [2. 七步管线与定序理由](#2-七步管线与定序理由)
- [3. 处理器契约与注册方式（C6）](#3-处理器契约与注册方式c6)
- [4. 结构化输出：FrameDocument / Record 字段表](#4-结构化输出framedocument--record-字段表)
- [5. 阈值表（安全链路，逐项 == 阈值表 §1）](#5-阈值表安全链路逐项--阈值表-1)
- [6. 六类 veto（封闭枚举）与 overlap_crop 的作物类别](#6-六类-veto封闭枚举与-overlap_crop-的作物类别)
- [7. 一级作物双防线](#7-一级作物双防线)
- [8. 安全区几何与 allowed_offset](#8-安全区几何与-allowed_offset)
- [9. 时序（第 6 步）：per-stream 状态处理器（语义 / 生命周期 / 有序 / 并发）](#9-时序第-6-步per-stream-状态处理器语义--生命周期--有序--并发)
- [10. 确定性、错误码与责任边界](#10-确定性错误码与责任边界)
- [11. 测试索引与实测](#11-测试索引与实测)
- [12. det-only（单任务检测）口径：office / COCO 80 类](#12-det-only单任务检测口径office--coco-80-类)
- [13. pose 裁剪链（4 步）与字段口径（T6 裁定 / T7 实测）](#13-pose-裁剪链4-步与字段口径t6-裁定--t7-实测)

## 1. 模块职责与边界

| 组件 | 文件 | 职责 |
|---|---|---|
| `PostprocessConfig` | include/AI/neural_network/v3/run/processors/postprocess_config.h:142 | `safety.yaml` §1 的 C++ 镜像（字段名/缺省值逐项一致，可选 JSON 载入） |
| `HeadBinding` | include/AI/neural_network/v3/run/processors/decode.h:52 | 由 T5 的 `HeadLayout` 派生「类别 → 关键点 slot / 通道」，作物类结构上 0 通道 |
| `nms_per_class` / `decode_detections` | include/AI/neural_network/v3/run/processors/decode.h:235 | 第 1 步 NMS 与坐标域反算（letterbox → 原图像素） |
| `gather_keypoint` | include/AI/neural_network/v3/run/processors/decode.h:255 | 第 2 步类别条件 gather（只取本类那一个 slot） |
| `nearest_protected` / `allowed_offset_from_distance` | include/AI/neural_network/v3/run/processors/safety_zone.h:80 | 第 4/5 步几何与算术（只测量、不裁定） |
| `ProcessorDesc`（注册表契约） | include/AI/neural_network/v3/registry/registry.h:218 | stage / 输入输出签名 / 参数 schema / stateful / 函数入口 |
| `ProcessorChain` / `resolve_processor_chain` | include/AI/neural_network/v3/run/processors/processor.h:203 | 解析 IR `Task.post_processor` 声明并按 stage 定序（**唯一排序点**） |
| `StreamStateStore`（状态存储契约） | include/AI/neural_network/v3/run/processors/processor.h:126 | per-stream 状态存储抽象：create / reset / destroy / clear_all / advance / 计数与快照 |
| `PerStreamStateStore`（实现） | include/AI/neural_network/v3/run/processors/stream_state.h:95 | 关联 / 淘汰 / 有序推进 / 乱序丢帧记数 / per-stream 互斥 + busy 拒绝 |
| `StreamLease`（独占凭证） | include/AI/neural_network/v3/run/processors/stream_state.h:73 | 调用方持有某 stream 的独占进入权；持有期间 advance 确定性 busy（V3P1010） |
| `FrameDocument` / `Record` | include/AI/neural_network/v3/run/processors/postprocess_types.h:166 | 控制接口文档 §2 的**子集**（见 §4.1）+ §3 记录字段契约 + 确定性 JSON |
| `run_postprocess` | include/AI/neural_network/v3/run/processors/pipeline.h:71 | 七步唯一执行入口（只按链序调用 `entry`，无分派 if-else；有状态链的 store/stream 门在这里） |

边界（C4 / 安全需求文档）：

```
fire_allowed = vision_pass && control_safety_check && hardware_interlock
```

识别侧只产出 `vision_pass` 与可被独立否决的证据。`FrameDocument` **没有** `fire_allowed` / `control_safety_check` / `hardware_interlock` 成员（结构上不给任何默认 true 的路径），序列化时显式写 `null` + `fire_allowed_owner="control_side"` + 说明文本（include/AI/neural_network/v3/run/processors/postprocess_types.h:81，src/AI/neural_network/v3/run/processors/postprocess_types.cpp:324）。用例用成员检测模板 + JSON null 双向断言（tests/ai/neural_network/v3/test_postprocess_veto.cpp:525）。

> ⚠ 噪声数据/占位标定：`offset.mm_per_px=0.1` 是**占位值**（未经相机标定），本模块输出的毫米量不得成为任何安全结论。

## 2. 七步管线与定序理由

管线名字与顺序（与 Python `src/postprocess.py::PIPELINE_STEPS` 逐字一致）：

| 步 | 处理器 key | 内容 | 产出 |
|---|---|---|---|
| 1 | `v3.pp.nms` | NMS（conf 0.25 / iou 0.7 / max_det 100 / class_agnostic=false） | `ctx.detections` |
| 2 | `v3.pp.class_gather` | 类别条件 gather + 类别门（class_gate）+ 作物结构性零关键点 | `ctx.records` |
| 3 | `v3.pp.box_gate` | 框滤关键点（kp_in_box / kp_in_other_box / kp_in_protected_box + low_kp_conf） | 记录字段 + veto |
| 4 | `v3.pp.safety_zone` | 安全区几何（d = min d_box、in_zone = min d_zone == 0）+ overlap 判据 | `d_to_asparagus` + veto |
| 5 | `v3.pp.allowed_offset` | `min(max_offset, d - r_spot - margin - u)` + too_close / high_risk | `allowed_offset` |
| 6 | `v3.pp.temporal` | 时序一致性：per-stream 状态（连续 `window_frames` 帧稳定 + 单帧 exempt/veto/error 三档） | `temporal_frames_seen` / `temporal_exemptions` / `temporal_unstable` |
| 7 | `v3.pp.risk_grading` | priority / vision_pass / veto_reason 汇总（含单帧 floor） | 最终记录 |

定序理由（每条都能在 src/AI/neural_network/v3/run/processors/builtin_processors.cpp:45 起的七个入口里逐段对照）：

- **NMS 先于 gather**：不然后处理要为几万个低分 anchor 取关键点；
- **gather 先于框滤**（控制接口文档 §5A）：四个类别共用同一份 `kpt_shape=[3,3]`，草种 A/B/C 各占一个 slot；不先定位到本类那一个 slot，框滤会拿**别的草种的点**判本类框内/框外 —— 最危险的方向是「把别的草种的点判成在框内、几何可信」，让语义上不属于本目标的坐标进入 `d` / `allowed_offset`；
- **框滤先于安全区**：不在自己框里的点没有几何可信度，先算安全距离只会得到看似精确的垃圾；
- **安全区先于 allowed_offset**：`allowed_offset` 的 `d` 就是安全区几何给出的距离，反过来算没有来源；
- **allowed_offset 先于时序**：时序只负责「这个点在时间上稳不稳」，不该因为稳定就复活已被几何否掉的目标；
- **风险分级最后**：它汇总前面全部结论（veto 集合 + allowed_offset + 第 6 步写入的单帧豁免标记）。

顺序的实现方式：管线**只**按 `ProcessorChain` 的顺序调用 `desc->entry`（src/AI/neural_network/v3/run/processors/pipeline.cpp:142），链在解析期按 stage 升序排好（src/AI/neural_network/v3/run/processors/processor.cpp:41），运行期若发现 stage 倒退直接确定性拒绝 —— 运行期不排序、不决策（C9）。

> ★ **两条链并存（T6 裁定）**：本章七步是库内 `builtin_processor_chain_spec()` 的**全链**口径（office / 合成 multitask / 既有用例继续用全链，返回值不动 ⇒ `rule_set_version` 与 5 个 plan_hash 不变）；**魔改 pose 走裁剪链 4 步**，见 §13。

有状态处理器的上下文门（run 期唯一判定点，src/AI/neural_network/v3/run/processors/pipeline.cpp:73）：链里只要有一个 `stateful=true` 的处理器，`run_postprocess` 就要求 ①非空 `StreamStateStore*`、②非空 stream 键，否则 `V3P1008` / `V3P1009` 确定性失败（**不给任何「无状态误用」的静默路径**）。无状态链（第 1–5、7 步）不要求 store，这是「无状态可并行」的前提。

## 3. 处理器契约与注册方式（C6）

### 3.1 契约字段（进注册表快照 ⇒ 影响 RuleSetVersion）

| 字段 | 语义 | 位置 |
|---|---|---|
| `key` | 处理器键（IR `Task.post_processor` 里声明的名字） | include/AI/neural_network/v3/registry/registry.h:219 |
| `stage` | 管线步号 1..7；0 = 未声明（链解析拒绝） | include/AI/neural_network/v3/registry/registry.h:223 |
| `consumes` / `produces` | 输入/输出签名（消费、产出哪些上下文与记录字段） | include/AI/neural_network/v3/registry/registry.h:225 |
| `params_schema` | 参数 schema（`ParamSpec` 列表，与算子同一套类型） | include/AI/neural_network/v3/registry/registry.h:224 |
| `stateful` | 有状态处理器（按 stream 隔离；同 stream 不可并发进入） | include/AI/neural_network/v3/registry/registry.h:220 |
| `entry` | 函数入口 `ProcessorFn`；快照只记存在性 0/1（C12 无指针） | include/AI/neural_network/v3/registry/registry.h:227 |

快照字段写入见 src/AI/neural_network/v3/registry/registry.cpp:360（`stage`）与 src/AI/neural_network/v3/registry/registry.cpp:373（`has_entry`）。空处理器集合时该数组为空 ⇒ 未登记处理器的注册表快照与 T1–T5 逐字节一致；**登记处理器会让 `rule_set_version` 变化，这是预期行为**（§7 台账已登记）。

### 3.2 登记方式（与 `registry/builtin_rules.cpp` 同款：独立入口 + 幂等）

- `ensure_builtin_processors(reg)`（src/AI/neural_network/v3/run/processors/builtin_processors.cpp:477）：已有同名则跳过，不覆盖；
- `global_registry_with_builtin_processors()`（include/AI/neural_network/v3/run/processors/builtin_processors.h:34）：把内置算子契约 + 七个处理器一起挂到 `Registry::global()`，两次调用返回同一实例、快照稳定（跨进程同输入 `rule_set_version` 稳定）；
- `builtin_processor_chain_spec()`（include/AI/neural_network/v3/run/processors/builtin_processors.h:40）：七步规范声明串，可直接写进 `Task.post_processor`。

### 3.3 新增处理器零代码（C6 对照单测）

`tests/ai/neural_network/v3/test_postprocess_veto.cpp:629` 的 `custom_processor_zero_code`：注册 `test.pp.probe`（stage 3）→ 写进 IR `Task.post_processor` → `resolve_task_processor_chain` 解析 → `run_postprocess` 执行。断言：链里出现该处理器、实际执行序为
`v3.pp.nms → v3.pp.class_gather → test.pp.probe → v3.pp.box_gate → … → v3.pp.risk_grading`，且它写的诊断出现在 `FrameDocument.diagnostics`。**管线与执行器代码零改动** —— 它们只认 `desc->entry`。

## 4. 结构化输出：FrameDocument / Record 字段表

### 4.1 帧级（`FrameDocument`，include/AI/neural_network/v3/run/processors/postprocess_types.h:166）

| 字段 | 类型 | 语义 |
|---|---|---|
| `frame_id` | string | 帧标识 |
| `frame_index` | int64 | 序列内序号（0 起） |
| `timestamp` | double | 采集时刻（秒） |
| `image_hw` | [int64,int64] | 原图 (高, 宽)；★ bbox/kp 都在这个坐标系里 |
| `imgsz` | int64 | 网络输入边长 |
| `letterbox_ratio` / `letterbox_pad` | double / [double,double] | 预处理反算参数（序列化进 `preprocess`） |
| `diagnostics` | map<string,string> | 七步逐步计数与参数（`step1_nms.*` … `step7_risk_grading.*` + `pipeline.trace` + 责任说明） |
| `records` | Record[] | 本帧全部记录（草种候选 + 保护区作物证据） |

序列化额外写：派生计数 `n_records` / `n_targets` / `n_vision_pass`（按 `records` 现算，src/AI/neural_network/v3/run/processors/postprocess_types.cpp:324），以及 `fire_allowed=null`、`fire_allowed_owner`、`fire_allowed_note`、`control_safety_check=null`、`hardware_interlock=null`、`vision_layer`、`data_note`。

**帧级字段子集声明（本阶段，★ 接口事实）**：本阶段 `FrameDocument` 是控制接口文档 §2 的**子集**，不是 §2 的全部字段：

- **已含**（结构成员）：`frame_id`、`timestamp`、`frame_index`、`image_hw`、`imgsz`、`preprocess`（序列化子字段 `letterbox_ratio` / `letterbox_pad` / `coordinate_space`）、`records`、`diagnostics`；
- **序列化恒写（非成员，值固定）**：`fire_allowed=null`、`fire_allowed_owner`、`fire_allowed_note`、`control_safety_check=null`、`hardware_interlock=null`、`vision_layer`、`data_note`，以及派生计数 `n_records` / `n_targets` / `n_vision_pass`；
- **本阶段未含（留 T11 集成时补齐）**：`source` / `backend` / `weights` / `config` —— 这四个字段来自执行器/推理后端与 `safety.yaml` 摘要，处理器层拿不到，本阶段不臆造成员；控制侧消费时不得假定它们存在。

明确口径：**本阶段 FrameDocument 为控制接口文档 §2 的子集，source/backend/weights/config 留 T11 集成时补齐**；在此之前，下游按 §2 读取必须做存在性判断（不得假定 §2 的字段都已落地）。

### 4.2 记录级（`Record`，include/AI/neural_network/v3/run/processors/postprocess_types.h:97）

控制接口文档 §3.1 必需字段：`frame_id`、`timestamp`、`class_id`、`class_conf`、`bbox`、`kp`、`kp_conf`、`kp_uncertainty`、`d_to_asparagus`、`allowed_offset`、`priority`、`vision_pass`、`veto_reason`。

可追溯性扩展（§3.2）：`veto_reasons`、`class_name`、`kp_slot`、`class_margin`、`class_runner_up_conf`、`kp_in_box`、`kp_in_other_box`、`kp_in_protected_box`、`is_target`、`risk_flag`、`safety_geometry`、`temporal_frames_seen`、`temporal_exemptions`、`nearest_asparagus_index`、`nearest_asparagus_zone_index`、`raw_index`。

T6 扩展：`overlap_crop_class_id` / `overlap_crop_class_name` / `overlap_crop_is_asparagus` / `overlap_crop_classes`（include/AI/neural_network/v3/run/processors/postprocess_types.h:133），以及只读视图 `veto_reason_strings()` / `veto_category_strings()`（include/AI/neural_network/v3/run/processors/postprocess_types.h:139）。

★ **残余风险与接口约定（不是可选字段）**：控制侧若只读 `veto_reason` 主串，会丢掉「踩到的是哪种作物」的信息 —— 主串在非芦笋作物与多作物同时命中时**恒渲染 `overlap_asparagus`**（六类封闭枚举约束，见 §6）。因此控制侧**必须同时读** `overlap_crop_class_id` / `overlap_crop_class_name` / `overlap_crop_is_asparagus` / `overlap_crop_classes` 四个字段来判断作物类别；这是**接口约定，不是可选字段**，缺失即视为违反契约（质量轮 B 门已登记该残余风险）。

三条运行期不变量（`validate_record`，src/AI/neural_network/v3/run/processors/postprocess_types.cpp:157；违反 ⇒ `V3P1006`）：

1. 保护区作物记录（`is_target=false`）的 `kp` / `kp_conf` / `kp_uncertainty` / `kp_slot` 必须全空，`priority == -1`，`vision_pass == false`，**且不得携带时序状态**（`temporal_frames_seen == 0`、`temporal_exemptions` 为空）；
2. 候选记录 `kp` 与 `kp_conf` 必须同时存在（低置信度要 veto 而不是丢点），有 kp 就必须有 `kp_slot`；
3. `vision_pass == true` ⇒ `is_target && veto_reasons.empty()`。

### 4.3 priority 定档（越小越危险；src/AI/neural_network/v3/run/processors/pipeline.cpp:27）

| 值 | 条件 |
|---|---|
| `-1` | `is_target=false`（保护区作物证据记录专用） |
| `-2` | 有任意 veto |
| `0` | `allowed_offset < min_tol` 且 `below_min_tol_action="high_risk"`（`risk_flag="high_risk_below_min_tol"`） |
| `1` | `allowed_offset < offset_tiers_mm[0]`（< 2.0 mm） |
| `2` | `< 6.0 mm` |
| `3` | `< 15.0 mm` |
| `4` | 其余（`allowed_offset` ≥ 最后一档，或为 `null`） |

之后：`kp_in_other_box && penalize_in_other_box` ⇒ `priority += in_other_box_penalty`（只在无 veto / 非 high_risk 分支施加）；**单帧豁免 floor**（第 6 步写入 `temporal_single_frame_exempt` 后施加：`priority = max(priority, single_frame_priority_floor)`，对 `priority > -1` 的**每一档**生效，含 high_risk 的 0 档；作物 -1 与 veto -2 不受影响）；最后 `min_priority..max_priority` 钳制。

★ 方向易读反：`priority` 越小越危险，所以 `single_frame_priority_floor=2` 是「危险性**不高于**第 2 档」，即单帧结论永远进不了 0/1 两档（控制接口文档 §3.4）。语义是**单帧结论被降级接受**，不是被时序验证过。

## 5. 阈值表（安全链路，逐项 == 阈值表 §1）

C++ 侧无 YAML：`default_postprocess_config()`（include/AI/neural_network/v3/run/processors/postprocess_config.h:154）逐项等于阈值表当前值，`tests/ai/neural_network/v3/test_postprocess_safety.cpp:30` 硬编码期望看守（防漂移）。JSON 载入键路径与 `safety.yaml` 同构（可选 `{"safety":{…}}` 包裹；缺键 ⇒ `V3P1007`，不做静默兜底）。

| 参数路径（safety.yaml） | 字段 | 当前值 | 单位 | 占位值 | 责任方 |
|---|---|---|---|---|---|
| `nms.conf_threshold` | `nms.conf_threshold` | 0.25 | 概率 | — | 识别侧 |
| `nms.iou_threshold` | `nms.iou_threshold` | 0.7 | IoU | — | 识别侧 |
| `nms.max_det` | `nms.max_det` | 100 | 个 | — | 识别侧 |
| `nms.class_agnostic` | `nms.class_agnostic` | false | 布尔 | — | 识别侧 |
| `class_gate.min_class_conf` | `class_gate.min_class_conf` | 0.25 | 概率 | — | 识别侧 |
| `class_gate.min_margin` | `class_gate.min_margin` | 0.1 | 概率差 | — | 识别侧 |
| `class_gate.keep_as_evidence` | `class_gate.keep_as_evidence` | true | 布尔 | — | 识别侧 |
| `keypoint_gate.box_tolerance_px` | `keypoint_gate.box_tolerance_px` | 4.0 | 像素 | — | 识别侧 |
| `keypoint_gate.min_kp_conf` | `keypoint_gate.min_kp_conf` | 0.55 | 概率 | — | 识别侧 |
| `keypoint_gate.penalize_in_other_box` | `keypoint_gate.penalize_in_other_box` | true | 布尔 | — | 识别侧 |
| `safety_zone.geometry` | `safety_zone.geometry` | rect | 枚举 | — | 识别侧（结构）/ 控制侧（推荐值） |
| `safety_zone.ellipse_axis_ratio` | `safety_zone.ellipse_axis_ratio` | 0.5 | 比值 (0,1] | — | ★控制/系统安全 |
| `safety_zone.margin_mm` | `safety_zone.margin_mm` | 10.0 | 毫米 | ★占位 | ★控制/系统安全 |
| `offset.r_spot_mm` | `offset.r_spot_mm` | 0.5 | 毫米 | ★占位 | ★控制/硬件 |
| `offset.min_tol_mm` | `offset.min_tol_mm` | 1.0 | 毫米 | ★占位 | ★控制/系统安全 |
| `offset.max_offset_mm` | `offset.max_offset_mm` | 30.0 | 毫米 | ★占位 | ★控制/系统安全 |
| `offset.u_conf_anchors` | `offset.u_conf_anchors` | [0,0.3,0.5,0.65,0.75,0.9,1.0] | 概率 | — | 识别侧（形态）/控制侧（量级） |
| `offset.u_mm_at_anchors` | `offset.u_mm_at_anchors` | [8,5,3.5,2.5,1.5,0.6,0.2] | 毫米 | — | ★控制/系统安全 |
| `offset.below_min_tol_action` | `offset.below_min_tol_action` | veto | 枚举 | — | ★控制/系统安全 |
| `offset.mm_per_px` | `offset.mm_per_px` | 0.1 | 毫米/像素 | ★占位 | ★控制/系统安全 |
| `temporal.window_frames` | `temporal.window_frames` | 2 | 帧 | — | 识别侧（第二阶段消费） |
| `temporal.assoc_tol_px_min` | `temporal.assoc_tol_px_min` | 3.0 | 像素 | — | 识别侧（第二阶段消费） |
| `temporal.assoc_tol_ratio` | `temporal.assoc_tol_ratio` | 0.05 | 比值 | — | 识别侧（第二阶段消费） |
| `temporal.assoc_iou_min` | `temporal.assoc_iou_min` | 0.3 | IoU | — | 识别侧（第二阶段消费） |
| `temporal.single_frame_policy` | `temporal.single_frame_policy` | exempt | 枚举 | — | 识别侧（第二阶段消费） |
| `temporal.single_frame_priority_floor` | `temporal.single_frame_priority_floor` | 2 | 整数 | — | 识别侧（第二阶段消费） |
| `priority.offset_tiers_mm` | `priority.offset_tiers_mm` | [2.0,6.0,15.0] | 毫米 | ★占位 | 识别侧 / 与安全阈值表对齐 |
| `priority.in_other_box_penalty` | `priority.in_other_box_penalty` | 1 | 档 | — | 识别侧 |
| `priority.min_priority` | `priority.min_priority` | -2 | 整数 | — | 识别侧 |
| `priority.max_priority` | `priority.max_priority` | 9 | 整数 | — | 识别侧 |
| `output.write_summary` | `output.write_summary` | true | 布尔 | — | 识别侧 |
| `output.include_asparagus_records` | `output.include_asparagus_records` | true | 布尔 | — | 识别侧 |

字段定义见 include/AI/neural_network/v3/run/processors/postprocess_config.h:44（nms）与 include/AI/neural_network/v3/run/processors/postprocess_config.h:122（priority）；换算只发生在 `margin_px = margin_mm / mm_per_px`（include/AI/neural_network/v3/run/processors/postprocess_config.h:167，缺省 100 px）。

★ 两个口径陷阱（已在用例里钉住）：

1. **`class_ambiguous` 的「置信度低」分支在缺省配置下不可达**：`conf_threshold == min_class_conf == 0.25` 且 NMS 用严格大于，因此过了 NMS 的框 `class_conf > 0.25`，只有 `min_margin`（概率差）分支会触发。想验证低置信度分支必须显式抬高 `min_class_conf`（tests/ai/neural_network/v3/test_postprocess_veto.cpp:63 的第二个场景把门槛抬到 0.5）。
2. **`overlap` 与 `too_close` 不一定同时出现**：关键点落在作物**原始框**内时 `d = 0` ⇒ `allowed_offset = -10.7` 必然 `too_close`；但关键点落在「外扩矩形**角部**」时 `d_zone = 0`（overlap 成立）而 `d = margin×√2 ≈ 14.1 mm` ⇒ `allowed_offset ≈ 3.4 mm`（不 too_close）。这是语义固有形态（控制接口文档 §5.1 已登记），不是 bug。

## 6. 六类 veto（封闭枚举）与 overlap_crop 的作物类别

枚举定义：include/AI/neural_network/v3/run/processors/postprocess_types.h:52（**六类封闭**，新增第七类属接口变更，禁止）。

| 线上字符串 | 内部类别名 | 步 | 何时产生 | 证据字段 |
|---|---|---|---|---|
| `class_ambiguous` | 同名 | 2 | 本类置信度 < `min_class_conf` **或** 与次优类概率差 < `min_margin` | `class_conf` / `class_margin` / `class_runner_up_conf` |
| `kp_out_of_box` | 同名 | 3 | 关键点不在**自己的**检测框内（含 `box_tolerance_px`） | `kp` / `bbox` / `kp_in_box` |
| `low_kp_conf` | 同名 | 3 | **草种本 slot** 的 vis < `min_kp_conf`（**绝不用来挡作物**） | `kp_conf` |
| `overlap_asparagus` | `overlap_crop` | 4 | 关键点落入保护区作物安全区（`min(d_zone) == 0`，任一框踩中即算） | `d_to_asparagus` / `nearest_asparagus_zone_index` / `safety_geometry` / `overlap_crop_*` |
| `too_close` | 同名 | 5 | `allowed_offset < min_tol` 且处置为 `veto` | `allowed_offset` / `d_to_asparagus` / `kp_uncertainty` |
| `temporal_unstable` | 同名 | 6 | 连续被看到帧数 < `window_frames`（**第二阶段已实现**，见 §9；单帧 exempt 时不产生） | `temporal_frames_seen` / `temporal_exemptions` |

规则：

- 一条记录可同时触发多条；`veto_reasons` 按管线顺序全记，`veto_reason` 取（步号, 线上字符串字典序）最小的一条（`select_primary_veto`，src/AI/neural_network/v3/run/processors/postprocess_types.cpp:107，与 Python `min(key=(VETO_STEP, name))` 等价）。
- `vision_pass = is_target && veto_reasons.empty()`；**没有加权打分放行路径**。
- `overlap_crop` 携带作物类别：`overlap_crop_class_id`（argmin(d_zone) 那个框的类别）、`overlap_crop_class_name`、`overlap_crop_is_asparagus`（唯一命中作物恰为 `class 0 = asparagus`，include/AI/neural_network/v3/run/processors/postprocess_types.h:94）、`overlap_crop_classes`（全部命中类别，去重升序）。
- 线上主串渲染：第 4 步命中作物为 asparagus 时渲染 `overlap_asparagus`（与六类语义一致）；非芦笋作物（如 pepper）与多作物同时命中时**线上仍是 `overlap_asparagus`**（封闭枚举里只有这一个第 4 步成员），作物类别由 `overlap_crop_*` 携带，`veto_categories` 里能读到内部类别名 `overlap_crop`。这样做既不新增第七类，也不让控制侧「靠字符串猜作物」。

## 7. 一级作物双防线

红线（安全需求文档 §1）：芦笋/辣椒等保护区作物**永不产生关键点、永不进入激光候选**。

| 防线 | 机制 | 位置 | 用例 |
|---|---|---|---|
| 结构（T5） | 作物类 `class_kpt_channels == 0`；`HeadBinding` 里 `has_keypoints=false`、`slot=-1`、`kpt_channel=-1` ⇒ `gather_keypoint` 恒 `nullopt`（与任何 vis/阈值无关） | src/AI/neural_network/v3/run/processors/decode.cpp:33（绑定派生）、src/AI/neural_network/v3/run/processors/decode.cpp:377（gather） | tests/ai/neural_network/v3/test_postprocess_decode.cpp:177、tests/ai/neural_network/v3/test_postprocess_veto.cpp:413 |
| 后处理（T6） | 关键点落入作物框 ⇒ `kp_in_protected_box=true`（独立信号，恒记录）+ 第 4 步 `overlap` 判据必 veto | src/AI/neural_network/v3/run/processors/builtin_processors.cpp:152（框滤三布尔）、src/AI/neural_network/v3/run/processors/builtin_processors.cpp:210（安全区） | tests/ai/neural_network/v3/test_postprocess_veto.cpp:413 |

两条防线**独立**：结构防线保证模型不会输出作物关键点；后处理防线兜住「通道被写坏/权重学歪」的情况。作物记录字段恒空（`kp` / `kp_conf` / `kp_uncertainty` / `kp_slot` 全空、`priority=-1`、`vision_pass=false`）由 `validate_record` 强制（tests/ai/neural_network/v3/test_postprocess_veto.cpp:480）。

★ 为什么必须结构性置零而不是 vis 阈值：芦笋本 slot 的 vis 与草种本 slot **在阈值上不可分**（Python 侧 T7 实测：thr=0.5 时芦笋仍有 85.7% 通过）。用阈值挡要么放走大量芦笋，要么误杀大量草种。

## 8. 安全区几何与 allowed_offset

### 8.1 安全区与距离（src/AI/neural_network/v3/run/processors/safety_zone.cpp:78）

- `rect`：框四边各外扩 `margin_px`，算轴对齐距离；
- `ellipse`：横向半轴 = `max(框半宽, (框半宽+margin)×ellipse_axis_ratio)`，纵向半轴 = `框半高 + margin`；点到椭圆距离用「角度粗扫（360 样本）+ 三分细化（60 次）」求最近点（固定迭代次数 ⇒ 确定性）；
- ★ **框内点（含边界）距离必须为 0**（D2 修复）：两层保证 —— ①`rect_distance <= eps` 短路返回 0（src/AI/neural_network/v3/run/processors/safety_zone.cpp:85）；②椭圆横向半轴取 `max`，否则 250×250 px 框 + 100 px margin 时半轴只有 112.5 < 125，框边缘点会被判在区外 13.5 px。用例：tests/ai/neural_network/v3/test_postprocess_safety.cpp:182。

### 8.2 d 与 in_zone 各取全局最小（D1 修复；src/AI/neural_network/v3/run/processors/safety_zone.cpp:107）

| 量 | 语义 | 对应字段 |
|---|---|---|
| `d` | **所有**保护区作物框里最小的「到**原始框**的距离」= `min d_box` | `d_to_asparagus`、`nearest_asparagus_index` |
| `in_zone` | **任一**框的安全区距离为 0 = `min d_zone == 0` | `nearest_asparagus_zone_index`、`safety_geometry` |

两个量各自比较、各自记下标，**允许来自不同的框**。`(d_box - d_zone) == margin` 不成立（对角方向最近点不是平移关系），因此两条判据各算各的。用例构造见 tests/ai/neural_network/v3/test_postprocess_safety.cpp:210（两框分别使 `argmin(d_box)` 与 `argmin(d_zone)` 分歧，并端到端断言记录里的两个下标不同）。

### 8.3 u（定位不确定性，src/AI/neural_network/v3/run/processors/safety_zone.cpp:148）

`kp_conf` 按 `u_conf_anchors → u_mm_at_anchors` **分段线性**插值；越界**钳制**到端点（不外推：外推会让 `kp_conf→1` 时 u 变负）；u 恒 > 0（配置校验强制，u=0 等于宣称关键点没有定位误差）。用例：tests/ai/neural_network/v3/test_postprocess_safety.cpp:333。

### 8.4 allowed_offset 公式与负值语义（src/AI/neural_network/v3/run/processors/safety_zone.cpp:170）

```
allowed_offset = min(max_offset, d - r_spot - margin - u)
```

- **下限不截断到 min_tol**：负值有明确物理含义（所需偏移已超出可用余量，光斑会压进安全区）。若截断，「`allowed_offset < min_tol`」将永远为假，`too_close` 分支无从触发。`OffsetResult.allowed_offset_clamped = max(allowed_offset, min_tol)` 只给需要「可用数值」的下游，记录里始终是**未截断**值。
- `d` 为 `nullopt`（本帧无保护区作物框）⇒ 取上限 `max_offset` 且 `unbounded=true`；这**不等于安全**。
- `below_min_tol` 两条分支（各一条独立用例）：`veto`（缺省）⇒ 追加 `too_close`；`high_risk` ⇒ `risk_flag="high_risk_below_min_tol"` + `priority` 强制 0，不 veto（tests/ai/neural_network/v3/test_postprocess_safety.cpp:362 / tests/ai/neural_network/v3/test_postprocess_safety.cpp:388）。

## 9. 时序（第 6 步）：per-stream 状态处理器（语义 / 生命周期 / 有序 / 并发）

**本阶段（T6 第二阶段）第 6 步已从契约占位变为实现**：状态由调用方持有的 `PerStreamStateStore` 承载（include/AI/neural_network/v3/run/processors/stream_state.h:95），处理器入口 src/AI/neural_network/v3/run/processors/builtin_processors.cpp:331 只做「上下文校验 + 调用 advance + 把计数写进诊断」，**不做判定、不做分派**（C9）。语义唯一依据是 Python `src/temporal.py` + `src/postprocess.py` 第 6/7 步。

### 9.1 语义表（window / 关联两项门限 / 单帧三档 / floor 方向）

| 项 | 规则 | 依据 |
|---|---|---|
| 入候选条件 | 目标轨迹**连续**被看到 `window_frames=2` 帧才入候选；`frames_seen < window` ⇒ 追加 veto `temporal_unstable` 并写 `temporal_frames_seen` | `safety.temporal.window_frames`；temporal.py 的 `frames_seen >= window_frames` |
| 关联①类别 | 必须同类别（跨类关联等于承认类别错，属 `class_ambiguous`） | temporal.py `_find_match` 第 1 条 |
| 关联②框 IoU | `box_iou(上一帧轨迹框, 本帧记录框) >= assoc_iou_min=0.3` | `safety.temporal.assoc_iou_min` |
| 关联③关键点距离 | `dist <= max(assoc_tol_px_min=3.0, assoc_tol_ratio=0.05 × **本帧记录**检测框短边)`；短边 = `min(框宽, 框高)` | `safety.temporal.assoc_tol_*`；`temporal_assoc_tolerance_px`（src/AI/neural_network/v3/run/processors/stream_state.cpp:107） |
| 两条门限关系 | **必须同时满足**（②且③）才算同一轨迹；任一条不满足 ⇒ 不关联 ⇒ 新轨迹 `frames_seen=1` | §5 阈值表两条独立行；用例 `tempo_association_requires_iou_and_distance` |
| 配对顺序 | 候选配对按 (距离升序, `raw_index` 升序, `track_id` 升序) 全序排序后**全局贪心**取用 | src/AI/neural_network/v3/run/processors/stream_state.cpp:366 |
| 单帧/短序列判定 | `序列总帧数 < window_frames` 即单帧模式；序列总帧数由调用方 `create(stream, n)` 声明，**未声明 ⇒ 1 帧**（对齐 Python `run_postprocess(tracker=None)` 的 `begin_sequence(1)`） | src/AI/neural_network/v3/run/processors/stream_state.cpp:276 |
| 单帧档 `exempt`（缺省） | `temporal_frames_seen=1`、`temporal_exemptions=["temporal_single_frame_exempt"]`、**不**产生 `temporal_unstable`、`priority = max(priority, single_frame_priority_floor=2)` | src/AI/neural_network/v3/run/processors/stream_state.cpp:424；temporal.py 单帧豁免分支 |
| 单帧档 `veto` | 全部按 `temporal_unstable` 处理（`frames_seen=1`、无豁免标记） | temporal.py `SINGLE_FRAME_VETO` |
| 单帧档 `error` | 确定性失败 `V3P1012`，**不产出任何候选**（状态不推进） | temporal.py `begin_sequence` 抛 `TemporalConfigError` |
| floor 方向 | `priority` **越小越危险** ⇒ floor 是「不得更危险」的下限；`max(p, 2)` 使单帧结论永远进不了 0/1 两档，**但**对 `priority > -1` 的每一档都生效（含 high_risk 的 0 档）；作物 `-1` / veto `-2` 不受影响 | 控制接口文档 §3.4；`postprocess._grade_priority` 的 `if priority > -1: priority = max(priority, floor)` |

只有**草种候选记录**（`is_target=true`，结构上有 keypoint 通道）进入时序；保护区作物证据记录恒不参与（`temporal_frames_seen` 保持 0、豁免恒空），并由 `validate_record` 强制（违反 ⇒ `V3P1006`）。

### 9.2 状态生命周期（create / reset / advance / 淘汰）

状态**不进算子缓存、不做全局单例、不做线程局部**：`PerStreamStateStore` 由调用方（Session / 用例）持有，经 `ProcessorContext::store` 显式传入（include/AI/neural_network/v3/run/processors/processor.h:167）。

| 操作 | 语义 | 位置 |
|---|---|---|
| `create(stream_id, sequence_length=-1)` | 声明/重开一个序列（等价 reset + 设定序列长度；`-1` = 未声明）；已存在的 stream 重开会把 `resets` 置 1 | src/AI/neural_network/v3/run/processors/stream_state.cpp:157 |
| `reset(stream_id)` | **无残留**清空该 stream：轨迹、`next_track_id`、`last_frame_index`、**全部计数**（含 `enter_conflicts`）；之后可从 `frames_seen=1` 起算；`sequence_length` 声明保留（要改声明用 `create`） | src/AI/neural_network/v3/run/processors/stream_state.cpp:188 |
| `destroy(stream_id)` | 删除该 stream（幂等） | src/AI/neural_network/v3/run/processors/stream_state.cpp:207 |
| `clear_all()` | 删除全部 stream（换场景 / 结案） | src/AI/neural_network/v3/run/processors/stream_state.cpp:221 |
| `advance(stream_id, ctx)` / `advance(ctx)` | 推进一帧：读 `ctx.frame->frame_index` 与 `ctx.records`，回写 `temporal_frames_seen` / `temporal_exemptions` / `temporal_unstable` | src/AI/neural_network/v3/run/processors/stream_state.cpp:243 |
| `try_lease(stream_id)` | 取该 stream 的**独占凭证** `StreamLease`（RAII）：持有期间同 stream 的 advance 一律 `V3P1010` | include/AI/neural_network/v3/run/processors/stream_state.h:73 |

轨迹淘汰规则（确定性、内存有界）：**严格连续语义** —— 每帧末淘汰「本帧没被匹配到」的轨迹并计入 `tracks_evicted`；因此**活跃轨迹数 ≤ 本帧观测数**，不随帧数增长（用例 `tempo_tracks_memory_bounded` 用 50 帧×5 框断言 `tracks_created=250 / tracks_evicted=245 / tracks_active=5`）。淘汰实现见 src/AI/neural_network/v3/run/processors/stream_state.cpp:399。

### 9.3 多帧在途 ordered 推进 + 乱序 / 丢帧

每 stream 记录 `last_frame_index`，只有 `frame_index` **严格递增**的帧才推进轨迹：

| 情形 | 判定 | 后果 | 计数 |
|---|---|---|---|
| 有序帧 | `frame_index > last_frame_index` 且 `== last + 1` | 正常推进 | `frames_advanced += 1` |
| **乱序帧** | `frame_index <= last_frame_index` | **确定性拒绝推进**（`V3P1011`），状态**完全不变**；调用方拿到失败码与 `ctx.temporal.note` | `out_of_order_frames += 1`（src/AI/neural_network/v3/run/processors/stream_state.cpp:305） |
| **丢帧** | `frame_index > last_frame_index + 1` | 轨迹**连续性中断**：既有轨迹全部清空（计入 `tracks_cleared_on_discontinuity` 与 `tracks_evicted`），本帧观测一律从 `frames_seen=1` 起算 | `dropped_frames += (跳号-1)`、`drop_events += 1`（src/AI/neural_network/v3/run/processors/stream_state.cpp:311） |

口径说明：乱序选择「返回码」而不是「静默记账」——多帧在途必须按 `frame_index` 递增提交（方案 §4「ordered 语义为默认」）；丢帧不报错（相机掉帧是常规事件），但连续性判定必须中断，否则「隔了 2 帧还在数」会把不稳定的目标误判成稳定。

### 9.4 并发契约

| 处理器类别 | 并发行为 | 证据 |
|---|---|---|
| 无状态（第 1–5、7 步） | **可并行**：不同 stream / 不同帧可同时调用，结果与串行逐字节一致；无状态链不需要 store | 用例 `tempo_stateless_parallel_matches_serial`（2 线程 × 4 帧，JSON 逐字节相等） |
| 有状态（第 6 步） | **同一 stream 不可并发进入**：per-stream 互斥 + `try_lock`，冲突 ⇒ 确定性 `V3P1010` busy（**不阻塞、无死锁**、不粘滞）；不同 stream 可并行 | src/AI/neural_network/v3/run/processors/stream_state.cpp:261；用例 `tempo_same_stream_concurrency_detected`（主线程持 `StreamLease` + 工作线程进入 ⇒ busy，`enter_conflicts` 计数 +1 级） |

计数器 `enter_conflicts` 是该契约的可证观测字段：advance / try_lease 的每次进入冲突 +1；release 后同 stream 立即可再次进入（无粘滞 busy）。

### 9.5 计数与字段名（T11 的消费口径：demo 适配层读取）

`TemporalCounters`（include/AI/neural_network/v3/run/processors/processor.h:56）字段名固定：

| 字段 | 语义 |
|---|---|
| `frames_advanced` | 成功（有序）推进的帧数 |
| `observations` | 送入时序的观测数（草种候选记录数之和） |
| `tracks_created` / `tracks_matched` | 新建轨迹数 / 关联命中次数 |
| `tracks_evicted` / `tracks_cleared_on_discontinuity` | 帧末淘汰轨迹数 / 丢帧中断清空轨迹数 |
| `tracks_active` / `max_tracks_active` | 当前活跃轨迹数 / 历史峰值（内存断言） |
| `temporal_unstable` / `exempted_single_frame` | 被 veto `temporal_unstable` 的观测数 / 单帧豁免观测数 |
| `out_of_order_frames` | 被拒绝的乱序帧数 |
| `dropped_frames` / `drop_events` | 累计跳过帧数 `Σ(跳号-1)` / 跳号事件次数 |
| `enter_conflicts` | 同 stream 并发进入被检测到的次数 |
| `resets` | 该 stream 被 reset / 重新 create 的次数 |
| `streams_created` / `streams_destroyed` | 仅 `total_counters()` 有意义（store 生命周期计数） |

读取入口：`stream_counters(stream)` / `total_counters()` / `snapshot(stream)`（include/AI/neural_network/v3/run/processors/processor.h:89 的 `TemporalStreamSnapshot` 含 `sequence_length` / `last_frame_index` / `single_frame_mode` / `next_track_id` / 逐轨迹 `tracks[]`）。同一批计数也逐帧写进 `diagnostics`：`step6_temporal_consistency.{frames_advanced,observations,tracks_created,tracks_matched,tracks_evicted,tracks_active,max_tracks_active,out_of_order_frames,dropped_frames,drop_events,enter_conflicts,n_observations,n_temporal_unstable,n_exempted_single_frame,n_tracks_active,n_tracks_created,n_tracks_evicted,stream_id,frame_index,single_frame_mode,window_frames}`（写点 src/AI/neural_network/v3/run/processors/builtin_processors.cpp:331）。

### 9.6 新增错误码（V3P，确定性）

| 码 | 触发 | 位置 |
|---|---|---|
| `V3P1008` | 有状态处理器缺少必需上下文（`store == nullptr` / `config == nullptr` / `frame == nullptr`） | src/AI/neural_network/v3/run/processors/pipeline.cpp:73（run 门）、src/AI/neural_network/v3/run/processors/builtin_processors.cpp:331（处理器入口） |
| `V3P1009` | stream 键非法（空 id / `sequence_length < -1` / 对未创建的 stream 求快照） | src/AI/neural_network/v3/run/processors/stream_state.cpp:243 |
| `V3P1010` | 同 stream 并发进入被检测到（busy，`try_lock` 非阻塞拒绝） | src/AI/neural_network/v3/run/processors/stream_state.cpp:261 |
| `V3P1011` | 乱序帧（`frame_index <= last_frame_index`）确定性拒绝推进 | src/AI/neural_network/v3/run/processors/stream_state.cpp:305 |
| `V3P1012` | `single_frame_policy=error` 且序列无法满足 `window_frames` | src/AI/neural_network/v3/run/processors/stream_state.cpp:284 |

### 9.7 与第一阶段口径的差异（★ 明确纠正）

**第一阶段「participated=false / temporal_frames_seen 恒 0 / 不施加 floor」的口径已被本阶段纠正为 Python 的 exempt 语义**（对齐 `src/temporal.py` 单帧豁免分支 + `src/postprocess.py` 第 7 步 `max(priority, single_frame_priority_floor)`）：

- 单帧调用（`run_postprocess` 未声明序列长度）现在**参与时序**：`pipeline.temporal_participated == "true"`、`step6_temporal_consistency.participated == "true"`、`single_frame_mode == "true"`；
- 草种候选记录：`temporal_frames_seen == 1`、`temporal_exemptions == ["temporal_single_frame_exempt"]`、**仍然不产生** `temporal_unstable`（豁免 ≠ veto）、`priority = max(p, 2)`；
- 作物证据记录：仍然恒不参与（`temporal_frames_seen == 0`、豁免为空）。

第一阶段用例期望变更清单（逐条，依据 Python 函数/字段）：

| 文件:行 | 原期望 | 新期望 | 依据（Python） |
|---|---|---|---|
| tests/ai/neural_network/v3/test_postprocess_veto.cpp:269 | 全链路 `temporal_frames_seen == 0`、`temporal_exemptions` 空、`participated == "false"` | `temporal_frames_seen == 1`、豁免含 `temporal_single_frame_exempt`、`participated == "true"`（草种记录） | `temporal.py` 单帧豁免分支（`frames_seen` + `TEMPORAL_EXEMPTION_SINGLE_FRAME`）；`postprocess.py` 第 6 步回写 |
| tests/ai/neural_network/v3/test_postprocess_veto.cpp:547 | `step6_temporal_consistency.participated == "false"` | `== "true"` | 同上（第 6 步现在真的跑） |
| tests/ai/neural_network/v3/test_postprocess_safety.cpp:388 | high_risk 分支 `priority == 0` | `priority == 2`（floor 把 0 档抬到 2） | `postprocess.py::_grade_priority` 的 `if priority > -1: priority = max(priority, single_frame_priority_floor)` |

断言总数只增不减（三个第一阶段用例文件均未删除任何用例，仅上表 3 处期望值更新，并各增补了断言）。

### 9.8 时序计数的读取入口（T11 落地口径：demo 适配层并列消费，未内置进 `Session::stats()`）

`PerStreamStateStore` 提供三个只读入口，调用方**自己持有 store**（store 本来就必须由调用方传给 `run_postprocess`），因此时序计数天然由调用方消费：

1. `total_counters()` ⇒ 全局时序健康度（`frames_advanced` / `temporal_unstable` / `exempted_single_frame` / `out_of_order_frames` / `dropped_frames` / `drop_events` / `enter_conflicts` / `streams_created` / `streams_destroyed`）；
2. `stream_ids()` + `stream_counters(id)` ⇒ 每 stream 明细；
3. `snapshot(id)` ⇒ 每 stream 的 `sequence_length` / `last_frame_index` / `single_frame_mode` / 轨迹列表（调试取证）。

与方案 §1 C16 的关系：`in_flight` 帧数属执行器（T4）统计，本章的时序计数只覆盖第 6 步；二者并列输出、不互相推导。

**T11/T12 实际落地（精确表述；D1-v3 更新）**：`SessionStats`（include/AI/neural_network/v3/run/executor.h:128）**没有时序字段**，T11 也未改 `Session` 去接 store。**D1-v3（用户 2026-11-21 裁定）把时序计数与多任务七步后处理一起迁到 tests**：`test_v3_acceptance` 在 `print_temporal_stats`（tests/ai/neural_network/v3/test_v3_acceptance.cpp:669）里从本地 `PerStreamStateStore::total_counters()` 只读消费，并在多任务用例退出时打印；demo 只在「plan 推导出多任务」时持有 store（examples/yolov8_demo/run_yolov8.cpp:2462 `v3_run_multitask_derived`），不再打印时序全表。⇒「时序计数与执行器 stats 并列输出」仍是**在调用方适配层实现的**，不是库层内置。若后续要求库层内置，需给 `Session` 增加 store 接入（改 executor 公共头，属新任务）。

## 10. 确定性、错误码与责任边界

### 10.1 确定性

- 全部 double 运算 + 固定循环序 + 固定 tie-break（NMS 同分取 anchor 下标升序）⇒ 同输入同输出；
- JSON 序列化用 `nlohmann::json` 对象（按键有序）⇒ 同输入同字节，可直接落盘取证；用例断言两次运行的 JSON 字节相等（tests/ai/neural_network/v3/test_postprocess_decode.cpp:398、tests/ai/neural_network/v3/test_postprocess_veto.cpp:547）；
- 椭圆几何用固定扫描/细化次数（不用迭代到误差阈值）⇒ 位级可复现（tests/ai/neural_network/v3/test_postprocess_safety.cpp:414）；
- 注册表快照只覆盖声明式字段，函数入口仅记存在性 0/1（C12 无指针）。

### 10.2 错误码（确定性前缀 V3P）

| 码 | 触发 | 位置 |
|---|---|---|
| `V3P1001` | 原始预测形状/通道与 head 绑定不一致（nc / kpt_channels / anchors / ratio / image_hw / values 尺寸 / 非有限值）；gather 与声明通道不符（同一个校验语义的两段：形状/通道入口见本行末列锚点；gather 分支的报错在 src/AI/neural_network/v3/run/processors/builtin_processors.cpp:114 的第 114–117 行） | src/AI/neural_network/v3/run/processors/decode.cpp:125 |
| `V3P1002` | 处理器链解析失败（空声明 / 未登记 key / stage 不在 1..7 / 缺函数入口 / 重复 key）；运行期发现链未按 stage 升序 | src/AI/neural_network/v3/run/processors/processor.cpp:41 |
| `V3P1003` | head 绑定非法（类别名/作物标志数量不符；作物类声明了 kpt 通道；通道数不是 3 的整数倍） | src/AI/neural_network/v3/run/processors/decode.cpp:33 |
| `V3P1004` | 配置自检失败（枚举越界 / 区间关系 / 锚点非严格升序 / u 非正 / tiers 非升序 / min>max） | src/AI/neural_network/v3/run/processors/postprocess_config.cpp:68 |
| `V3P1006` | 记录不变量被破坏（作物记录带关键点 / vision_pass 与 veto 冲突 / 非有限浮点） | src/AI/neural_network/v3/run/processors/postprocess_types.cpp:157 |
| `V3P1007` | 配置 JSON 载入失败（非对象 / 缺段 / 缺键 / 类型不符 / 非法枚举） | src/AI/neural_network/v3/run/processors/postprocess_config.cpp:215 |
| `V3P1008` | 有状态处理器缺少必需上下文（store / config / frame 为空） | src/AI/neural_network/v3/run/processors/pipeline.cpp:73 |
| `V3P1009` | stream 键非法（空 id / `sequence_length < -1` / 对未创建的 stream 求快照） | src/AI/neural_network/v3/run/processors/stream_state.cpp:243 |
| `V3P1010` | 同 stream 并发进入被检测到（busy，确定性拒绝） | src/AI/neural_network/v3/run/processors/stream_state.cpp:261 |
| `V3P1011` | 乱序帧（`frame_index <= last_frame_index`）确定性拒绝推进 | src/AI/neural_network/v3/run/processors/stream_state.cpp:305 |
| `V3P1012` | `single_frame_policy=error` 且序列无法满足 `window_frames` | src/AI/neural_network/v3/run/processors/stream_state.cpp:284 |

### 10.3 责任边界（重申）

- `fire_allowed` / `control_safety_check` / `hardware_interlock` 在 C++ 结构里**没有成员**，序列化恒 `null`；`fire_allowed_owner="control_side"`；
- `priority` 是参考档位、`kp_conf`/`kp_uncertainty` 是误差提示 —— 三者都不是放行依据；
- 所有 ★ 责任方参数（margin / r_spot / min_tol / max_offset / mm_per_px / tiers）识别侧**不得单方面调松**。

## 11. 测试索引与实测

| 目标 | 文件 | 用例数 | 覆盖 |
|---|---|---|---|
| `test_postprocess_decode` | tests/ai/neural_network/v3/test_postprocess_decode.cpp | 10 | NMS 四维正反（tests/ai/neural_network/v3/test_postprocess_decode.cpp:31、tests/ai/neural_network/v3/test_postprocess_decode.cpp:57、tests/ai/neural_network/v3/test_postprocess_decode.cpp:81、tests/ai/neural_network/v3/test_postprocess_decode.cpp:108）、类别 gather（tests/ai/neural_network/v3/test_postprocess_decode.cpp:138）、作物无 kp（tests/ai/neural_network/v3/test_postprocess_decode.cpp:177）、框滤三布尔与容差（tests/ai/neural_network/v3/test_postprocess_decode.cpp:210）、`low_kp_conf` 只作用草种本 slot（tests/ai/neural_network/v3/test_postprocess_decode.cpp:282）、★T5 残留③ 多实例同帧实例级断言（tests/ai/neural_network/v3/test_postprocess_decode.cpp:315）、解码可复现（tests/ai/neural_network/v3/test_postprocess_decode.cpp:398） |
| `test_postprocess_safety` | tests/ai/neural_network/v3/test_postprocess_safety.cpp | 10 | 缺省配置 == 阈值表 §1（tests/ai/neural_network/v3/test_postprocess_safety.cpp:30）、配置 JSON 往返与拒绝非法值（tests/ai/neural_network/v3/test_postprocess_safety.cpp:90）、框内=0（tests/ai/neural_network/v3/test_postprocess_safety.cpp:159）、椭圆 max 修复点（tests/ai/neural_network/v3/test_postprocess_safety.cpp:182）、D1 全局最小分歧（tests/ai/neural_network/v3/test_postprocess_safety.cpp:210）、`allowed_offset` 公式与负值不截断（tests/ai/neural_network/v3/test_postprocess_safety.cpp:283）、u 分段线性（tests/ai/neural_network/v3/test_postprocess_safety.cpp:333）、`min_tol` veto/high_risk 两分支（tests/ai/neural_network/v3/test_postprocess_safety.cpp:362、tests/ai/neural_network/v3/test_postprocess_safety.cpp:388）、可复现（tests/ai/neural_network/v3/test_postprocess_safety.cpp:414） |
| `test_postprocess_veto` | tests/ai/neural_network/v3/test_postprocess_veto.cpp | 13 | 六类 veto 正反（tests/ai/neural_network/v3/test_postprocess_veto.cpp:63、tests/ai/neural_network/v3/test_postprocess_veto.cpp:118、tests/ai/neural_network/v3/test_postprocess_veto.cpp:149、tests/ai/neural_network/v3/test_postprocess_veto.cpp:177、tests/ai/neural_network/v3/test_postprocess_veto.cpp:220、tests/ai/neural_network/v3/test_postprocess_veto.cpp:269）、`overlap_crop` 携带作物类别与多作物（tests/ai/neural_network/v3/test_postprocess_veto.cpp:337）、一级作物双防线（tests/ai/neural_network/v3/test_postprocess_veto.cpp:413）、作物记录恒空（tests/ai/neural_network/v3/test_postprocess_veto.cpp:480）、`fire_allowed` 不赋值（tests/ai/neural_network/v3/test_postprocess_veto.cpp:525）、nc=4 真实 schema 全链路（tests/ai/neural_network/v3/test_postprocess_veto.cpp:547）、零代码新增处理器（tests/ai/neural_network/v3/test_postprocess_veto.cpp:629）、链解析与注册表契约（tests/ai/neural_network/v3/test_postprocess_veto.cpp:702） |
| `test_postprocess_temporal` | tests/ai/neural_network/v3/test_postprocess_temporal.cpp | 14 | window=2 稳定 vs 闪光（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:65）、单帧 exempt 对齐 Python（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:129）、单帧 veto/error 两档（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:193）、两 stream 隔离（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:247）、reset 无残留/destroy/clear_all（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:308）、在途 3 帧 ordered vs 串行（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:393）、乱序拒绝（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:452）、丢帧中断连续性（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:497）、关联两条门限（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:535）、stateful 缺 store 正反（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:602）、无状态并行一致（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:686）、同 stream 并发 busy（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:727）、轨迹有界（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:811）、计数合同（tests/ai/neural_network/v3/test_postprocess_temporal.cpp:861） |

2026-11-15 T6 第二阶段实测（日志在 `t6_v3_logs/p2_*.out`；时间：库/用例构建 20:00，运行取证 20:02）：

| 项 | 结果 |
|---|---|
| 构建目标 | `mylib_ai_neural_network_v3_processors`（src/AI/neural_network/CMakeLists.txt:247）+ 四个用例目标（tests/ai/neural_network/CMakeLists.txt:2574 / :2593 / :2612 / :2636） |
| 构建 | 库 + 四个用例目标**全部链接成功**（`test_postprocess_{decode,safety,veto,temporal}.exe`） |
| 用例 | decode **10/10**、safety **10/10**、veto **13/13**、temporal **14/14**；四个 exe 各跑 **2 次**，stdout **SHA256 逐字节一致**、退出码 0（`p2_*_run1.out` / `p2_*_run2.out`） |
| ctest | `ctest -R test_postprocess` ⇒ **4/4 passed**（`t6_v3_logs/p2_ctest.out`） |
| 时序正例 | window=2：frame0 `frames_seen=1` ⇒ veto `temporal_unstable`（`priority=-2`）；frame1 关联成功 `frames_seen=2` ⇒ 入候选 `vision_pass=true`；frame2 kp 跳 28 px ⇒ 新轨迹 ⇒ 再次 veto（`tracks_created=2`、`temporal_unstable=2`、`exempted_single_frame=0`） |
| 单帧豁免 | `frames_seen=1` + `temporal_exemptions=[temporal_single_frame_exempt]` + 不 veto；`d=12.5 mm`、`allowed_offset=1.4 mm` ⇒ 原 1 档被 floor 抬到 **2 档**（清掉豁免标记复算仍为 1，方向可证）；作物记录 `frames_seen=0`、priority=-1 |
| 单帧三档 | `veto` 档 ⇒ 全部 `temporal_unstable`；`error` 档 ⇒ `V3P1012` 且 `frames_advanced=0`（状态不推进）；序列 ≥ window 时 error 不触发 |
| 生命周期 | `reset(A)` 后轨迹 0 / `next_track_id=0` / `last_frame_index=-1` / 全部计数 0（仅 `resets=1`）；reset 后 A 从 `frames_seen=1` 起算、B 不受影响；`destroy` 幂等、`clear_all` 归零 |
| 并发 | 无状态链 2 线程 × 4 帧与串行 JSON 逐字节一致；同 stream 冲突 ⇒ `V3P1010` + `enter_conflicts=2`（lease 冲突 1 + advance 冲突 1），持有凭证期间连计数读取也 busy，释放后可进入；不同 stream 并发互不冲突 |
| 内存界 | 50 帧 × 5 框：`tracks_created=250`、`tracks_evicted=245`、`tracks_active=5`、`max_tracks_active=5` |
| 既有 v3 回归 | test_ir_registry **4/4**、test_plan_repro **4/4**、test_multitask_head_spec **4/4**（`t6_v3_logs/p2_test_ir_registry.out` 等） |
| 零代码对照（回归） | `pipeline.trace = v3.pp.nms,v3.pp.class_gather,test.pp.probe,v3.pp.box_gate,v3.pp.safety_zone,v3.pp.allowed_offset,v3.pp.temporal,v3.pp.risk_grading` |
| 多实例隔离（回归） | 4 个草实例跨 3 个草种、记录数 5（4 草 + 1 作物证据），断言全绿 |
| 全链路（回归） | nc=4：records=4、targets=3、vision_pass=3；两次运行 JSON 字节相等 |
| 锚点回核 | `SCALE=162 OK=162 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`（`t6_v3_logs/p2_anchors_final.out`；命中来源 `window=153 block=4 defsym=0 no-token=5`） |

> 构建期间的一段环境阻塞（如实记录）：2026-11-15 19:44–19:59，四个 target 曾在**链接**阶段失败（`mylib_rhi_vulkan.lib(vk_backend_register.obj)` 引用 `rhi::vulkan::detail::create_vk_context_instance` 但该定义当时尚不存在——`src/rhi_vulkan/` 是并行会话未跟踪的在写目录；**未改动的 test_postprocess_decode 同样失败**可复现对照）。并行会话 20:00 补齐该定义后，本轮按**同一条**定向构建命令重跑即全绿；本轮未改 rhi/**、未改构建缓存/目录、未加任何桩。故障期全程日志与当时的错误原文见 `t6_v3_logs/p2_build_status.md`。

未覆盖/留给后续：

- 真实田间数据与标定：本阶段只验链路，**不宣称任何精度或安全结论**（占位 `mm_per_px=0.1`）；
- 与推理后端（T4 执行器 / T11 demo）的张量对接：`RawPrediction` 目前由调用方按「4+nc+kpt_channels 行 × anchors 列」组装，det 多任务（det 与 kpt 分张量）的合并口径待 T11 集成时给出；
- 规则集版本：`v3.pp.temporal` 的 description 变化会改 `rule_set_version`（处理器描述是声明式字段、进注册表快照）——T1–T5 手册里的 plan_hash 证据对应 T6 之前的规则集快照，重编译会得到新 hash（方案 §7 台账已登记）。

### 11.1 锚点回核（强化版脚本，T12 收口可直接复用）

- 脚本：`t6_v3_logs/check_anchors.ps1`（按质量轮 D-2 强化：覆盖 `.h/.cpp/.md/.txt/.ps1/.json/.yaml` 等全部 `path.ext:NNN` 形态、同一行的裸行号续写、表格行与裸行号；每个锚点做「文件存在 + 行号在范围 + 被引行非空 + 主 token 命中」四项检查，语义不符逐条打印明细）。
- 复跑命令：`pwsh -File t6_v3_logs/check_anchors.ps1`（仓库根目录执行；可选 `-Md` / `-Root`）。
- 复跑结果（2026-11-15 T6 第二阶段）：`SCALE=162 OK=162 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`；命中来源 `window=153 block=4 defsym=0 no-token=5`（日志 `t6_v3_logs/p2_anchors_final.out`）。
- SCALE 114 → 162 的来源：+48 = 本阶段新增 §9 全章（语义表 / 生命周期 / 有序 / 并发 / 计数 / 错误码 / 口径差异 / T11 预留）+ §1 组件表 3 行 + §4.3 与 §6 的时序注记 + §10.2 新增 5 个错误码行 + §11 temporal 用例行与证据节命令清单；第一阶段既有锚点中 **8 处行号重映射**（veto 用例因增补断言整体后移：:262→:269、:317→:337、:393→:413、:460→:480、:505→:525、:527→:547、:609→:629、:680→:702）与 **3 处位置修正**（postprocess_types.cpp 序列化 280→324、pipeline.cpp 执行循环 72→142、builtin_processors.cpp 注册入口 409→477，后两者由本阶段插入的代码行数变化导致）。无锚点丢失、无靠放宽窗口清零。
- 判定口径：单符号表格行标识符 window=±1、错误码 ±5；多符号行/散文任一 token 命中即可（标识符 ±3、错误码 ±8）；定义块回证（函数/用例/结构体块内找 token）、CMake `NAME` 定义符号回证（裸行号续写的用例目标行）、无 token 上下文只允许指向代码行；MISMATCH 明细格式 = 文件:行 + 期望 token + 实际行内容。
- 已知边界：5 个纯中文标题式锚点（如「七个入口」「安全区与距离」）的上下文没有拉丁主标识符，只能退化为「必须指向代码行」；脚本在明细里用 `[no-token]` 标出，T12 全量收口时人工复核这 5 条即可。

## 12. det-only（单任务检测）口径：office / COCO 80 类

本节是**七步安全链路的适用边界声明**，不是新增处理器：`yolov8n-office` 是 80 类 COCO 检测模型（无关键点、无作物/草种语义），七步链路在这里**不适用**，demo 只做第 1 步 NMS + 解码。

### 12.1 口径（demo 交付形态）

| 步骤 | 处理器 | office det-only 处置 |
|---|---|---|
| 1 | `v3.pp.nms` | **适用**：按类 NMS + DFL 解码，调用 `decode_detections`（include/AI/neural_network/v3/run/processors/decode.h:235）与 `make_head_binding`（include/AI/neural_network/v3/run/processors/decode.h:69） |
| 2 | `v3.pp.class_gather` | **not_applicable**：COCO 类别没有「本类那一个关键点 slot」，不构造草种绑定 |
| 3 | `v3.pp.box_gate` | **not_applicable**：没有关键点可框滤 |
| 4 | `v3.pp.safety_zone` | **not_applicable**：没有保护区作物（asparagus）类别 |
| 5 | `v3.pp.allowed_offset` | **not_applicable**：`d` 无来源；毫米量对 COCO 框无安全含义 |
| 6 | `v3.pp.temporal` | **not_applicable**：单任务检测不进入草种轨迹时序 |
| 7 | `v3.pp.risk_grading` | **not_applicable**：`priority` 无 7 步定档语义 |

落地要求（demo 已实现，运行时可核对）：

- 候选记录/JSON 显式写 `veto_reason="not_applicable_det_only"`、`priority=null`（打印为 `not_applicable`），并列出被跳过的步骤名 —— **不允许**把 `priority` 填成 0..4 的安全档位，也不允许把 COCO `class_id` 映射进草种 slot；
- det-only **不调用** `run_postprocess`（include/AI/neural_network/v3/run/processors/pipeline.h:71）——它是七步链路唯一入口，调用即等于宣称安全链路适用；
- 输出的结构化记录若使用 `Record`（include/AI/neural_network/v3/run/processors/postprocess_types.h:97）承载字段，`kp/kp_conf/kp_slot/d_to_asparagus/allowed_offset` 必须保持空缺（作物语义不适用），且不得伪造时序字段。

### 12.2 实现与取证

- demo 实现：examples/yolov8_demo/run_yolov8.cpp:2309（`v3_decode_det_only`，decode-only 解码 + 候选打印（随日志门默认关，见 demo.md §7.4）；**D1-v3 起 demo 不落盘**）；结构化落盘（含 `det_only=true` / `not_applicable_steps` / NMS 参数）在 tests 目标 tests/ai/neural_network/v3/test_v3_acceptance.cpp:479（`decode_det_only` 的 `--out` 分支）；入口总控 examples/yolov8_demo/run_yolov8.cpp:3144（`run_v3_demo`）；
- 完整用法与字段口径见 [demo.md](./demo.md) §5（det-only 口径）与 §8（结构化候选字段）；
- 判定责任不变：det-only 输出**只是本次运行实况**，不构成 `vision_pass`、不产生任何安全/精度结论；`fire_allowed` 的归属仍是控制侧（§10.3）。

### 12.3 为什么不能「复用」七步管线跑 COCO

若把 COCO 类别塞进 `class_species` / 草种 slot 跑七步：

1. `make_head_binding` 会把类别当作「有/无关键点」的草种，gather 会读取**不属于该类别**的通道（结构性串通道，等价于 §2 gather 先于框滤要防的错位）；
2. `safety_zone`/`allowed_offset` 会拿占位标定（`mm_per_px=0.1`，未标定）算出看似精确的毫米量与 `priority`，把「无安全语义」的检测结果伪装成风险档位；
3. 时序会把 COCO 框当作物/草种轨迹关联，污染计数与「安全链路健康度」判据。

故本节把 det-only 固化为 **decode-only + not_applicable** 两条显式出口，宁可不输出安全字段，也不输出看似安全的值。

## 13. pose 裁剪链（4 步）与字段口径（T6 裁定 / T7 实测）

> 适用范围：**魔改 pose**（库内 det+kpt 资产，4 分类 / 9 关键点通道）的真实帧；链声明常量 `pose_processor_chain_spec()`。office det-only 见 §12；**原生 pose A 案不进任何链**（7 项全 not_applicable，见 [acceptance.md](./acceptance.md) §10）。库侧 `ProcessorDesc`、七个处理器实现与 `builtin_processor_chain_spec()` **全部保留**——裁剪只发生在 pose 的调用点参数上。

### 13.1 链构成（4 步）与被排除的三步

| 步 | 处理器 key | pose 链 | 口径 |
|---|---|---|---|
| 1 | `v3.pp.nms` | ✅ 进 | NMS + 解码（conf 0.25 / iou 0.7 / max_det 100） |
| 2 | `v3.pp.class_gather` | ✅ 进 | 类别条件 gather + 类别门 + 作物结构性零关键点 |
| 3 | `v3.pp.box_gate` | ✅ 进 | 框滤关键点（kp_in_box / kp_in_other_box / kp_in_protected_box + low_kp_conf） |
| 4 | `v3.pp.safety_zone` | ❌ **排除** | 需要**保护区作物几何 + 相机标定**（mm/px）；AI 模块与输入图均无深度/标定信息 |
| 5 | `v3.pp.allowed_offset` | ❌ **排除** | 需要毫米标定（`r_spot` / `margin` / `u`）与第 4 步的距离 `d`；同一原因（无深度/标定） |
| 6 | `v3.pp.temporal` | ✅ 进 | 时序一致性（per-stream 状态、单帧三档、`temporal_unstable`） |
| 7 | `v3.pp.risk_grading` | ❌ **排除** | 它汇总第 4/5 步的 `d` / `allowed_offset` 与第 6 步豁免标记；前两步不在链上 ⇒ 无输入 |

**排除理由（唯一口径）**：安全区几何与 `allowed_offset` 是**毫米级安全量**，其输入是深度/标定信息——**AI 模块与输入图都没有**（输入只有 RGB letterbox 图 + 网络输出，无深度通道、无标定参数；C++ 侧毫米量来自占位 `mm_per_px=0.1`，不能当安全结论）。跑这三步只会得到「看似精确的垃圾」（§12.3 同一论证），故不进链，**而不是**「实现没写」——库侧实现与登记全部保留（include/AI/neural_network/v3/run/raw_merge.h:362）。

| 项 | 口径 | 位置 |
|---|---|---|
| 链声明（4 步） | `pose_processor_chain_spec()` = `v3.pp.nms,v3.pp.class_gather,v3.pp.box_gate,v3.pp.temporal` | include/AI/neural_network/v3/run/raw_merge.h:366 |
| 被排除清单（断言用） | `pose_chain_excluded_processors()` = `{v3.pp.safety_zone, v3.pp.allowed_offset, v3.pp.risk_grading}` | include/AI/neural_network/v3/run/raw_merge.h:371 |
| 全链声明不动 | `builtin_processor_chain_spec()` 仍是七步（office/合成 multitask/既有用例继续用全链）⇒ `rule_set_version` 与 5 个 plan_hash 不变 | include/AI/neural_network/v3/run/processors/builtin_processors.h:40 |
| trace 断言 | 用例断言 `pipeline.trace` **精确等于** 4 步串、三排除步不在 trace、且无 `step4_` / `step5_` / `step7_` 诊断键 | tests/ai/neural_network/v3/test_pose_e2e.cpp:593 |

### 13.2 字段口径（pose 链专属，★ 与七步链不同）

| 字段 | pose 链口径 | 位置 |
|---|---|---|
| `targets == vision_pass`（**新口径**） | 帧级 `n_targets` 与 `n_vision_pass` 是**同一集合**（都按「有关键点且通过剩余 veto」计），用例直接断言相等；不再依赖 `priority` | include/AI/neural_network/v3/run/raw_merge.h:431 / tests/ai/neural_network/v3/test_pose_e2e.cpp:602 |
| `vision_pass` 定义 | `= kp.has_value() && veto_reasons.empty()`（`is_target` 在本链就等于「该类别有关键点通道」这一结构事实，与被排除第 7 步的 `is_target && 无 veto` 等价） | include/AI/neural_network/v3/run/raw_merge.h:395 |
| `priority` | **恒不写**：`finalize_pose_records` 不调 `grade_priority`，字段保持 `Record` 缺省值 **0**——这是「未定档」，**不是** §4.3 的 0 档（定档 0 的语义是 high_risk，本链没有）。用例断言 `priority == 0` | include/AI/neural_network/v3/run/raw_merge.h:384 / tests/ai/neural_network/v3/test_pose_e2e.cpp:606 |
| `d_to_asparagus` / `allowed_offset` | **恒 `nullopt`**：第 4/5 步不在链上，字段从不写 | include/AI/neural_network/v3/run/raw_merge.h:385 / tests/ai/neural_network/v3/test_pose_e2e.cpp:607 |
| 作物记录 | `kp` / `kp_conf` / `kp_uncertainty` / `kp_slot` / `kp_in_*` **全空** + `vision_pass=false` + 无时序状态（结构强制，违反 ⇒ `V3P1006`）；不调 `validate_record`（它的「作物 `priority == -1`」属第 7 步定档语义，本链不适用） | include/AI/neural_network/v3/run/raw_merge.h:404 |
| `vis` 不二次 sigmoid | pose 图内已 sigmoid（C7），`gather_keypoint` 原样读取；有可执行负向自检（见 [frontend_onnx.md](./frontend_onnx.md) §6.4） | include/AI/neural_network/v3/run/processors/decode.h:86 |
| veto 集合 | 本链只可能产生第 2/3/6 步的 veto（`class_ambiguous` / `kp_out_of_box` / `low_kp_conf` / `temporal_unstable`）；第 4/5 步的 `overlap_asparagus` / `too_close` **结构性不产生**（排除清单常量 `kExcluded`） | include/AI/neural_network/v3/run/raw_merge.h:372 |

### 13.3 `single_frame_priority_floor` 失效口径（★ 必读）

第 7 步 `risk_grading` 是**唯一施加 floor 的地方**（`priority = max(priority, single_frame_priority_floor)`，§4.3/§9.1）。它被排除后：

| 项 | 结论 |
|---|---|
| floor 本身 | **失效**（不再有任何代码路径施加 `max(p, 2)`）——这是「第 7 步不在链上」的直接后果，不是配置改动 |
| 时序判据本身 | **仍然生效**：`window_frames` 关联、`temporal_unstable` veto、单帧 `exempt/veto/error` 三档、`frames_seen` 全部照常（3 帧实证：frame0 `frames_seen=1 < 2` ⇒ `temporal_unstable` ⇒ `targets=0`） |
| floor 的写入点仍在库里 | `single_frame_priority_floor` 的诊断写点保留（src/AI/neural_network/v3/run/processors/builtin_processors.cpp:378），只是 pose 链没有消费者；豁免分支见 src/AI/neural_network/v3/run/processors/stream_state.cpp:434 |
| 3 帧按帧序断言 | frame0 `targets=0`（窗口未满）→ frame1/frame2 `targets=2`；**不能**断言「每帧 targets==2」 | tests/ai/neural_network/v3/test_pose_e2e.cpp:802 |

### 13.4 实测（T6/T7，真资产 + 确定性 letterbox 输入）

| 项 | 实测 |
|---|---|
| 单帧（1f） | `records=2 targets=2 vision_pass=2 crop_records=0 vetoed=0`、`targets==vision_pass=true`；逐条 `priority=0`、`d_to_asparagus=null`、`allowed_offset=null`；`frames_advanced=1` |
| 3 帧（3f） | frame0 `targets=0` + `veto=temporal_unstable` + `frames_seen=1`；frame1/2 `targets=2`、`frames_seen=2/3`；每帧 `targets==vision_pass` |
| trace | `v3.pp.nms,v3.pp.class_gather,v3.pp.box_gate,v3.pp.temporal`（精确 4 步；无 `step4_`/`step5_`/`step7_` 诊断键） |
| 真实帧数字（1f） | `grass_a conf=0.969490924 kp=[1166.444906743,742.224041334]`、`grass_b conf=0.854950760 kp=[381.249620089,524.307487177]`（与 T6 demo 取证逐位一致） |
| 用例 | tests/ai/neural_network/v3/test_pose_e2e.cpp:586（`inspect_pose_doc`，trace/计数/字段断言） |
