# run_yolov8 · demo 构建 V3（T11）

> 模块文件：examples/yolov8_demo/run_yolov8.cpp（V3 分支 + 无人值守 CLI）、examples/yolov8_demo/CMakeLists.txt（链接追加）
> 交付目标：`run_yolov8`（examples/yolov8_demo）
> 阶段：**T11**——demo 构建 V3（交付产物，不参与对拍）。V1/V2 分支保持可用；V3 走「前端 → 编译 → 执行器 → 后处理」同一条库内链路。
> 交叉链接：[frontend_onnx.md](./frontend_onnx.md)、[frontend_json.md](./frontend_json.md)、[compile.md](./compile.md)、[executor.md](./executor.md)、[postprocess.md](./postprocess.md)、[multitask.md](./multitask.md)

## 目录

- [1. 定位、范围与数字口径](#1-定位范围与数字口径)
- [2. 构建目标与链接](#2-构建目标与链接)
- [3. 用法（V3 无人值守 CLI）](#3-用法v3-无人值守-cli)
- [4. 运行链路：两条 office 入口](#4-运行链路两条-office-入口)
- [5. det-only 后处理口径（office / COCO 80 类）](#5-det-only-后处理口径office--coco-80-类)
- [6. RawPrediction 合并口径（T6 移交项）](#6-rawprediction-合并口径t6-移交项)
- [7. 退出统计：Session::stats() 与时序计数](#7-退出统计sessionstats-与时序计数)
- [8. 结构化候选字段](#8-结构化候选字段)
- [9. 多任务 nc=4 形态](#9-多任务-nc4-形态)
- [10. 复现与自检](#10-复现与自检)
- [11. 范围边界与残余](#11-范围边界与残余)

## 1. 定位、范围与数字口径

T11 是**交付产物**，不是对拍臂：本页出现的任何耗时/校验和/候选数都是**本次运行实况**（运行环境、合成输入/权重、线程预算均已固定或由命令行给出），**不参与三臂（V1/V2/V3）对拍、不作任何比值来源**，也不声称精度。

三条不可越过的边界：

1. **单 ONNX 是唯一主路径**（方案 §7 用户裁定）：发布/演示默认走标准 ONNX 单文件，且必须经库原生编译管线（IR → 编译 → ExecPlan），**不允许直跑 ONNX**；JSON 前端只用于旧资产兼容（`yolov8n-office-old`）。
2. **V1/V2 分支保持可用**：不带 `--v3` 时仍进入原交互菜单（V1/V2 代码路径零改动；`--engine v1|v2` 等价于回退菜单）。
3. **不引入相机/GUI 之外的新依赖**：V3 分支不打开相机、不开窗口；输入来自确定性合成张量或 `--image` 真实图片（OpenCV 来自既有 `mylib_CV` 链接面）。

入口参数结构见 examples/yolov8_demo/run_yolov8.cpp:1653（`V3DemoOptions`），执行入口见 examples/yolov8_demo/run_yolov8.cpp:2443（`run_v3_demo`）。

## 2. 构建目标与链接

| target | 说明 |
|---|---|
| `run_yolov8` | 交互式演示程序；V3 分支在同一可执行文件内（命令行开关选择） |
| `yolov8_train` | 训练程序（本任务零改动） |

V3 分支直接消费四个 v3 静态库，追加在 run_yolov8 的链接面（不动 `YOLOV8_DEMO_COMMON_LIBS`）：

```
mylib_ai_neural_network_v3             # IR / 注册表 / 编译 / 解释器
mylib_ai_neural_network_v3_frontend    # JSON / ONNX 前端 + 权重回填
mylib_ai_neural_network_v3_executor    # run::Session 并行执行器
mylib_ai_neural_network_v3_processors  # 七步后处理 + RawPrediction 解码
```

构建命令（父会话执行）：

```
cmake --build build --config Release --target run_yolov8
```

产物：`build/bin/Release/yolov8_demo/run_yolov8.exe`（POST_BUILD 会把 `res/models/` 复制到可执行文件同级）。

## 3. 用法（V3 无人值守 CLI）

```
run_yolov8 --v3 [--engine v1|v2|v3] [--entry onnx|json] [--model <名>] [--image <路径>]
           [--frames N] [--threads N] [--conf X] [--out <目录>] [--multitask]
```

| 参数 | 语义 |
|---|---|
| `--v3` | 进入 V3 引擎分支；缺省无参数 ⇒ 原交互菜单 |
| `--engine v1`\|`v2`\|`v3` | 选引擎分支：`v3` = 同 `--v3`；`v1`/`v2` = 不进 V3、退回原交互菜单（只增帮助文本，执行路径不变，examples/yolov8_demo/run_yolov8.cpp:2753） |
| `--entry onnx` | **主路径**：标准 ONNX 直接 lowering 到 IR（缺省） |
| `--entry json` | 旧版兼容：JSON 配置 + 旧 ONNX 权重（非主路径） |
| `--model <名>` | `res/models/` 下模型目录名（缺省 `yolov8n-office`）；**不接受路径/文件名**（含 `/`、`\` 或 `.onnx` 后缀 ⇒ 明确报错并指向 `--image` / 目录名，examples/yolov8_demo/run_yolov8.cpp:2813） |
| `--image <路径>` | 真实图片输入；缺省为确定性合成张量 |
| `--frames N` | 连续执行 N 帧（多任务时序计数按帧累计；缺省 1） |
| `--threads N` | 编译线程预算（缺省 4；固定值保证 `plan_hash`/`bitmap_version` 跨进程可复现） |
| `--conf X` | det-only 解码的 NMS 置信度门（缺省 0.25） |
| `--out <目录>` | 结构化候选 JSON 落盘目录（缺省不落盘） |
| `--multitask` | 多任务 nc=4 合成 IR（T5 内置用例）+ 七步后处理 |
| `--help` | 打印用法 |

参数解析见 examples/yolov8_demo/run_yolov8.cpp:2766（`parse_v3_args`）；`main` 在无 `--v3` 时保持原菜单流程（examples/yolov8_demo/run_yolov8.cpp:2851）。T12 复核：`--help` 输出含 `--engine v1|v2|v3` 行、`--model res/models/yolov8n-office.onnx` 报「只接受 res/models/ 下的模型目录名」并退出 0（t12_v3_logs/demo_help.out、demo_model_path.out）；V1/V2 菜单与 `--engine v1|v2` 回退未改。

## 4. 运行链路：两条 office 入口

### 4.1 office ONNX（主证据）

```
res/models/yolov8n-office/yolov8n-office.onnx
  → frontend::lower_onnx_file       （标准 ONNX 直接 lowering，不落盘中间 ONNX）
  → v3::compile                     （8 段 pass，线程预算固定）
  → frontend::bind_frontend_weights （按 canonical 节点名回填权重）
  → run::Session::run_frame         （ExecPlan 唯一输入；单帧延迟模式）
  → det-only NMS+DFL 解码            （见 §5/§6）
```

- 前端：include/AI/neural_network/v3/frontend/onnx/frontend_onnx.h:52（`lower_onnx_file`）；
- 编译：include/AI/neural_network/v3/compile/compile.h:72（`compile`）；
- 权重回填：include/AI/neural_network/v3/frontend/weight_bind.h:49（`bind_frontend_weights`）；
- 执行：include/AI/neural_network/v3/run/executor.h:139（`Session`）。

demo 会打印源图节点数、被展开规则消费的节点数、未识别节点数（失败时逐条打印节点名/op_type/原因）。ONNX 主路径的 IR 是 37 节点未融合形态（`operator_fusion` 缺省 false，编译期融合开关也保持缺省），与 T3/T4 证据同一形态。

### 4.2 office 旧版 JSON（仅兼容）

```
res/models/yolov8n-office-old/yolov8n-office-old_config.json
res/models/yolov8n-office-old/yolov8n-office-old.onnx
  → frontend::lower_json_file        （JSON → IR，canonicalize）
  → v1 DAGBuilder + CheckpointIO     （37 operators / 42 connections / operator_fusion=false）
  → v3 WeightBundle（按 canonical 名配对）
  → v3::compile → bind_frontend_weights → run::Session → det-only 解码
```

- 前端：include/AI/neural_network/v3/frontend/json/frontend_json.h:37（`lower_json_file`）；
- 旧版权重装载：include/AI/neural_network/runtime/dag_builder.h:78（`DAGBuilder::build`）+ include/AI/neural_network/versioning/checkpoint_io.h:137（`CheckpointIO::load_into`）；
- 权重包转换：examples/yolov8_demo/run_yolov8.cpp:1692 的 `v3_bundle_from_dag`（demo 本地适配层，与 test_frontend_onnx_parity.cpp 的 `bundle_from_dag` 同构）。

运行命令（旧资产目录名是 `yolov8n-office-old`，不是 `yolov8n-office`）：

```
run_yolov8 --v3 --entry json --model yolov8n-office-old --out t11_v3_logs
```

## 5. det-only 后处理口径（office / COCO 80 类）

`yolov8n-office` 是 **80 类 COCO 检测模型**：无关键点、无作物/草种语义。T6 的七步安全链路（类别条件 gather、框滤关键点、保护区安全区、allowed_offset、时序、风险分级）**在这里不适用**。demo 的显式口径是：

**decode-only（第 1 步 NMS + DFL 解码），第 2–7 步 `not_applicable`。**

- 只调用 `v3.pp.nms` 语义的 `decode_detections`（include/AI/neural_network/v3/run/processors/decode.h:141）与 `make_head_binding`（include/AI/neural_network/v3/run/processors/decode.h:66）；
- 不调用 `run_postprocess`（include/AI/neural_network/v3/run/processors/pipeline.h:71），**绝不**把 COCO 类别塞进草种 slot；
- 候选记录显式打印 `veto_reason=not_applicable_det_only`、`priority=not_applicable`（JSON 中 `priority=null`），并列出被跳过的六步名；
- `--out` 落盘的 det-only JSON 含 `det_only=true`、`not_applicable_steps` 与 NMS 参数，便于事后审计「这不是安全链路输出」。

实现：examples/yolov8_demo/run_yolov8.cpp:2143（`v3_print_det_only_candidates`）；HeadSpec 由 `nc` 派生、`class_species` 全 -1（结构上无关键点通道），见 `v3_det_only_spec`（同文件 :2134）。该口径同时写入 [postprocess.md](./postprocess.md) 的 det-only 节。

★ 读法：det-only 的 `priority` 是**占位/不适用**，不是 7 步定档的数值；任何下游不得把它当风险档位。

★ 诊断口径（T11 实测）：缺省 `--conf 0.25` 下候选 **0** 条是**空集证据**（写进候选 JSON 的空数组），不是链路失败；`--conf 0.01` ⇒ **29** 条、`--conf 0.0001` ⇒ **1267** 条，三档来自同一输入、同一进程入口，证明 NMS+DFL 解码正常、只是确定性噪声输入触不动 0.25 门限。三档均为「本次运行实况」。

## 6. RawPrediction 合并口径（T6 移交项）

T6 移交项：RawPrediction 是「4+nc+kpt_channels 行 × anchors」合并口径，接真实后端需补 det/kpt 双张量 → 合并适配，并校验行序/通道映射。T11 在 **demo 本地适配层**内完成，未改 `v3/run/processors` 语义：

`v3_merge_det_kpt`（examples/yolov8_demo/run_yolov8.cpp:1920）做三件事：

1. **det 原始块 → 已解码行**：v3 的 `detect_head` 算子 forward 返回**未解码**拼接：每尺度按 `block_order`（缺省 `cls_first`）为 `[cls(nc) 块, reg(4*reg_max) 块]`，通道连续、空间位置连续（与 v1 `PostProcessor` 的 `detect_dfl_nms` 解码布局一致）。每尺度 H/W 优先取计划内 `detect_head` 输入 value 的形状（合成 IR 显式给出 16×16）；**真实 ONNX/JSON 前端的中间 value 不携带形状** ⇒ 退回 `detect_head` 算子缺省 strides `{8,16,32}` 由画布边长推导（640 → 80/40/20），并用「分尺度累加 == 输出元素数」做自证（不通过即确定性报错，不猜）。逐 anchor 将 reg 分布送入 `DetectHeadOperator::dfl_decode`（include/AI/neural_network/operators/detect_head_operator.h:110，与 v1 解码同一实现），得到 box 的 letterbox 像素 `cx,cy,w,h`；cls logits 做 sigmoid 放入 4..4+nc 行。
2. **kpt 合并**：多任务合成 IR 的三条分支都是同一 16×16 网格、kpt 分支也是 16×16 空间张量；anchor a → (scale, row, col) → kpt 通道 `c` 的取值 = `kpt[c, row, col]`，按 `4+nc+c` 行写入。若 kpt 空间尺寸与 det 分支不同，按最近网格比例映射（仅合成/演示用）。
3. **letterbox 反算参数**：`raw.letterbox_ratio` / `letterbox_pad` / `image_hw` 来自预处理同一 `letterbox_meta`（合成输入为恒等 meta：ratio=1、pad=0、image_hw=画布）。

随后：

- det-only 把 `RawPrediction` 交给 `decode_detections`；
- 多任务把同一 `RawPrediction` 交给 `run_postprocess`（七步链路），由它按 `HeadBinding` 做类别条件 gather 与后续步骤。

★ **残余（如实登记）**：真实多任务资产（单 ONNX 标注协议导出的 `[1, K, 3, anchors]` kpt 张量等）尚未接入；本轮的 kpt 合并映射只覆盖 T5 合成 IR 的 16×16 同构分支形态。接入真实导出件时必须按导出布局复核行序/通道映射，并重新取证（见 §11）。另两条 T6 移交项在本适配层**未做**：①`RawPrediction` 仍是「4+nc+kpt_channels 行 × anchors」**合并口径**（det/kpt 双张量 → 合并的通用适配未做，本轮是把 det 原始块与 kpt 分支按合成网格对齐后拼行）；②时序关联容差按**解码后被图像边界裁剪的框短边**计算（`max(assoc_tol_px_min, assoc_tol_ratio × 框短边)`），接真实后端时须复核该口径（裁剪前后的短边会变）。

## 7. 退出统计：Session::stats() 与时序计数

### 7.1 Session::stats()（C16）

退出时打印 include/AI/neural_network/v3/run/executor.h:100（`SessionStats`）的全部可证字段：

| 组 | 字段 |
|---|---|
| 计划身份 | `plan_hash`、`rule_set_version`、`bitmap_version` |
| 交付/在途 | `delivery_policy`、`inline_policy`、`inline_intraop`、`max_inflight`、`inflight_frames` |
| 帧 | `frames_submitted` / `frames_completed` / `frames_delivered` / `frames_dropped` / `frames_failed` |
| 块 | `node_count`、`blocks_dispatched`、`blocks_completed`、`inline_waits`、`nodes_inlined`、`block_kernel_nodes`、`block_kernel_fallback_nodes` |
| **每节点块数** | `node_blocks`（顺序 == plan.nodes，值 == plan.schedule[i].blocks） |
| 计划/内存 | `nodes` / `outputs` / `inputs` / `bitmap_thread_budget` / `arena_bytes`（**取自 `plan.memory.arena_bytes`**，打印在 `[V3 stats] plan:` 行） |

**T12 按实现核对（原文「内存 = frame_slots、arena_bytes（与 plan.memory.arena_bytes 对照）」不成立，已改）**：`SessionStats` 确有 `frame_slots` 与 `arena_bytes` 字段（include/AI/neural_network/v3/run/executor.h:116-117），但 demo 的 `v3_print_session_stats`（examples/yolov8_demo/run_yolov8.cpp:1828）**不打印 `frame_slots`**，`arena_bytes` 也是从 `plan.memory.arena_bytes` 取的（不是 `stats.arena_bytes`）。上表只列真实打印出来的字段；要看槽数请直接读 `plan.memory.slots`（demo 未打印）。

demo 还会把 `stats.plan_hash` 与 `plan.plan_hash()` 现场比对并打印「一致: 是/否」（examples/yolov8_demo/run_yolov8.cpp:1828 `v3_print_session_stats`）——这是「退出统计字段与 plan 内实际值一致」的自证行。

### 7.2 时序计数（T6 §9.5/§9.8）

`Session::stats()` 本身**不含**时序字段（T6 的合同是「与执行器 stats 并列输出、不互相推导」）。T11 demo 在本地持有 `PerStreamStateStore`（include/AI/neural_network/v3/run/processors/stream_state.h:95），多任务路径结束后从 `total_counters()` / `stream_ids()` / `stream_counters()` / `snapshot()` 只读消费，并在同一退出统计块并列打印：

- `frames_advanced` / `observations` / `tracks_created` / `tracks_matched` / `tracks_evicted` / `tracks_cleared_on_discontinuity` / `tracks_active` / `max_tracks_active` / `temporal_unstable` / `exempted_single_frame` / `out_of_order_frames` / `dropped_frames` / `drop_events` / `enter_conflicts` / `resets` / `streams_created` / `streams_destroyed`；
- 每个 stream 的 `sequence_length` / `last_frame_index` / `single_frame_mode` / 轨迹列表长度。

字段名逐字等于 postprocess.md §9.5 的固定合同（未改名、未推导）。**未改 v3/run/executor 任何代码**：本轮把「Session::stats() 消费时序计数」落在 demo 适配层（store 由 demo 持有，本来就必须由调用方传给 `run_postprocess`）。

## 8. 结构化候选字段

### 8.1 det-only（office）

每条候选打印：`class_id` / `class_name` / `conf` / `bbox=[x1,y1,x2,y2]`（原图像素）/ `veto_reason=not_applicable_det_only` / `priority=not_applicable` / `anchor`。帧级打印 `nc` / `anchors` / 尺度数 / 候选数以及 NMS 参数。`--out` 的 JSON 同时含 `det_only`、`not_applicable_steps`、`priority=null`（见 §5）。

### 8.2 多任务（nc=4）

使用 T6 的 `FrameDocument` / `Record`（include/AI/neural_network/v3/run/processors/postprocess_types.h:97），每条记录打印：`class_id` / `class_name` / `conf` / `priority` / `vision_pass` / `veto_reason`（主因，含 `overlap_crop` 的渲染口径）/ `veto_reasons`（全部）/ `kp_slot` / `temporal_frames_seen` / `risk_flag`；帧级打印 `n_records / n_targets / n_vision_pass / n_vetoed / n_crop_records`。`--out` 落盘 `frame_<i>_candidates.json`（`frame_document_to_json`，确定性 JSON），全量记录都在其中。

## 9. 多任务 nc=4 形态

发布形态是 **nc=4 多任务模型**（0 asparagus 作物只框无点；1/2/3 草各 1 个关键点；KPT_SHAPE=(3,3)；作物类结构上 0 通道）。本轮**没有真实 nc=4 权重资产**，demo 提供 `--multitask` 内置用例：

- 合成 IR：`v3_make_multitask_ir`（examples/yolov8_demo/run_yolov8.cpp:2239）——stem + p3/p4/p5 + detect_head + 1×1 kpt 分支，det/kpt 双任务共享同一 backbone（节点只实例化一次）；
- 4 类真 schema 的草种表/class_species 以 JSON 注入（`attach_task_config`，改表零代码）；kpt 通道由 HeadSpec 派生为 9（3 草种 × 1 点 × 3 维）；
- 合成权重确定性回填（`v3_fill_synthetic_weights`）；输入 16×16 确定性合成张量；
- 执行后走完整七步后处理（`run_postprocess` + `PerStreamStateStore`），打印结构化候选与时序计数；`--frames N` 时按 frame_index 递增推进时序。

★ **不假装真实精度**：合成 IR + 合成权重只证明「编译→执行→后处理→结构化输出」链路可运行；不产生任何精度/安全结论，也不作为真实 nc=4 资产的可执行性证据。

## 10. 复现与自检

- **确定性输入**：合成输入用整数线性同余（不依赖 `rand`/时间/硬件），同参数两次运行逐字节一致；
- **输出校验和**：每帧打印各输出张量形状 + FNV-1a 校验和（仅取证用途），两次运行应一致；
- **固定线程预算**：`--threads` 缺省 4 ⇒ `bitmap_version`/`plan_hash` 跨进程可复现（对拍口径要求显式给定预算）；
- **两次运行**：同命令跑两次，比较 `[V3] frame=... 校验和=` 行、`[V3 stats] Session::stats` 行与候选计数/JSON 字节。

自检命令（本机 `build/` 已有配置）：

```
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --entry onnx  --out t11_v3_logs
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --entry onnx  --image <图片路径> --out t11_v3_logs
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --entry json --model yolov8n-office-old --out t11_v3_logs
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --multitask --frames 2 --out t11_v3_logs
```

（`t11_v3_logs/` 是 T11 日志目录，不参与源码/CMake。`--out` 接受 UTF-8 路径：Windows 上 demo 显式把 UTF-8 字符串转宽路径再落盘，避免窄路径按 ANSI 代码页转换中文路径失败。）

★ 合成输入是确定性噪声，det-only 候选数在缺省 `--conf 0.25` 下为 **0**（本次运行实况，不是失败）。**这是空集证据，不是解码失效**：同一输入把门限降到 `--conf 0.01` 得 **29** 条、`--conf 0.0001` 得 **1267** 条（T11 实测，见 t11_v3_logs/），说明解码链路正常、只是噪声输入上没有越过 0.25 的检测。要看非空候选请用 `--image` 真实图片（office 是 COCO 80 类，对杂草域图片的类别/置信度无业务含义，仍只作运行实况）。

## 11. 范围边界与残余

**本轮做了**：run_yolov8 的 V3 分支（ONNX 主路径 + JSON 旧版兼容两条 office 入口）、det-only 显式口径、多任务 nc=4 合成链路与七步后处理、Session::stats 全字段退出打印、RawPrediction 合并适配、demo CMake 纯追加链接、本页与 postprocess.md 的 det-only 节。

**本轮未做 / 残余（不掩盖）**：

1. **`Session::stats()` 不含时序字段**：时序计数由 demo 适配层从 `PerStreamStateStore` 并列打印。若后续要求库层内置，需要在 T12/后续任务里给 `Session` 增加 store 接入（会改 executor 公共头，本任务按「改动限定在 v3/run + demo 本地适配层」收口在 demo）。
2. **真实多任务资产未接入**：kpt 合并按 T5 合成 IR 的 16×16 同构分支形态实现；真实导出件（`[1,K,3,anchors]` 布局、单 ONNX 标注协议）需在 T12 补链路后按导出布局复核并重新取证。
3. **真实图片输入只做 letterbox + 推理**：不做可视化/GUI（窗口在 V1/V2 菜单路径）；`--image` 的图片经 OpenCV 读取（既有依赖），不新增第三方库。
4. **JSON 前端非主路径**：仅用于旧资产兼容，不能承载新能力（方案 §7 用户裁定 (b)）。
5. **demo 数字不参与对拍**：本页任何数字都不作为 V1/V2/V3 性能结论；三臂对比按方案 §8/T12 的固定口径单独执行。
6. **资产缺失即报错/77**：office ONNX、旧 JSON+ONNX 缺失时 demo 明确报错退出（不静默）；测试侧沿用 77 跳过口径。

## 12. 锚点与用例索引

- 代码锚点：见各节 file:line（run_yolov8.cpp 的 V3 段、CMake 追加、库公共头）；
- 库侧待复核项：RawPrediction 合并（§6）、时序计数并列口径（§7.2）已在本文档与 postprocess.md 同步；
- 质量门回核：`check_anchors.ps1 -Md docs\开发手册\ai\neural_network\v3\demo.md`（与 postprocess.md 各跑一次，要求 SCALE=… MISMATCH=0 NOTFOUND=0）。
