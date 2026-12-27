# run_yolov8 · demo 构建 V3（T11 → D1-v3 整改）

> 模块文件：examples/yolov8_demo/run_yolov8.cpp（V3 分支 + CLI）、examples/yolov8_demo/CMakeLists.txt（链接追加）、tests/ai/neural_network/v3/test_v3_acceptance.cpp（迁出的测试职能）
> 交付目标：`run_yolov8`（examples/yolov8_demo）+ `test_v3_acceptance`（tests，probe 风格）
> 阶段：**T11**（demo 构建 V3）→ **D1-v2**（V3 作为引擎选项）→ **D1-v3**（用户 2026-11-20 23:30/23:40 人工验收 + 2026-11-21 裁定：**V3 走进真实相机 + 实时显示 + 3 帧在途、显示不阻塞；V3 零新增配置项；测试职能迁到 tests**）
> 交叉链接：[frontend_onnx.md](./frontend_onnx.md)、[frontend_json.md](./frontend_json.md)、[compile.md](./compile.md)、[executor.md](./executor.md)、[postprocess.md](./postprocess.md)、[multitask.md](./multitask.md)、[gpu_backend.md](./gpu_backend.md)

## 目录

- [1. 定位、范围与数字口径](#1-定位范围与数字口径)
- [2. 构建目标与链接](#2-构建目标与链接)
- [3. 用法（V3 CLI，D1-v3 收窄）](#3-用法v3-clid1-v3-收窄)
  - [3.1 V3 作为引擎选项（终端菜单，D1-v3）](#31-v3-作为引擎选项终端菜单d1-v3)
- [4. 运行链路：两条 office 入口](#4-运行链路两条-office-入口)
- [5. det-only 后处理口径（office / COCO 80 类）](#5-det-only-后处理口径office--coco-80-类)
- [6. RawPrediction 合并口径（T6 移交项）](#6-rawprediction-合并口径t6-移交项)
- [7. 统计：在途/显示循环、Session::stats() 与时序计数](#7-统计在途显示循环sessionstats-与时序计数)
- [8. 结构化候选字段](#8-结构化候选字段)
- [9. 多任务形态：demo 由 plan 推导，合成用例在 tests](#9-多任务形态demo-由-plan-推导合成用例在-tests)
- [10. 复现与自检](#10-复现与自检)
- [11. 范围边界与残余](#11-范围边界与残余)
- [12. 锚点与用例索引](#12-锚点与用例索引)
- [13. tests 目标 test_v3_acceptance（迁出的测试职能）](#13-tests-目标-test_v3_acceptance迁出的测试职能)
- [17. examples/model 推理侧实时截图流输入源（T4，2026-12-18）](#17-examplesmodel-推理侧实时截图流输入源t42026-12-18)
- [18. T4 model 侧联动：v1 pose 拒绝、按类多色绘制与关键点绘制（2026-12-26）](#18-t4-model-侧联动v1-pose-拒绝按类多色绘制与关键点绘制2026-12-26)

## 1. 定位、范围与数字口径

T11/D1 是**交付产物**，不是对拍臂：本页出现的任何耗时/校验和/候选数都是**本次运行实况**，**不参与三臂（V1/V2/V3）对拍、不作任何比值来源**，也不声称精度。

D1-v3 之后的职责划分（用户 2026-11-21 裁定）：

1. **demo = 真 demo**：V3 与 V1/V2 同构地走进**真实相机**并 `imshow` **实时显示**；推理**3 帧在途**（提交队列深度 3、队满丢最旧），显示循环按相机帧率继续刷新，**绝不等推理**。**T6（2026-11-22 用户裁定）以后**：3 帧队列只保留在 **GPU 臂**；**CPU 臂改为 latency 形态（`max_inflight=1` + `latest` + `inline_intraop=true`）+ 异步泵**（主线程只采集/显示），显示同样不等推理（见 §3.1）。
2. **demo 零新增配置项**：V3 只复用既有「3. 模型选择」「6. 计算设备」「7. 混合精度」「9. 推理引擎」；入口（ONNX/JSON）由模型目录自动判定、后处理形态由编译后的 plan 自动推导、**编译预算取运行期池核心线程数**（本机 32，不是固定常量）、**不落盘**。
3. **测试职能迁到 tests**：显式入口/线程预算/结构化落盘/逐节点 CPU 参考对拍/T5 合成多任务用例都在无人值守目标 `test_v3_acceptance`（§13），demo CLI 不再接受这些开关（给了会明确报错并指向该目标）。
4. **V1/V2 分支保持可用且零改动**：不带参数进原交互菜单；`--engine v1|v2` 等价于回退菜单。

入口参数结构见 examples/yolov8_demo/run_yolov8.cpp:1916（`V3DemoOptions`，含相机/设备/精度），执行入口见 examples/yolov8_demo/run_yolov8.cpp:3144（`run_v3_demo`）；配置面 → 参数映射见 examples/yolov8_demo/run_yolov8.cpp:2122（`v3_options_from_config`）。

## 2. 构建目标与链接

| target | 说明 |
|---|---|
| `run_yolov8` | 交互式演示程序；V3 分支在同一可执行文件内（命令行开关或菜单选择） |
| `yolov8_train` | 训练程序（本任务零改动） |
| `test_v3_acceptance` | tests 下的 **V3 无人值守验收**（D1-v3 迁入的测试职能；`EXCLUDE_FROM_ALL`、不进 ctest；见 §13） |

V3 分支直接消费四个 v3 静态库，追加在 run_yolov8 的链接面（不动 `YOLOV8_DEMO_COMMON_LIBS`）：

```
mylib_ai_neural_network_v3             # IR / 注册表 / 编译 / 解释器
mylib_ai_neural_network_v3_frontend    # JSON / ONNX 前端 + 权重回填
mylib_ai_neural_network_v3_executor    # run::Session 并行执行器 + run::GpuExecSession（T10.3）
mylib_ai_neural_network_v3_processors  # 七步后处理 + RawPrediction 解码
```

构建命令（定向 target，禁全量/`--clean-first`）：

```
cmake --build build --config Release --target run_yolov8
cmake --build build --config Release --target test_v3_acceptance
```

产物：`build/bin/Release/yolov8_demo/run_yolov8.exe`（POST_BUILD 会把 `res/models/` 复制到可执行文件同级）、`build/tests/Release/neural_network/test_v3_acceptance.exe`。

## 3. 用法（V3 CLI，D1-v3 收窄）

```
run_yolov8 [--v3] [--engine v1|v2|v3] [--model <名>] [--image <路径>] [--frames N] [--conf X] [--help]
```

| 参数 | 语义 |
|---|---|
| `--v3` | 进入 V3 引擎分支（等价于菜单选「推理引擎 = V3」后「开始推理」）。**CLI 不打开相机/窗口**（无人值守），输入用确定性合成张量或 `--image` |
| `--engine v1`\|`v2`\|`v3` | 选引擎分支：`v3` = 同 `--v3`；`v1`/`v2` = 不进 V3、退回原交互菜单 |
| `--model <名>` | `res/models/` 下模型目录名（缺省 `yolov8n-office`）；**不接受路径/文件名**（含 `/`、`\` 或 `.onnx` 后缀 ⇒ 明确报错并指向 `--image` / 目录名，examples/yolov8_demo/run_yolov8.cpp:4210）。**pose 模型同口径传目录名**：`--model yolov8n-pose-关键点-框选`（**中文目录名可用**——窄 argv 先按 ACP→UTF-8 归一，examples/yolov8_demo/run_yolov8.cpp:4179） |
| `--image <路径>` | 真实图片输入（宽路径读取 + `imdecode`，中文路径可用）；缺省为确定性合成张量 |
| `--frames N` | **总帧数**（缺省 **3**）；仍走**同一条 3 帧在途流水线**（不是串行整帧循环）。取值边界与历史容忍度见 §10.1 |
| `--conf X` | det-only 解码的 NMS 置信度门（缺省 0.25；与配置面第 4 项同一份值）。取值边界与历史容忍度见 §10.1 |
| `--task <json>` | **T6/T7**：真实 pose 的任务/草种表配置（UTF-8 JSON 路径）；缺省不给 ⇒ **不 attach**（类别↔关键点槽位的绑定是配置事实，图里没有）；**T13 起**：pose 图（IR 有 pose 事实）缺省时改由事实构造通用 spec（每类 3 点、`class_species` 全 0）而不是零框，需逐物种槽位语义仍须给 `--task`（见 §9.1），examples/yolov8_demo/run_yolov8.cpp:4247 |
| `--npy-input <路径>` | **T6/T7**：T1 确定性 letterbox 张量（与 python 对拍用；几何仍取 `--image`，**必须与 `--image` 同用**，形状必须与计划输入一致），examples/yolov8_demo/run_yolov8.cpp:4253 / examples/yolov8_demo/run_yolov8.cpp:3578 |
| `--help` | 打印用法（examples/yolov8_demo/run_yolov8.cpp:4258） |

> **补充（T4，2026-12-18）**：上表为 `run_yolov8`（examples/yolov8_demo）的 V3 CLI 口径；`examples/model` 的推理 CLI（`model --run/--infer`）选项为 `--model/--engine/--device/--conf/--iou/--video/--camera/--screenshot-window/--screenshot-scheme`、配置键 `run.*`（含 `video/camera/screenshot_window/screenshot_scheme`）；输入源 `--screenshot-window`/`--video`/`--camera` 三选一互斥（含来自 `--config` 的取值），两源及以上并存、非法 scheme、找不到窗口标题均按参数错误打印并退出码 2（`--help` 退出码 0）。详见 §17。
>
> **D1-v3 删除的开关**（用户 2026-11-21 裁定；给了会 `LOG_ERROR` 并以退出码 2 拒绝，不静默忽略）：

| 旧开关 | 现状 | 替代 |
|---|---|---|
| `--entry onnx\|json` | 删除 | 入口自动判定：模型目录内存在 `<名>_config.json` ⇒ JSON 旧版兼容，否则 ONNX 主路径（§3.1） |
| `--threads N` | 删除 | 编译预算 = 运行期池核心线程数（`v3_demo_thread_budget`，口径见 §3.1；tests 侧仍可用 `--threads`） |
| `--out <目录>` | 删除 | demo 无落盘；结构化落盘改用 `test_v3_acceptance --out` |
| `--multitask` | 删除 | 后处理形态由编译后的 plan 推导（§9）；T5 合成用例改用 `test_v3_acceptance --multitask` |

参数解析见 examples/yolov8_demo/run_yolov8.cpp:4175（`parse_v3_args`，三态 `ok` / `help` / `usage_error`）；`main` 在无 `--v3` 时保持原菜单流程（examples/yolov8_demo/run_yolov8.cpp:4277）。

**退出码**（D1-v3 收口）：被删开关 / 非法参数（含未知参数、`--model` 传路径、数值非法——如 `--frames abc`、`--conf 2`；`--frames` 要求 1..1000000 整数、`--conf` 要求 0..1，整串必须被消费，尾随垃圾/空串同样拒绝）⇒ 打印 `LOG_ERROR` 并以 **2** 退出（脚本/CI 可与成功区分）；`--help` ⇒ 打印用法并 **0** 退出；正常路径 **0**、真失败路径 **1**（均不变）。

### 3.1 V3 作为引擎选项（终端菜单，D1-v3）

无参数启动 `run_yolov8` 进入交互菜单，主菜单为 V1/V2 原形态（1 开始推理 / 2 配置参数 / 0 退出）；V3 是「配置参数 → 9. 推理引擎」的第三个选项（examples/yolov8_demo/run_yolov8.cpp:547 `config_menu`、examples/yolov8_demo/run_yolov8.cpp:4104 `main_menu`）。「开始推理」按引擎分发：V1/V2 ⇒ `run_inference`，V3 ⇒ `run_v3_demo`（examples/yolov8_demo/run_yolov8.cpp:4091 `start_inference`）。

**配置参数菜单 = 9 项**（`run_yolov8` / examples/yolov8_demo 口径：D1-v3 删掉原第 10–15 项，**V3 不新增任何配置项**）

> **T4（2026-12-18）更新**：`examples/model` 的推理参数配置菜单为 **11 项**：1–9 项语义同下表，新增 **10. 视频源 (Video Source)** 与 **11. 实时截图流 (Screenshot Stream)**；三源（相机/视频/实时截图流）为 **V1/V2/V3 共用配置面**（「V3 不新增任何配置项」原口径收敛为「V3 不另立模型/设备配置项」：模型取第 3 项、设备取第 6 项、混合精度取第 7 项）；截图流二级配置、六 scheme 与 CLI 见 §17。

| 项 | 取值 | V3 的用法 |
|---|---|---|
| 1 相机位置 | 索引 | **V3 用**：实时相机索引（菜单路径） |
| 2 相机类型 | RGB / 双目 | **V3 用**：双目初始化失败按「相机不可用」回退 |
| 3 模型选择 | `res/models` 目录名 | **V3 的模型来源**（目录名 `res/models/<名>`）；为空 ⇒ 缺省 `yolov8n-office` 并在日志说明 |
| 4 置信度阈值 | 0~1 | **V1/V2/V3 共用**：V3 det-only 的 NMS 置信度门 |
| 5 NMS IoU 阈值 | 0~1 | V1/V2 用（V3 的 decode 用 `PostprocessConfig::nms` 缺省 iou=0.70，见 §5） |
| 6 计算设备 | CPU / RHI-OpenGL / RHI-DX12 | **V1/V2/V3 共用**；V3 的 GPU 路径只认 DX12（GL 明确按 CPU 执行） |
| 7 混合精度 | 开启 (fp16) / 关闭 (fp32) | **V1/V2/V3 共用**；V3 对应 `GpuExecOptions::fp16`（仅 DX12 生效） |
| 8 运动补偿 | 开 / 关 | V1 在途层用（V3 无运动补偿，行为见 §11） |
| 9 推理引擎 | **V1 / V2 / V3** | 三选；V1/V2 映射到 `infer_rev`（库头 `InferRev` 不动），V3 走 v3 编译执行链路 |

★ 『[返回主菜单]』由控件按**显示位置**编号（`run_yolov8` 本菜单显示为 `10.`，配置项恒为 1–9；`examples/model` 11 项菜单显示为 `12.`，配置项恒为 1–11）。

**V3 的四条「无开关」口径**（每条都在启动日志里显式打印依据与结论）

1. **入口自动判定**（**本节描述 examples/yolov8_demo**；examples/model 自 T5-C 起为 ONNX 优先 + 受控回退，权威段见 §16）：模型目录内存在 `<名>_config.json` ⇒ `json`（旧版兼容，如 `yolov8n-office-old`），否则 `onnx`（主路径）。日志形如 `[V3] 入口自动判定: onnx —— 依据: 模型目录 … 内不存在 …_config.json`。
2. **后处理形态推导**（examples/yolov8_demo/run_yolov8.cpp:2424 `v3_derive_post_shape`）：优先级 ①IR `tasks[]` 声明了 `kpt` 任务；②plan 暴露的 **IR pose 事实**（`plan.pose_facts.present`：`kpt_channels=3K`、`kpt_shape={K,3}`、`head_node`，由 matcher 从 pose_head 节点参数读出并搬进计划；det-only 图 `present=false`）；③图输出 ≥ 2 ⇒ 多任务七步管线；三者皆不满足 ⇒ 单任务 det-only（**推导不出按单任务**）。office 命中第 3 类否定结论：`IR tasks[] 无 kpt 任务、plan 无 pose 事实、图输出 1 个 ⇒ 单任务 det-only`。★ 判据 ② 原先是「plan 里有名字含 `kpt` 的节点」，但 pose_head 的 canonical 名是 `n36`/`n37`、子串永不命中，T13-A 起改读事实（plan 上的 `pose_facts`）。
3. **编译预算 = 运行期池核心线程数（2026-11-21 口径变更）**：`v3_demo_thread_budget`（examples/yolov8_demo/run_yolov8.cpp:1900 声明、examples/yolov8_demo/run_yolov8.cpp:4312 定义）取值链 = `thread::get_pool().core_threads()`（本机缺省 init = `default_core_threads()` = **32**）→ `std::thread::hardware_concurrency()` → 4，再 clamp 到 1..64（与 compile 的 `clamp_budget` 一致）。该值**既进** bitmap/plan_hash（`bitmap_version` 内含 `budget=`），**又是** `derive_bitmap()` 里 `blocks = min(ceil(cost/kGrain), budget)` 的**单节点列块并行上限**（src/AI/neural_network/v3/compile/exec_plan.cpp:167-169）——固定 4 会把 conv 节点压到 4 路。可复现口径因此改为「**同机同池配置下可复现**」：本机实测 budget=32 ⇒ **T9 起 `plan_hash=994217e5d4df800d`、`bitmap_version=8a4c6bbd819af8ed`、`rule_set_version=a2065fe544f6ef8f`、`nodes=23`**（T9 前为 `3438dcde6ccf0240` / `0dd58424a8453268`，因 demo 装配点现注册 `ensure_builtin_fusion_rules` 且融合缺省开 ⇒ office 37→23）；旧值 `041c8bda42cf7007`（budget=4）**保留为 tests `--threads 4` 验收台账的历史口径**（T9 起该台账换为 `f8efbc7059e7284a`），不再是 demo 的启动值。启动日志原文：`[V3] 编译预算: budget=32（= runtime 池核心线程数；bitmap 的 blocks 上限，即单节点列块并行上限）；运行期线程来自同一池（core=32 max=64）`。
4. **无落盘**：demo 运行期不写任何结构化候选 JSON；候选画在画面上，逐条候选日志默认随日志门关闭（总数见退出汇总行，门开后按帧打印；落盘改 `test_v3_acceptance --out`）。

**实时显示与在途形态（D1-v3 核心验收点；CPU 臂自 T6 改为 latency + 异步泵）**

- **CPU 臂（T6 起，2026-11-22 用户裁定）**：`run::Session` 走 **latency 形态** —— `max_inflight=1`（`kDemoV3CpuInflight`，examples/yolov8_demo/run_yolov8.cpp:1907）+ `policy=DeliveryPolicy::latest` + **显式 `inline_intraop=true`**（examples/yolov8_demo/run_yolov8.cpp:3439；同时打一行日志说明「只有 max_inflight==1 时该开关才生效」），并配 **CPU 异步泵 `V3CpuPipe`**（examples/yolov8_demo/run_yolov8.cpp:2995）：
  - **主线程**只做：相机取帧 → letterbox → `pipe.submit()`（**不阻塞**，只保留「最新待执行帧」单槽，旧待帧被顶掉计 `dropped` = 丢最旧）→ `pipe.try_take_latest()`（非阻塞）→ 在当前相机帧上画框 → `imshow` → `waitKey(1)`；**整段不调任何 `Session` 接口**（`Session` 唯一的调用者是 worker）。
  - **worker 线程**：`session->submit()` + `wait_take(50ms)` 直到该帧交付（内联单块节点的执行就发生在 worker 的等待接口里）；结果单槽「最新覆盖」，未被取走即覆盖计 `dropped_output`。
  - **为什么必须换线程**：latency 形态下内联执行发生在「调用等待接口的线程」上 ⇒ 相机循环自己调 `submit/wait_take/try_take` 会被推理整段阻塞，帧率被钳到推理速度（改前实测 **~0.5–0.9 s/帧**）。换线程后相机刷新与推理**解耦**。
  - **实测（2026-11-22 本机，ASUS FHD webcam 索引 0 + 真实窗口）**：`相机帧(显示循环)=302 / 实际执行提交=25 / 完成=25 / 显示取走=24 / 待帧被顶掉(丢最旧)=276 / 结果覆盖丢弃=0 / 提交失败=0`，`nodes_inlined=750`（= 30 × 25）、`inline_waits=0`；**显示循环 ≈25–30 fps**（302 帧 / ~10–12 s，与相机 30 fps 标称吻合）而**推理 ≈2.5 fps**（p50 ≈390–400 ms/帧）⇒ 相机已不再被推理拖动。（该读数是**相机实时 + demo budget=32 + 未融合**配置；bench 口径的 CPU 单帧 p50 是另一套配置——BN 修复后 276 ms、`inline_intraop=true` 臂中位 202.8 ms，融合对 CPU 无已确认收益（比值中位 ≈1.03）——两者配置不同，**不可横比**。）
  - **框的滞后（如实标注）**：画面是「最新相机帧 + 最近一次完成结果的框」，**最大滞后 ≈ 1 帧推理耗时**（本机 0.39–0.65 s）。没做「同帧叠加」——那需要 worker 回传该帧原图（每帧多一次 BGR 拷贝），本轮未做，代码注释已写明。
  - **有限帧模式（`--v3 --frames N`）语义不变**：不进异步泵，仍是逐帧同步 `submit → wait_take(50ms) → try_take`；实测 `submitted=5 completed=5 delivered=5 dropped=0`、台账校验和 **15/15** 一致（3 跑 × 5 帧）、`nodes_inlined=150`、`blocks_dispatched==completed==1305`、`inline_waits=0`。
- **CPU 臂（D1-v3 历史形态，2026-11-21）**：当时是 `run::Session{max_inflight=3, policy=latest}`、主线程自己采集/显示并调 `submit()` / `try_take()`（非阻塞）。该形态的读数（`在途=3 … 帧耗时 p50=5801.53ms`、显示循环 540 次）**保留为 D1-v3 历史证据**，但自 T6 起不再是 CPU 臂行为——**读 §3 的 b) 实测行时必须连同本条一起看**。
- **GPU 臂（DX12，用户 2026-11-21 裁定，未受 T6 影响）**：T10.3 只交付**单帧** GPU 执行器（`gpu_output_cache_` 不可当帧数据），故保持**流水线级** 3 帧在途——提交队列深度 3、队满丢最旧，工作线程**串行**执行 `GpuExecSession::run_frame`（执行 inflight=1），主线程采集/显示不阻塞（examples/yolov8_demo/run_yolov8.cpp:2847 `V3GpuPipe`）。启动日志固定打印一行事实：`[V3] GPU 臂：队列在途=3，执行串行（inflight=1），显示不阻塞`。**每帧 GPU 槽/算子实例克隆超出 T10 范围**，登记为后续项（方案 §10）。
- **GPU 臂 `compare_per_node=false`**：逐节点 CPU 参考对拍属测试职能，已迁到 `test_v3_acceptance --device dx12`（§13）；demo 的逐帧 `gpu_nodes/cpu_nodes/回退计数/帧耗时` 行随日志门默认关闭（examples/yolov8_demo/run_yolov8.cpp:2143 `v3_print_gpu_frame_report`，§7.4），回退节点逐条 WARN 保留，退出打 `[V3 GPU] 回退汇总`。
- **相机不可用不静默**：相机初始化失败时打印 `[V3] **本次无相机**（索引 …）：日志告警后回退确定性合成输入继续跑（无实时画面），共 3 帧`，跑满一个在途窗口后回菜单（可自动化验证）。相机采集循环不因推理慢而阻塞。
- **在途统计行**（examples/yolov8_demo/run_yolov8.cpp:2664 `v3_print_pipeline_stats`）：
  `[V3 stats] <臂> 在途=N submitted=… completed=… delivered=… dropped=… submit_rejected=… 显示循环=… 帧耗时 p50=…ms p95=…ms 样本=…`
  ⇒ 同一行里「显示循环」远大于「completed」即可证明显示未被推理阻塞。**日志降噪（2026-12-02）**：实时模式每 60 次显示的周期行随日志门默认关闭（§7.4），退出的终态汇总行恒打印。CPU 实时臂的 `N` 自 T6 起是 **1**（latency），GPU 臂仍是 3。

**设备/精度如何影响 V3**（选择面就是第 6/7 项那同一份 `RunAppConfig::gpu_backend / mixed_precision`）

| 配置 | V3 执行器 | 语义 |
|---|---|---|
| 设备 = CPU（缺省） | `run::Session`（T4 并行执行器）——**T6 起为 latency 形态：`max_inflight=1` + `latest` + `inline_intraop=true`**，相机实时路径再由 `V3CpuPipe` 异步泵承载（GPU 臂与有限帧模式不受影响） | demo（budget=32）**T9 起 `plan_hash=994217e5d4df800d`**（T9 前 `3438dcde6ccf0240`）；tests `--threads 4` 台账 **T9 起 `plan_hash=f8efbc7059e7284a`**（T9 前 `041c8bda42cf7007`）、合成输入帧校验和 **T9 起 `0x12695833469466058055`**（十进制真值 `12695833469466058055`；T9 前 `0x15335827622202720576`）（注：c2f 单 pass 融合（T11-D）后已重定基线；T9 CBS 融合缺省开后再重定一次，融合非位级，整网 `max_abs≈1.9e-5`） |
| 设备 = RHI-DX12 | `run::GpuExecSession`（T10.3）+ `V3GpuPipe`（队列 3、串行执行） | 设备自证（adapter/feature_level/fp16/compute_queue/ssbo/vram）+ 后端计划（`gpu_nodes/cpu_nodes/multi_nodes`）；每帧路由与回退计数、回退节点逐条给确定性原因 |
| 设备 = RHI-OpenGL | `run::Session` | V3 后端计划只认 DX12 ⇒ 打印告警后按 CPU 执行；混合精度同时 no-op（打印原因） |
| 混合精度 = 开启 | `GpuExecOptions::fp16=true`（轨 A：fp32 算 + fp16 存） | 仅 DX12 生效；逐帧精度档行随日志门默认关闭（门开后打印 `fp16=1 fp16_nodes=… fp16_native=… fp16_unsupported=…`）。**字段口径（T6 起）**：`fp16_unsupported` **恒 0**（13 键无显式拒绝 fp16 的键）；demo 侧格式串标签仍写着 `fp16_unsupported(cbs)=`，属**历史标签**，取值已不指代 cbs 拒绝 fp16 —— 读日志时以字段值（0）为准，不以标签字面为准。依据：`examples/yolov8_demo/run_yolov8.cpp:2157-2160`、`src/AI/neural_network/v3/run/gpu_executor.cpp:654-665` |
| 混合精度 = 关闭 | `GpuExecOptions::fp16=false` | fp32 档 |

CLI 的 `--v3` 没有设备参数 ⇒ `device=None` ⇒ CPU 路径（**不新增 CLI 开关**，与 D1-v2 一致）。

**与 CLI 的等价关系**

| 菜单操作 | 等价 CLI |
|---|---|
| 引擎 = V3，其余缺省 | `run_yolov8 --v3`（或 `--engine v3`） |
| 第 3 项 → `yolov8n-office-old` | `--v3 --model yolov8n-office-old`（入口自动判成 JSON） |
| 第 4 项 → conf | `--conf X` |
| 第 1/2 项 → 相机 | CLI **无**相机参数（CLI 不打开相机） |
| 第 6 项 → DX12（含第 7 项 fp16） | **无对应 CLI 参数**（DX12 走菜单，或 `test_v3_acceptance --device dx12`） |

**管道自检**（非 TTY ⇒ 菜单走编号 fallback：输入编号 → 选中；`0` = ESC/返回）

```
# b) 引擎=V3 + CPU + 真实相机实时显示：2(配置) 9(引擎) 3(V3) 0(返回) 1(开始推理) 0(退出)
"2","9","3","0","1","0" | & build\bin\Release\yolov8_demo\run_yolov8.exe
# c) 引擎=V3 + DX12 + 混合精度关：… 6(设备) 3(DX12) 7(混合精度) 2(关) 0 1 0
"2","9","3","6","3","7","2","0","1","0" | & build\bin\Release\yolov8_demo\run_yolov8.exe
# d) 引擎=V3 + 双目（本机无双目 ⇒ 触发「本次无相机」回退，跑 3 帧后回菜单）
"2","9","3","2","3","0","1","0" | & build\bin\Release\yolov8_demo\run_yolov8.exe
```

D1-v3 实测（2026-11-21 本机 `build\bin\Release`；日志 `build/d1v3_logs/`）：

- **b)** 真实相机打开成功（`<RgbCamera> 初始化成功: 后端 DSHOW 实测 fps 27.7`），实时循环连续刷新：`[V3 stats] CPU 实时 在途=3 submitted=12 completed=9 delivered=9 dropped=0 submit_rejected=528 显示循环=540 帧耗时 p50=5801.53ms`（**D1-v3 历史读数**，当时的 CPU 臂是 `max_inflight=3` 同步形态，非门；门见下）——**单帧 ~5.8 s 而显示循环 540 次/约 9 帧推理**，证明显示未被阻塞；候选画在画面上（如 `person 0.91`）。**T6（2026-11-22）起该形态已被替换**：CPU 臂改 latency+异步泵后同一相机路径实测 **显示循环 ≈25–30 fps、推理 ≈2.5 fps**（见 §3.1）。
- **d)** `[V3] **本次无相机**（索引 0，双目）：…回退确定性合成输入继续跑（无实时画面），共 3 帧` ⇒ `submitted=3 completed=3`；`delivered/dropped` 由 latest 语义与完成序决定（实测 `delivered=2..3 / dropped=0..1`），**不以计数为门**，验收以「已交付帧校验和 == 台账基线」为准（三帧校验和均 **`0x12695833469466058055`**，T9 起；T9 前 `0x15335827622202720576`）、`plan_hash=994217e5d4df800d`（demo budget=32，T9 起），正常退出回菜单。
- CLI：`--v3 --model yolov8n-office --frames 3` ⇒ 入口判定 onnx、`max_inflight=3 policy=latest`（**D1-v3 历史口径**；T6 起 CPU 臂为 `max_inflight=1 policy=latest inline_intraop=true`，有限帧模式自 T6 实测 `submitted=5 completed=5 delivered=5 dropped=0`、校验和 15/15）、`submitted=3 completed=3`；**`delivered/dropped` 不是定值**——由 latest 语义与完成序决定（同一命令实测 3 次：2 次 `delivered=3 dropped=0`、1 次 `delivered=2 dropped=1`，即 `delivered=2..3 / dropped=0..1`），**不以计数为门**；验收以「已交付帧校验和 == 台账基线」为准（合成输入各帧逐字节相同 ⇒ 任何已交付帧都等于帧 0 基线），三帧校验和同基线（T9 实跑 `样本=3 与台账基线一致=3/3`）；`--v3 --model yolov8n-office-old` ⇒ 入口判定 json（`operators=37 connections=42 operator_fusion=false`）、`plan_hash=994217e5d4df800d`（demo budget=32 实测，**T9 起**；T9 前 `3438dcde6ccf0240`）、JSON 权重包的帧校验和 **`0x16395558381906335156`**（T9 起；T9 前 `0x9584091927318484525`，与 ONNX 导出权重不同值，如实登记）。**JSON 帧校验和的两臂实测归属（T9 批）**：**demo 真权重入口**（本命令 `--v3 --model yolov8n-office-old --frames 1`）= `0x16395558381906335156`（demo 的 `{:016x}` 按十进制输出、`0x` 为历史前缀，十进制真值即 `16395558381906335156`）；**tests 入口**（`build\tests\Release\neural_network\test_v3_acceptance.exe --entry json`，装载同一旧 JSON 权重与合成输入）= printf `%016llx` 的十六进制写法 **`0xe388b97b1fb495b4`** = `16395558381906335156`（两臂本轮**同值**，已用十六进制换算核实），两臂 `plan_hash` 因编译预算不同而不同（demo budget=32 ⇒ `994217e5d4df800d`；tests `--threads 4` ⇒ `f8efbc7059e7284a`），与上面的**帧校验和**归属无关。两者是**同一 uint64 的两种进制写法**，不是不同臂的不同值。
- `--image <中文绝对路径>` 可用：`输入源: 真实图片 E:\文档\…\img (57).jpg (1024x1024) letterbox 到 640x640`。

## 4. 运行链路：两条 office 入口

### 4.1 office ONNX（主证据）

```
res/models/yolov8n-office/yolov8n-office.onnx
  → frontend::lower_onnx_file       （标准 ONNX 直接 lowering，不落盘中间 ONNX）
  → v3::compile                     （8 段 pass，编译预算 = 运行期池核心线程数）
  → frontend::bind_frontend_weights （按 canonical 节点名回填权重）
  → run::Session submit/try_take    （ExecPlan 唯一输入；3 帧在途、latest 取最新）
  → det-only NMS+DFL 解码            （见 §5/§6）
```

- 前端：include/AI/neural_network/v3/frontend/onnx/frontend_onnx.h:67（`lower_onnx_file`）；
- 编译：include/AI/neural_network/v3/compile/compile.h:72（`compile`）；
- 权重回填：include/AI/neural_network/v3/frontend/weight_bind.h:49（`bind_frontend_weights`）；
- 执行：include/AI/neural_network/v3/run/executor.h:167（`Session`）。

demo 会打印源图节点数、被展开规则消费的节点数、未识别节点数（失败时逐条打印节点名/op_type/原因）。ONNX 主路径的 IR 是 37 节点未融合形态，与 T3/T4 证据同一形态。

### 4.2 office 旧版 JSON（仅兼容）

```
res/models/yolov8n-office-old/yolov8n-office-old_config.json   ← 入口自动判定的依据
res/models/yolov8n-office-old/yolov8n-office-old.onnx
  → frontend::lower_json_file        （JSON → IR，canonicalize）
  → v1 DAGBuilder + CheckpointIO     （37 operators / 42 connections / operator_fusion=false）
  → v3 WeightBundle（按 canonical 名配对）
  → v3::compile → bind_frontend_weights → run::Session → det-only 解码
```

- 前端：include/AI/neural_network/v3/frontend/json/frontend_json.h:37（`lower_json_file`）；
- 旧版权重装载：include/AI/neural_network/runtime/dag_builder.h:78（`DAGBuilder::build`）+ include/AI/neural_network/versioning/checkpoint_io.h:137（`CheckpointIO::load_into`）；
- 权重包转换：examples/yolov8_demo/run_yolov8.cpp:2024（`v3_bundle_from_dag`，demo 本地适配层，与 test_frontend_onnx_parity.cpp 的 `bundle_from_dag` 同构）。

运行命令（D1-v3：不再有 `--entry`，入口由目录内容判定；旧资产目录名是 `yolov8n-office-old`）：

```
run_yolov8 --v3 --model yolov8n-office-old
```

## 5. det-only 后处理口径（office / COCO 80 类）

`yolov8n-office` 是 **80 类 COCO 检测模型**：无关键点、无作物/草种语义。T6 的七步安全链路（类别条件 gather、框滤关键点、保护区安全区、allowed_offset、时序、风险分级）**在这里不适用**。demo 的显式口径是：

**decode-only（第 1 步 NMS + DFL 解码），第 2–7 步 `not_applicable`。**

- 只调用 `v3.pp.nms` 语义的 `decode_detections`（include/AI/neural_network/v3/run/processors/decode.h:235）与 `make_head_binding`（include/AI/neural_network/v3/run/processors/decode.h:75）；
- 不调用 `run_postprocess`（include/AI/neural_network/v3/run/processors/pipeline.h:71），**绝不**把 COCO 类别塞进草种 slot；
- 候选记录的逐条打印（`veto_reason=not_applicable_det_only`、`priority=not_applicable`）与六步名清单默认随日志门关闭，门开后按帧打印（§7.4；关闭时候选总数见退出汇总行）；
- 结构化落盘（含 `det_only=true`、`not_applicable_steps` 与 NMS 参数）在 **tests 目标**的 `--out`（§13），demo 不落盘。

实现：examples/yolov8_demo/run_yolov8.cpp:2309（`v3_decode_det_only`）；HeadSpec 由 `nc` 派生、`class_species` 全 -1（结构上无关键点通道），见 `v3_det_only_spec`。该口径同时写入 [postprocess.md](./postprocess.md) 的 det-only 节。

★ 读法：det-only 的 `priority` 是**占位/不适用**，不是 7 步定档的数值；任何下游不得把它当风险档位。

★ 诊断口径：缺省 `--conf 0.25` 下合成噪声输入的候选 **0** 条是**空集证据**（不是链路失败；退出汇总行 `总检出=0` 即该证据）；真实图片则有非空候选（实测可复现：`--image "examples/ai_cli/tools/res/datasets/4/images/img (121).jpg"` ⇒ `person 0.755` / `vase 0.306` / `vase 0.278`；`examples/ai_cli/tools/res/datasets/123/images/img (57).jpg` 实测候选为 0，**不要**用它举例）。

### 5.1 两种 `not_applicable` 口径（demo det-only vs 原生 pose A 案）

| 口径 | 清单 | 落点 |
|---|---|---|
| **demo det-only（office / COCO 80 类）** | 第 **2–7** 步共 6 项：`class_gather` / `box_gate` / `safety_zone` / `allowed_offset` / `temporal` / `risk_grading`（第 1 步 NMS **适用**，走 decode-only） | 本页 §5；[postprocess.md](./postprocess.md) §12 |
| **原生 pose A 案（tests，`test_pose_e2e` 的 `native` 用例）** | **全 7 项**：`v3.pp.nms` / `v3.pp.class_gather` / `v3.pp.box_gate` / `v3.pp.safety_zone` / `v3.pp.allowed_offset` / `v3.pp.temporal` / `v3.pp.risk_grading` —— 逐条打印 `not_applicable`（原生 A 案只要求 lowering/执行/解 17 点，**不伪造作物/打击语义**），且 **`run_postprocess` 调用计数 delta=0** | tests/ai/neural_network/v3/test_pose_e2e.cpp:1157；清单与 fixture 口径见 [acceptance.md](./acceptance.md) §10.3/§10.4 |

> ★ 两者的差别是**适用边界**不是实现差异：det-only 是「第 1 步适用、其余不适用」；原生 A 案是「**整条链都不适用**」（连 NMS 都不调，因为不产出可判定的候选语义）。魔改 pose 则相反——进 [postprocess.md](./postprocess.md) §13 的 4 步裁剪链。

## 6. RawPrediction 合并口径（T6 移交项）

RawPrediction 是「4+nc+kpt_channels 行 × anchors」合并口径。**T6 起合并只剩一份实现**：`merge_det_kpt`（include/AI/neural_network/v3/run/raw_merge.h:100，全仓唯一定义），demo 与 tests 都调它——examples/yolov8_demo/run_yolov8.cpp:2733、tests/ai/neural_network/v3/test_v3_acceptance.cpp:1038（demo 本地的 `v3_merge_det_kpt` / tests 侧的同名实现已随 T6 删除）。它做三件事：

1. **det 原始块 → 已解码行**：v3 的 `detect_head` 算子 forward 返回**未解码**拼接：每尺度按 `block_order`（缺省 `cls_first`）为 `[cls(nc) 块, reg(4*reg_max) 块]`。每尺度 H/W 优先取计划内 `detect_head` 输入 value 的形状；**真实 ONNX/JSON 前端的中间 value 不携带形状** ⇒ 退回 `detect_head` 算子缺省 strides `{8,16,32}` 由画布边长推导（640 → 80/40/20），并用「分尺度累加 == 输出元素数」做自证（不通过即确定性报错，不猜）。逐 anchor 将 reg 分布送入 `DetectHeadOperator::dfl_decode`（include/AI/neural_network/operators/detect_head_operator.h:110，与 v1 解码同一实现）。
2. **kpt 合并**：**3D `[N,3K,A]` 且 `pose_head.decode_folded=true`（真实 pose，T5/T6 起）⇒ 按 anchor 列直接取已解码值**；4D `[1,C,H,W]`（合成 multitask 回归）⇒ 既有逐像素 gather；kpt 为空 ⇒ det-only。布局只按「张量维数 + 计划里 `pose_head.decode_folded`」两个图上事实判定，矛盾 ⇒ `V3P1001` 确定性失败（不猜）。
3. **letterbox 反算参数**：`raw.letterbox_ratio` / `letterbox_pad` / `image_hw` 来自预处理同一 `letterbox_meta`（相机帧每帧由 `letterbox_bgr_to_nchw` 回填；合成输入为恒等 meta）。

★ **口径更新（T6/T7 + T2 修复轮）**：真实魔改 pose 资产**已接入**（`merge_det_kpt` 3D 路径 + 4 步裁剪链，见 [postprocess.md](./postprocess.md) §13）；**T2 修复轮起** pose_head 已能标准域导出为 ONNX，导出件（det+kpt 双输出）可经 v3 前端回读为 `detect_head` + `pose_head` 并重编译前向——库侧闭环由 `test_pose_head_export` 覆盖（合成 K=2、真实魔改资产 640、辣椒苗真实数据训练 1 轮快照；见 [frontend_onnx.md](./frontend_onnx.md) §11.3）；demo 自身的「训练产物 ONNX 再导入实跑」与导出布局独立复核仍待 A 段最终质量轮取证（接导出件时按导出布局复核行序/通道映射，见 §11）。

## 7. 统计：在途/显示循环、Session::stats() 与时序计数

### 7.1 在途/显示循环（D1-v3 新增，证明显示不阻塞）

`[V3 stats] <臂> 在途=N submitted=… completed=… delivered=… dropped=… submit_rejected=… 显示循环=… 帧耗时 p50=…ms p95=…ms 样本=…`（CPU 实时臂 N=1，GPU 臂 N=3）

- CPU 臂：**有限帧/无相机路径**的 `submitted/completed/delivered/dropped` 取自 `Session::stats()`（`frames_*`），`submit_rejected` 是 demo 侧 `V3R1008` 背压计数；**相机实时路径（T6 起）** 的计数取自 `V3CpuPipe`：`相机帧(显示循环)` = 主线程 `imshow` 次数、`实际执行提交` = worker 真正 submit 的帧数、`待帧被顶掉(丢最旧)` = `dropped`、`结果覆盖丢弃` = `dropped_output`、`提交失败` = submit 返回 `V3R1008` 的次数。实时模式每 60 次显示的周期行随日志门默认关闭（§7.4），退出时打一条终态汇总（恒打印）。
- GPU 臂：取自 `V3GpuPipe`（队列 submitted/completed/丢最旧 dropped/丢最新 rejected）。
- `显示循环` = `imshow` 次数（相机帧率驱动）；与 `completed` 对比即可判断「显示是否被推理拖住」。

### 7.2 Session::stats()（C16，CPU 路径退出打印）

退出时打印 include/AI/neural_network/v3/run/executor.h:128（`SessionStats`）的全部可证字段（examples/yolov8_demo/run_yolov8.cpp:2085 `v3_print_session_stats`）：

| 组 | 字段 |
|---|---|
| 计划身份 | `plan_hash`、`rule_set_version`、`bitmap_version` |
| 交付/在途 | `delivery_policy`、`inline_policy`、`inline_intraop`、`max_inflight`、`inflight_frames` |
| 帧 | `frames_submitted` / `frames_completed` / `frames_delivered` / `frames_dropped` / `frames_failed` |
| 块 | `node_count`、`blocks_dispatched`、`blocks_completed`、`inline_waits`、`nodes_inlined`、`block_kernel_nodes`、`block_kernel_fallback_nodes` |
| **每节点块数** | `node_blocks`（顺序 == plan.nodes，值 == plan.schedule[i].blocks） |
| 计划/内存 | `nodes` / `outputs` / `inputs` / `bitmap_thread_budget` / `arena_bytes`（取自 `plan.memory.arena_bytes`） |

demo 还会把 `stats.plan_hash` 与 `plan.plan_hash()` 现场比对并打印「一致: 是/否」。

**DX12 路径的退出统计**：设备选 RHI-DX12 时 V3 走 `run::GpuExecSession`（不改 T4 `Session` 语义），逐帧路由/精度档/回退数行（`gpu_nodes/cpu_nodes/exception_fallback/fail_fallback/no_gpu_entry/internal_cpu/single_device_calls/multi_device_calls/fp16_*`、帧耗时）随日志门默认关闭（examples/yolov8_demo/run_yolov8.cpp:2143，§7.4），回退节点逐条 WARN 保留；退出时打印后端计划摘要、设备自证与 `[V3 GPU] 回退汇总`。

### 7.3 时序计数（迁到 tests）

时序计数（`PerStreamStateStore::total_counters()` 等）随多任务七步后处理一起迁到 `test_v3_acceptance`（tests/ai/neural_network/v3/test_v3_acceptance.cpp:669 `print_temporal_stats`）。demo 只在推导出多任务时持有一个 store（examples/yolov8_demo/run_yolov8.cpp:2462 `v3_run_multitask_derived` 内创建）；帧级结构化候选打印默认随日志门关闭（总数累计进退出 `[V3 multitask] 汇总` 行，§7.4），不再打印时序全表——**demo 不为测试口径服务**。

### 7.4 逐帧日志门与结尾总结（日志降噪，2026-12-02 用户裁定）

> demo 是交付物，缺省不带调试层跑：V2 滚动性能行与 V3 逐帧/周期行一律经日志门 `DEMO_TRACE` 打印，
> 被抑制的信息由退出期结尾总结行覆盖。定义见 examples/yolov8_demo/run_yolov8.cpp:150（`DEMO_TRACE` / `DEMO_TRACE_ON`）。

**开合语义（v3 调试层实例门；两条件同时满足才输出）**：

| 条件 | 取值 |
|---|---|
| `MYLIB_V3_PROFILE`（中立开关 include/debug/debug_config.hpp，经 profile_layer.h 带入） | Release=0、Debug=1 |
| `profile::layer::active()` 非空（调试层实例已声明且存活） | demo 从不声明 ⇒ 恒空 |

⇒ Release / Debug **两种构型默认都关**；关闭态整段不求值（实参不进 AST、格式串不进二进制，与 profile_layer.h 关闭态同形）。
取证开法：在 main 所在 TU 加一行 `MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile)`——Debug 构型直接生效，Release 构型还需把 debug_profile.h 的主开关置 1（开启后逐帧行恢复，且退出会另写 v3_profile.json/csv 调试层产物）。

**被日志门收起的行（缺省不打印）**：

| 分类 | 行 |
|---|---|
| V3 逐帧 | `[V3] seq=N 执行成功…校验和`、`帧校验和 vs 台账基线`、`detect_head 输入形状未进 IR…`、`[V3 det-only] frame=N 口径…`、`not_applicable…`、`[V3 候选]`（逐条）、`[V3 multitask] frame=N 结构化候选` |
| V3 GPU 逐帧 | `[V3 GPU] frame=N 路由/精度档/回退数`（回退节点逐条 WARN 保留——异常面不属 inf 泛洪） |
| V3 周期 | `[V3 stats] <臂> 在途=…` 每 60 显示循环一行（循环后的终态行恒打印） |
| V2 滚动 | `性能 [V2] 窗口吞吐 / 单帧前向 / 感知延迟` 三行（每 60 帧或 1 秒一组）；V1 窗口行不收（既有不变量） |

**结尾总结（恒打印；覆盖被抑制信息）**：

| 行 | 覆盖内容 |
|---|---|
| `[V3] 校验和汇总: 样本=… 最近=… 与台账基线一致=M/N` | 逐帧校验和全程记账（非比对口径时明示） |
| `[V3 det-only] 汇总: 交付帧=… 有检出帧=… 总检出=…（口径: nc/anchors/尺度数/conf/iou/class_agnostic）` | 逐帧口径行 + 候选计数 |
| `[V3 multitask] 汇总: 帧=… n_records 累计=… n_vetoed 累计=… n_crop_records 累计=…` | 逐帧结构化候选行 |
| `[V3 GPU] 回退汇总: 累计回退节点 N 次` | 逐帧回退数 |
| `性能汇总 [V2]: 交付 N 帧 / 取回墙钟 …（fps=(N-1)/(t_last-t_first)）+ 前向与感知延迟 mean/p50/p95` | V2 滚动窗口三行的全程版本 |

计数不受日志门影响：门关着也照常累计，保证结尾总结行永远完整。

## 8. 结构化候选字段

### 8.1 det-only（office）

逐条候选打印（`class_id` / `class_name` / `conf` / `bbox=[x1,y1,x2,y2]`（原图像素）/ `veto_reason=not_applicable_det_only` / `priority=not_applicable` / `anchor`）与帧级打印（`nc` / `anchors` / 尺度数 / 候选数以及 NMS 参数）默认随日志门关闭（§7.4）；门开后按上述字段打印，关闭时候选总数与口径见退出 `[V3 det-only] 汇总` 行。`--out` 的 JSON（**tests 目标**）同时含 `det_only`、`not_applicable_steps`、`priority=null`（见 §5、§13）。

### 8.2 多任务

使用 T6 的 `FrameDocument` / `Record`（include/AI/neural_network/v3/run/processors/postprocess_types.h:97 / :166），逐条记录打印（`class_id` / `class_name` / `conf` / `priority` / `vision_pass` / `veto_reason` / `kp_slot` / `temporal_frames_seen` / `risk_flag`）与帧级打印（`n_records / n_targets / n_vision_pass / n_vetoed / n_crop_records`）默认随日志门关闭（§7.4）；帧级计数累计进退出 `[V3 multitask] 汇总` 行。`--out` 落盘 `frame_<i>_candidates.json`（**tests 目标**，`frame_document_to_json`）。

## 9. 多任务形态：demo 由 plan 推导，合成用例在 tests

- **推导**（examples/yolov8_demo/run_yolov8.cpp:2424 `v3_derive_post_shape`）：IR `tasks[]` 含 `kpt` 任务 / plan 暴露 IR pose 事实（`plan.pose_facts`，见 §3 第 2 条）/ 图输出 ≥2 任一成立 ⇒ 多任务七步管线；否则单任务 det-only。head spec 有两条来源：**带 `--task`** ⇒ 由 IR task 的 `head_spec` 重建（物种槽位，逐值口径不变）；**不带 `--task` 但有 pose 事实** ⇒ 由 `head_spec_from_pose` 按 `kpt_channels`/`kpt_shape`/`head_node` 构造通用 spec（`num_classes` 取运行时 det 输出的 `merged.nc`），`class_species` 全 0、每类都看到全部 K 个点（见 §9.1）。推导成功后的通用七步入口见 examples/yolov8_demo/run_yolov8.cpp:2462（`v3_run_multitask_derived`），它**不落盘**。
- **T5 nc=4 合成用例（无真实权重）已迁到 tests**：`test_v3_acceptance --multitask`（tests/ai/neural_network/v3/test_v3_acceptance.cpp:350 `make_multitask_ir`、tests/ai/neural_network/v3/test_v3_acceptance.cpp:424 `multitask_task_json`、tests/ai/neural_network/v3/test_v3_acceptance.cpp:444 `fill_synthetic_weights`、tests/ai/neural_network/v3/test_v3_acceptance.cpp:574 `run_multitask_postprocess`）——stem + p3/p4/p5 + detect_head + 1×1 kpt 分支（det/kpt 共享 backbone，节点只实例化一次），4 类真 schema 草种表注入，kpt 通道派生为 9，走完整七步后处理并打印时序计数。**真实 pose 的 E2E / 原生 A 案 / 台账用例在 `test_pose_e2e`（进 ctest），见 [acceptance.md](./acceptance.md) §10。**

★ **不假装真实精度**：合成 IR + 合成权重只证明「编译→执行→后处理→结构化输出」链路可运行；不产生任何精度/安全结论。demo 侧不保留合成资产用例（用户 2026-11-21 裁定：测试职能迁 tests）。

### 9.1 pose 模型接入（T13：IR pose 事实 ⇒ 通用 spec）

**适用条件**：IR 里有 pose 事实——graph 上有带 `kpt` 输出的 `pose_head` 节点（`kpt_channels=3K>0`，demo 实测 `kpt_channels=9`、`kpt_shape=[3,3]`、`head=n37`），detector 段能给出 `detect_head`。这类资产（如 `res/models/yolov8n-pose-关键点-框选`）**不再需要 `--task`**：T13 之前无 `--task` 会在解码前以 `V3P1001`（`raw.kpt_channels=9` vs `head.kpt_channels=0`）早退、日志表现为静默零框；T13 起启动期由事实构造**通用 spec**，按多任务七步管线正常出框出点。（§14.3 第 5 条、§14.5 记的「无 `--task` 即 `V3P1001` 早退」是 T13 采样时点的读数条件，引用计时数据时须按时间点区分。）

| 用法 | head spec 来源 | 结果 |
|---|---|---|
| **通用（无 `--task`）** | `head_spec_from_pose`：`num_classes` = 运行时 det 输出 `merged.nc`、`kpt_channels=9`、每类 3 点、`class_species` 全 0（每类都看到全部 3 个点） | 出框 + 出点；记录层每条**只带点 0** |
| **物种槽位（带 `--task`）** | IR task 的 `head_spec`（如 `class_species=[0,1,2,3]` ⇒ class1↔点0、class2↔点1、class3↔点2） | 出框 + 出点，**逐值口径与 T7 台账一致**（未变） |

**能出什么**：框走 det 段（`nms → class_gather → box_gate`），点给出 2D 坐标 + 单值 `kp_conf`。启动时打印一次构造自证：

```
[V3] 通用 pose spec: spec 来源=通用（由 IR pose 事实构造，nc 取自运行时 det 输出 merged.nc=4）、head=n37、
     kpt_channels=9、kpt_shape=[3, 3]、每类关键点数=3 ⇒ 按多任务七步管线执行
```

**必须知道的局限（T13 口径，不是故障）**：

1. **记录层只带点 0**：结构化记录是既有**单点 `Record` 契约**（`kp` 为 `optional<array<double,2>>`、`kp_conf` 单值），一条记录装不下 K 个点；多点 Record 不在本批。
2. **槽位≠0 的类别在通用口径下读到的是点 0**：通用 spec 下 class2 的「点」就是通道 0–2，而 `--task` 下 class2 的槽 1 是通道 3–5——**两者不是同一语义**，点位/`kp_conf` 不可横向比对。实测 class2（grass_b）：通用 `kp=[416.265152633,566.227548213]`、`kp_conf=0.000027897`，被 `low_kp_conf` **veto**；带 `--task` 为 `kp=[381.249660764,524.307405828]`、`kp_conf=0.999907613`。因此 `n_vetoed=4`（通用）vs `2`（`--task`）是通用口径的**必然结果**。
3. **要逐物种槽位/多点逐值语义必须给 `--task`**：通用口径只保证「点 0 的语义正确」（槽 0 类 `kp_conf=0.999986529`、坐标逐位不变）。
4. **通用 spec 不读配置**：类别数取运行时 `merged.nc`，不硬编码；`nc<=0` 属运行期不可恢复错误，直接中止（见下）。

**故障排查**：

| 现象 | 含义与处置 |
|---|---|
| 启动即 `[V3] IR pose 事实自相矛盾（启动期 fail-fast，不进入执行循环）: …` + 非零退出 | IR 的 `kpt_channels` 与 `3*kpt_shape[0]` 不一致（或 `kpt_shape` 缺失/非正）。资产问题，重新导出/修 IR；demo 不做静默降级 |
| 一次性 `WARN [V3 det-only] det 子集兜底：本次只解框、关键点被结构性丢弃 …` | `raw.kpt_channels>0` 但 head spec 无 kpt 通道 ⇒ 用结构子集视图只解 det 段（kpt 段整体丢弃，不是阈值过滤）；一次运行只提示一次 |
| `V3P1001` | 解码前静态自检失败（nc / kpt_channels / anchors / letterbox_ratio / image_hw / 输出尺寸 / 非有限值）。只在解码入口确实被调用时出现；无 `--task` 的 pose 图**不再**因「head 无 kpt 通道」触发 |
| `[V3] 通用 pose spec 不可构造（运行期不可恢复 ⇒ 中止本次运行）: …` + `[V3] 本次运行已中止 …` | `nc<=0` 等运行期不可恢复错误：只打一次，随后非零退出，后续帧不再刷日志 |

> **运维提示（GATE4 波动）**：位级四门里的 `test_parallel_inference`（V1 同步 vs V2 continuation 的逐位断言）在高负载 / 并行重建窗口下**偶发不稳**（同一 exe 连跑即恢复 15/15、`max_abs_diff=0.000`）。跑四门前先确保**没有并行重型构建**在跑。这是既有断言的脆弱性（挂账 P2），不是本页链路的故障。

**验证命令**（交付 exe，`--frames 3`；臂1/臂2 证据见 `build/t14_pose_evidence/t13/t13c_demo_arms.log`，臂3 office 见 `build/t14_pose_evidence/t13/qa_final/qa_final_arm3_office.log`）：

```powershell
# 臂1：无 --task ⇒ 通用 spec，出框 + 出点（plan_hash=105b9b343de0834a、校验和 0x13011407581550764724、n_vetoed=4）
.\build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --model yolov8n-pose-关键点-框选 `
  --image build/t14_pose_evidence/input_C_real_20240315192826.png `
  --npy-input build/t14_pose_evidence/input_letterbox_C_real.npy --frames 3

# 臂2：带 --task ⇒ 物种槽位，逐值不变（plan_hash=9e52df37f3bf0049、n_vetoed=2）
.\build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --model yolov8n-pose-关键点-框选 `
  --image build/t14_pose_evidence/input_C_real_20240315192826.png `
  --npy-input build/t14_pose_evidence/input_letterbox_C_real.npy `
  --task build/t14_pose_evidence/t6_pose_task.json --frames 3

# 臂3：office det-only 回归（无 kpt 任务、plan 无 pose 事实 ⇒ 仍走单任务，plan_hash=994217e5d4df800d；T9 前 3438dcde6ccf0240）
.\build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --model yolov8n-office `
  --image build/t14_pose_evidence/input_C_real_20240315192826.png --frames 3
```

## 10. 复现与自检

- **确定性输入**：合成输入用整数线性同余（不依赖 `rand`/时间/硬件），同参数两次运行逐字节一致；
- **输出校验和**：校验和始终计算并累计；逐帧打印（各输出张量形状 + FNV-1a 校验和，仅取证用途）随日志门默认关闭，退出打 `[V3] 校验和汇总` 行（样本数、最近值、与台账基线一致数，见 §7.4）；
- **编译预算 = 运行期池核心线程数**：`v3_demo_thread_budget`（本机 32）⇒ `bitmap_version`/`plan_hash` **同机同池配置下**可复现；**不同池配置/不同机器会得到不同 `plan_hash`**（这是口径变更的代价，台账以 tests `--threads 4` 的 `f8efbc7059e7284a`（T9 起；T9 前 `041c8bda42cf7007`）为跨机对照）；
- **CPU 定锚**：`--v3 --model yolov8n-office --frames 3` ⇒ `plan_hash=994217e5d4df800d`（budget=32 实测，T9 起；T9 前 `3438dcde6ccf0240`）、每帧校验和 **`0x12695833469466058055`**（ONNX / 合成输入；T9 起，T9 前 `0x15335827622202720576`；T9 实跑 3 帧同值、`与台账基线一致=3/3`）；退出汇总行给 `与台账基线一致=N/N`（逐帧的 `帧校验和 vs 台账基线 …: 一致=是` 行随日志门）；tests `--threads 4` 的台账 `plan_hash=f8efbc7059e7284a`（T9 起）仍由该目标断言；
- **实测（2026-11-21 本机，干净窗 `build/qa_perf_budget32/`）**：demo `--frames 1` 单帧 3.05–3.20 s（4 次）；`--frames 3` p50 3.59–3.65 s / p95 4.02–4.10 s（3 帧在途，吞吐更高）。同一 tests 目标的 `--threads 4` vs `--threads 32` 单帧 ≈3.16 s vs ≈3.06 s（≈1.03×，2 帧差值法口径）⇒ **把 budget 从 4 提到 32 对单帧耗时几乎无影响**，瓶颈不在列块并行上限；详见收口记录；
- **在途形态**：`--frames N` 的**有限帧模式**逐帧同步执行（`N` 帧全部交付，实测 5/5、校验和 15/15）；**相机实时**才走异步管道——CPU 臂是「最新待执行帧单槽 + worker 执行」、GPU 臂是队列深度 3（见 §3.1）。以退出的 `[V3 stats] CPU 实时异步泵: 相机帧(显示循环)=… 实际执行提交=…` 终态行与 GPU 臂的终态在途统计行为证（周期行随日志门默认关）；
- **两次运行**：同命令跑两次，比较退出的 `[V3] 校验和汇总` 行与 `[V3 stats]` 行（逐帧 `[V3] seq=… 校验和=` 行随日志门，开后可逐帧比对）。

自检命令（本机 `build/` 已有配置）：

```
# ① CPU 定锚（3 帧在途 + 台账校验和）
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --model yolov8n-office --frames 3

# ② JSON 旧版兼容（入口自动判定 json；旧资产目录名 yolov8n-office-old）
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --model yolov8n-office-old --frames 1

# ③ 真实图片（中文/宽路径可用）
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --image "<图片路径>" --frames 1

# ④ 相机实时显示（真实相机 + ESC 退出）
"2","9","3","0","1" | & build\bin\Release\yolov8_demo\run_yolov8.exe

# ⑤ DX12 设备/精度（菜单；CLI 保持无设备开关）
"2","9","3","6","3","7","2","0","1","0" | & build\bin\Release\yolov8_demo\run_yolov8.exe
```

无人值守验收（测试职能，见 §13；`EXCLUDE_FROM_ALL`，需定向构建）：

```
build\tests\Release\neural_network\test_v3_acceptance.exe --entry onnx --threads 4
build\tests\Release\neural_network\test_v3_acceptance.exe --entry json
build\tests\Release\neural_network\test_v3_acceptance.exe --multitask --frames 3 --out build\d1v3_logs\out_mt
build\tests\Release\neural_network\test_v3_acceptance.exe --device dx12 [--fp16]
```

★ 合成输入是确定性噪声，det-only 候选数在缺省 `--conf 0.25` 下为 **0**（空集证据，不是解码失效）；要看非空候选请用 `--image` 真实图片（office 是 COCO 80 类，对杂草域图片的类别/置信度无业务含义，仍只作运行实况）。

### 10.1 日志数字格式与参数解析边界（挂账第 9 项零散文案，T8 落实）

> 这两条都是**历史格式 / 解析容忍度**的登记：只说明、不改代码（改了会动既有日志口径与断言比对）。

**① 日志里的 `0x` + 十进制是历史格式（不是十六进制）**

| 项 | 说明 |
|---|---|
| 成因 | demo 的校验和用 message/fmt 的 `{:016x}` 打印——该格式串里的 `x` **不被 fmt 解析成十六进制类型符**，实际按**十进制**输出数字，再在前面带一个历史遗留的 `0x` 前缀 |
| 读法 | `0x12695833469466058055`（T9 起；T9 前 `0x15335827622202720576`）的**十进制真值就是** `12695833469466058055`（T9 前 `15335827622202720576`）；比较时一律用十进制真值 |
| 对照 | tests 入口用 printf `%016llx` 打印的才是**真十六进制**：ONNX 档 **`0x12695833469466058055` 按十进制输出**（tests 的 ONNX 校验和走 `std::printf("%llu")` 十进制），JSON 档 `0xe388b97b1fb495b4` = `16395558381906335156`（T9 起；T9 前 `0x850188d44681d62d` = `9584091927318484525`）（同一 uint64 的两种进制写法，不是不同臂的不同值） |
| 风险 | 直接读原始日志会把它误读成十六进制字面量（`0x12695833469466058055` 也不是合法的 64 位十六进制字面量）；跨工具比对必须先按十进制换算 |
| 落点 | 本页 §3 实测行、§10 CPU 定锚、§13 验收断言 2/4 已逐处注明；**不改日志格式本身**（超出 T8 范围） |

**② `--frames` / `--conf` 的取值边界（前导空白与十六进制浮点）**

| 边界 | 实际行为（入口 `parse_v3_args`，见下表逐行锚点） |
|---|---|
| 前导空白白名单 | `--frames` 与 `--conf` 只显式拒绝 ` `、`\t`、`\r`、`\n` 四种前导空白（`parse_v3_args`，examples/yolov8_demo/run_yolov8.cpp:4228 / examples/yolov8_demo/run_yolov8.cpp:4237）；**VT（`\v`，0x0B）与 FF（`\f`，0x0C）不在白名单** |
| VT/FF 前导空白的后果 | 值以 `\v`/`\f` 开头时会落进 `strtol`/`strtod`——它们把 VT/FF 当空白吃掉后仍能**整串消费成功** ⇒ 该取值被**容忍接受**（如 `--frames "\v3"` 等价于 `3`），与前导空格被显式拒绝的行为**不一致** |
| 整串消费 | `--frames` 走 `strtol(base=10)`、`--conf` 走 `strtod`；要求 `end == v + strlen(v)`（无尾随垃圾）且区间合规（frames 1..1000000 整数；conf 0..1），否则 `usage_error`（退出码 2） |
| 十六进制浮点边界 | `--conf` 走 `strtod` ⇒ **C99 十六进制浮点字面量会被接受**（如 `0x0.8p0` = 0.5、`0x1p-1` = 0.5），只要整串被消费且落在 [0,1]；十进制科学计数（`1e-1`）同理。`--frames` 是 `strtol` 十进制 ⇒ `0x10` 只解析出 `0`、尾随 `x10` 未消费 ⇒ 拒绝 |
| NaN / inf | `strtod` 能解析 `nan`/`inf`，但区间比较为假 ⇒ 一律拒绝 |
| 口径 | **历史解析容忍度，只登记不改**（改前导空白白名单或改用 `from_chars` 会改变既有 CLI 行为与退出码口径，需另立裁定） |

## 11. 范围边界与残余

**本轮做了**：V3 分支接真实相机 + 实时显示 + 3 帧在途（CPU 臂 `Session{3,latest}`、GPU 臂队列 3 串行执行）；配置面删回 9 项（V3 零新增）；入口自动判定、后处理形态推导、编译预算 = 运行期池核心线程数、无落盘；测试职能迁到 `tests/ai/neural_network/v3/test_v3_acceptance.cpp`（target `test_v3_acceptance`）。

**未做 / 残余（不掩盖）**：

1. **GPU 臂执行 inflight=1**：T10.3 单帧 GPU 执行器（`gpu_output_cache_` 不可当帧数据）⇒ 3 帧在途只在**流水线级**（队列深度 3），执行串行。每帧 GPU 槽/算子实例克隆超出 T10 范围，登记为后续项（方案 §10）。
2. **demo 无结构化落盘**：候选只打印/画框；落盘在 tests 的 `--out`。若后续需要 demo 落盘，需用户重新裁定（本轮明确「实时相机无落盘需求」）。
3. **真实多任务资产已接入（T6/T7 更新）**：`merge_det_kpt` 的 3D 已解码路径 + 4 步裁剪链已接真实魔改 pose 资产（本页 §6、[postprocess.md](./postprocess.md) §13）；**T2 修复轮起** pose 训练产物 ONNX 导出与 v3 前端回读闭环已有库侧测试（`test_pose_head_export`），demo 对导出件的实跑与导出布局独立复核仍待 A 段最终质量轮补证；demo 的「多任务」分支靠 plan 推导触达（§9）：**带 `--task`** 按物种槽位解码、逐值口径不变；**不带 `--task`** 时由 IR pose 事实构造通用 spec（每类 3 点、`class_species` 全 0）**正常出框出点**，但记录层受单点 `Record` 契约限制每条只带点 0，槽位≠0 的类别在通用口径下读点 0、可能被 `low_kp_conf` veto（`n_vetoed` 4 vs 2 是这一口径的必然结果，不是故障）；需要多物种/多点逐值语义**必须提供 `--task`**（§9.1）。原生 17 点官方资产仍缺失（fixture 口径见 [acceptance.md](./acceptance.md) §10.3）。
4. **JSON 前端非主路径**：仅用于旧资产兼容，不能承载新能力。
5. **demo 数字不参与对拍**：本页任何数字都不作为 V1/V2/V3 性能结论。
6. **资产缺失即报错/77**：office ONNX、旧 JSON+ONNX 缺失时 demo 明确报错退出（不静默）；测试侧沿用 77 跳过口径。
7. **DX12 + fp16 下 `detect_head` 节点回退 CPU**：实测 #36 `detect_head` 在 fp16 档失败并回退（原因 `gpu_failure: … ConvBnSiLU GPU 回退缺少 CPU 输入（推理态）`），demo 按「逐节点回退 + 打印确定性原因」处理，不崩、不整帧失败；这是库侧 GPU 算子行为，本轮**未改**。fp32 档 37/37 节点走 GPU、回退 0。
8. **设备初始化是进程级单例**：同进程先以 RHI-OpenGL 跑过 V1/V2 再切 V3+DX12，V3 会看到 GL 后端 ⇒ 按「未进 GPU 计划」回退 CPU 并打印原因；要得到 DX12 设备自证请在新进程里直接选 V3+DX12。
9. **CLI 无设备/精度参数**：`--v3` 恒 CPU（DX12/fp16 走菜单或 tests）。若后续要给批处理加开关，需另行裁定 CLI 形态。
10. **demo 实时模式的背压/丢帧计数**：相机帧率（~25–30 fps）远高于 CPU V3 单帧耗时，绝大多数采集帧**不会被执行**——T6 前的同步形态表现为 `submit_rejected` 单调增（背压拒收），T6 后的异步泵表现为 `待帧被顶掉(丢最旧)` 单调增、`结果覆盖丢弃` 视主线程取走速度而定。两种都是「不阻塞显示」的必然代价，**不是缺陷**；日志只对首次若干次告警，避免刷屏。**它们的量级不能当性能读数**（要看 `帧耗时 p50` 与 `显示循环`）。
11. **CPU 实时臂的框滞后 ≈ 1 帧推理耗时（T6 如实登记）**：异步显示 ⇒ 画面上是「**最新相机帧** + **最近一次完成结果的框**」，最大滞后约 1 帧推理耗时（本机 0.39–0.65 s），快速运动场景会看到框偏。**未做同帧叠加**（需 worker 回传该帧原图，每帧多一次 BGR 拷贝）；V3 无运动补偿（与既定口径一致，不新增）。另：主线程每帧做 letterbox（~4.9 MB 像素变换），实测 25–30 fps 可承受，更高分辨率/帧率相机会抬高主线程开销。

## 12. 锚点与用例索引

- 代码锚点：见各节 file:line（run_yolov8.cpp 的 V3 段、tests 目标、CMake 追加、库公共头）；
- 配置面：examples/yolov8_demo/run_yolov8.cpp:547（`config_menu`，9 项）；
- V3 入口与装配：examples/yolov8_demo/run_yolov8.cpp:3144（`run_v3_demo`）、examples/yolov8_demo/run_yolov8.cpp:1916（`V3DemoOptions`）；
- 推导/后处理：examples/yolov8_demo/run_yolov8.cpp:2424（`v3_derive_post_shape`）、examples/yolov8_demo/run_yolov8.cpp:2309（`v3_decode_det_only`）、examples/yolov8_demo/run_yolov8.cpp:2462（`v3_run_multitask_derived`）；
- 在途与显示：examples/yolov8_demo/run_yolov8.cpp:2866（`V3GpuPipe`）、examples/yolov8_demo/run_yolov8.cpp:2815（`v3_draw_overlay`）、examples/yolov8_demo/run_yolov8.cpp:2664（`v3_print_pipeline_stats`）；
- 测试目标：tests/ai/neural_network/v3/test_v3_acceptance.cpp:1576（`main`）、tests/ai/neural_network/CMakeLists.txt:2867（`NAME test_v3_acceptance` 目标声明）；
- 质量门回核：`check_anchors.ps1 -Md docs\开发手册\ai\neural_network\v3\demo.md`（与 postprocess.md 各跑一次）。

## 13. tests 目标 test_v3_acceptance（迁出的测试职能）

**用途**：承接 D1-v3 从 demo 迁出的全部测试职能——显式入口、线程预算、结构化落盘、逐节点 CPU 参考对拍、T5 合成多任务用例——作为**无人值守验收**（非 0 退出即 FAIL，逐条打印 `[ACCEPT] PASS|FAIL`）。

**形态**：独立 `main`、**不进 ctest**（无 `add_test`）、**不进默认构建**（`EXCLUDE_FROM_ALL`，无新增 `-D`/option），与 `t10_gpu_probe` 同一风格；链接配方照抄探针（DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12 + `if(TARGET mylib_rhi_vulkan)` + `SOURCE_DIR` + `/bigobj`）。CMake 见 tests/ai/neural_network/CMakeLists.txt:2866。

| 开关 | 语义 |
|---|---|
| `--entry onnx\|json\|multitask` | 入口（缺省 onnx；json 缺省模型 `yolov8n-office-old`；multitask = T5 nc=4 合成 IR） |
| `--model <名>` | `res/models/` 目录名（缺省 onnx=yolov8n-office、json=yolov8n-office-old） |
| `--image <路径>` | 真实图片（宽路径读字节 + `imdecode`） |
| `--frames N` | 总帧数（缺省 3；顺序执行，demo 侧的 3 帧在途另由 demo 验） |
| `--threads N` | 编译线程预算（缺省 4；进 bitmap_version/plan_hash） |
| `--conf X` | det-only NMS 置信度门（缺省 0.25） |
| `--out <目录>` | 结构化候选 JSON 落盘（det-only → `frame_<i>_det_only_candidates.json`；多任务 → `frame_<i>_candidates.json`） |
| `--device cpu\|dx12` | 执行设备（dx12 无设备 ⇒ `[SKIP]` + 退出码 77） |
| `--fp16` | DX12 fp16 存储轨（track A） |
| `--pose` | **T7**：pose 入口——由 **IR 图上事实**自动派生 task JSON（detect_head/pose_head 节点名、输出 value、nc/reg_max/branch_depth/strides），不硬编码分类数/关键点数；pose 分支接 **4 步裁剪链**（tests/ai/neural_network/v3/test_v3_acceptance.cpp:1364） |
| `--task <json>` | **T7**：显式给任务/草种表配置（UTF-8 JSON）；缺省不给 ⇒ 不 attach（tests/ai/neural_network/v3/test_v3_acceptance.cpp:1365） |
| `--model` 中文目录 | **T7**：`--model` 支持目录名/路径（UTF-8/ANSI 双候选）；Windows 下 `main` 改 `wmain` 重解析宽字符命令行，解决中文模型目录在 ANSI 代码页下 path 转换抛异常（tests/ai/neural_network/v3/test_v3_acceptance.cpp:1557） |
| `--help` | 用法 |

**验收断言（D1-v3 台账，改动即口径破了）**：

1. **注册表组合与旧 demo 完全一致**（`ensure_built_in_registered` + `v3c::ensure_builtin_registered` + `v3r::ensure_builtin_onnx_rules` + `v3r::ensure_builtin_fusion_rules`（**T9 起**）+ `v3pp::ensure_builtin_processors`）⇒ ONNX office + `--threads 4` 的 `plan_hash` == **`f8efbc7059e7284a`**（T9 起；T9 前 `041c8bda42cf7007`）。
2. **CPU 单帧合成输入的帧校验和 == `0x12695833469466058055`**（十进制真值 `12695833469466058055`，T9 起；T9 前 `0x15335827622202720576` / `15335827622202720576`；日志里 `0x` 前缀是历史写法——message/fmt 的 `{:016x}` 不解析 x 类型符、按十进制输出，比较用十进制真值）。（T11-D：c2f 的 conv+bn+silu 三算子融合为单 pass 后**重定基线**，旧值 9427604722699381522 作废；数值变化用户 2026-12-05 11:03 已授权。T9：CBS 融合缺省开后**再重定一次**，旧值 15335827622202720576 作废，用户已授权。）
3. **`--device dx12`**：设备自证（adapter/feature_level/fp16/compute_queue/ssbo/vram）+ 后端计划（`gpu_nodes/cpu_nodes/multi_nodes`）+ 逐节点 CPU 参考对拍（`compare_per_node=true`，打印 `max_abs`/良态 ULP）+ 回退计数与逐条原因；**fp32 门 `max_abs ≤ 1e-4`**，fp16 链级 `max_abs` **只作诊断不设门**（方案 §1 G2）；无 DX12 机器 ⇒ `[SKIP]` + 77。
4. **JSON 旧版入口跑通并打印其 `plan_hash`**：实测 `f8efbc7059e7284a`（T9 起；T9 前 `041c8bda42cf7007`）（与 ONNX 同 IR ⇒ 同值），JSON 权重包的帧校验和 `0xe388b97b1fb495b4`（tests 用 printf `%016llx` 的十六进制写法；十进制真值 `16395558381906335156`，T9 起；T9 前 `0x850188d44681d62d` = `9584091927318484525`；与 ONNX 导出权重不同值；demo 真权重入口日志同值写作 `0x16395558381906335156`，是十进制写法，见 §3 实测）。

**D1-v3 实测（2026-11-21 本机；日志 `build/d1v3_logs/`）**：

| 命令 | 结果 |
|---|---|
| `--entry onnx --threads 4 --frames 1` | `ALL PASSED failures=0`；`plan_hash=f8efbc7059e7284a`（T9 起；T9 前 `041c8bda42cf7007`）、`frame=0 校验和=12695833469466058055 期望=12695833469466058055`（T9 起；T9 前 `15335827622202720576`）、det-only 候选 0 |
| `--entry json --frames 1` | `ALL PASSED failures=0`；`json_plan_hash_recorded: plan_hash=f8efbc7059e7284a`（T9 起）、帧校验和 `0xe388b97b1fb495b4`（T9 起；T9 前 `0x850188d44681d62d`） |
| `--multitask --frames 3` | `ALL PASSED failures=0`；2 输出（`[52224x]` + `[1x9x16x16x]`）、`n_records=154`、时序 `frames_advanced=3 tracks_created=131 tracks_matched=220` |
| `--device dx12 --frames 1` | `ALL PASSED failures=0`；`adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1 compute_queue=1`；`gpu_nodes=37 cpu_nodes=0 multi_nodes=5`；`max_abs=4.959e-05 门=fp32 1.0e-04`、良态 ULP 最差 2848（只诊断） |
| `--device dx12 --fp16 --frames 1` | `ALL PASSED failures=0`；`fp16_nodes=37 fp16_native=7`；**T6 起零回退**：`gpu_nodes=37/37 cpu_nodes=0 fallback_total=0`，`detect_head` **不再**回退（旧「#36 `detect_head` 回退 / `ConvBnSiLU GPU 回退缺少 CPU 输入`」与 `max_abs=3.708e-01` 是 **cbs 无 fp16 存储核时**的读数，**已作废**；该断言只在「有回退」分支生效）；fp16 链级 `max_abs` 仍**只作诊断**、不当门 |
| `--entry onnx --out build\d1v3_logs\out_onnx` | 写出 `frame_0_det_only_candidates.json`（345 B，含 `det_only=true` / `not_applicable_steps`） |
| `--pose --frames 1` / `--pose --frames 3`（**T7**） | `ALL PASSED failures=0`；`plan_hash=4cd7338e233d2fb5`（attach + threads 4 口径）；1f `records=2 targets=2 vision_pass=2`、3f frame0 `targets=0 temporal_unstable` / frame1/2 `=2`；trace 精确 4 步 |
| `--model <中文 pose 目录> --pose --frames 1`（**T7**） | `ALL PASSED failures=0`（`wmain` UTF-8 argv 生效，中文目录名可用） |
| `--multitask --device dx12 --frames 1`（**T7**） | `ALL PASSED failures=0`（`max_abs=1.192e-07`，解除 `--multitask` 与 `--device dx12` 互斥后同一后处理） |

> **pose 的端到端真实帧数字不在本目标**：`test_v3_acceptance` 的 pose 分支用既有确定性合成输入（⇒ `records=0`），只证明入口/链路口径可用；真实帧数字与 5 值台账在 **`test_pose_e2e`**（ctest），见 [acceptance.md](./acceptance.md) §10。

★ 退出码：0 = 全 PASS、1 = 有 FAIL、77 = 资产缺失/无 DX12（skip 不是通过）。

## 14. 端到端计时（可选编译期开关）

**定位**：T12 增加的**画像工具**，不是交付功能。缺省关闭；交付 target 不定义宏，二进制内不含计时字符串。本节只讲怎么开、怎么读、哪些不能比。完整数据、位级证据与采样时刻见 `build/t14_pose_evidence/t12/REPORT_T12.md`。

### 14.1 开关、target 与输出

| 项 | 值 |
|---|---|
| 宏 | `MYLIB_V3_E2E_PROFILE`，定义在 `include/debug/e2e_profile.hpp`，**缺省 0**（未定义即关闭） |
| 打开方式 | 只在实验 target 的编译定义里置 1；不要在交付 target 或全局 `CMAKE_CXX_FLAGS` 里开 |
| 实验 target | `run_yolov8_e2e`（`examples/yolov8_demo/CMakeLists.txt`），`EXCLUDE_FROM_ALL`，不进默认构建 |
| 交付 target | `run_yolov8` **零定义**：工程文件 0 处、exe 内 12 个计时 token 0 命中；符号文本行数与 `E8/E9/0F84/0F85` 计数相同、`EB` +1（局部重排），**非逐字节相同** |
| 输出 | CSV；路径由环境变量 `MYLIB_V3_E2E_PROFILE_CSV` 指定（宽字符路径）；未设置则默认落当前工作目录 `v3_e2e_profile.csv`（首条记录时惰性打开，失败静默） |

```bat
:: 构建前确认没有 msbuild/cl/link 在跑；不要加 --clean-first
cmake --build build --config Release --target run_yolov8_e2e --parallel 1

set MYLIB_V3_E2E_PROFILE_CSV=E:\文档\work_space\C++\My_lib\build\t14_pose_evidence\t12\sampling\pose_w1.csv
```

### 14.2 CSV 列

```text
frame,segment,wall_us,thread_hint
```

| 列 | 含义 |
|---|---|
| `frame` | 0 起的帧号 |
| `segment` | `letterbox` / `post_total` / `decode_nms` / `det_decode` / `merge_raw` / `pose_crop`（`executor` 不写 CSV，见下） |
| `wall_us` | 墙钟微秒（`steady_clock`），不是 CPU 时间 |
| `thread_hint` | 采样线程提示，仅诊断，**不证明真实执行线程** |

> **`executor` 不在 CSV 里**：执行器 submit→done 的耗时取 demo 退出时的统计行 `帧耗时 p50=…ms`（`[V3 stats]`，不含 letterbox 与后处理）。端到端 = 该 `帧耗时 p50` + `letterbox` + `post_total` 三段；CSV 只记录 letterbox 与后处理各段。头文件注释亦如此约定（`include/debug/e2e_profile.hpp` 的段名清单无 `executor`）。

### 14.3 口径注意（读之前先看）

1. **帧 0 的 letterbox 是一次性路径**（每窗 n=1）：单列，不当稳态成本；表里它的“占比”只是名义值。
2. **`post_total` 是父段**：`decode_nms ⊂ det_decode ⊂ post_total`，`merge_raw`/`pose_crop ⊂ post_total`。可加的只有 `executor（帧耗时 p50） + letterbox + post_total`；把子项再加一遍会重复计算。
3. **overlay/画框不计**：计时只覆盖 letterbox、executor、内建后处理；显示循环与画框在 demo 主线程，未写入 CSV。
4. **p50/p90 口径**：p50 = 中位数（n 为偶数取中间两值平均）；p90 = 最近秩 `ceil(0.9n)`。三窗占比取“逐窗比值的中位”，与“中位之比”可能差 0.1–0.5 pp，属口径差异。
5. **`--task` 影响可测粒度**：pose 资产不给 `--task` 时在解码前以 `V3P1001` 早退，不会产生 `decode_nms`；NMS 计入 `pose_crop` 的第一步。

### 14.4 噪声纪律

- 采样窗口必须记录时刻与负载；与并行构建/其他重负载重叠时，**绝对毫秒只能当量级参考**。
- **不可跨轮比单个值**：同一段在不同轮的 p50 差可能混入争用、频率与缓存状态；只报中位 + 极差%（`(max−min)/median`），并保留逐窗 p50/p90。
- **“约 2 倍差”未证实**：仅有时间重叠证据不能归因整机争用；需要绝对基线时，应在无并行构建的干净窗口重采 3 窗。
- 2026-12-05 15:14 那次采样的量级参考：office 端到端 **647.85 ms/帧** = executor 88.26% + letterbox 0.33% + post_total 11.40%（99.99%），post_total 内 decode/NMS 占 81.7%；pose 的 post_total 只占 executor 口径 **1.93%**。这只说明“时间主要在 executor”，不构成提速结论。

### 14.5 已知不可测项

| 项 | 原因 |
|---|---|
| pose 的 `decode_nms` 粒度 | pose 资产不带 `--task` 时 `V3P1001`（`raw.kpt_channels=9` vs `head.kpt_channels=0`）在解码前早退；NMS 计入 `pose_crop` |
| `det_e2e.csv` 的 `det_decode` | 39–71 µs 是同一失败路径的耗时，不是真实解码成本，勿引用 |
| GPU（DX12）与真实相机实时链路 | 本轮只覆盖 CPU V3 CLI 的两条 office/pose 离线入口 |
| 显示/画框、采集与背压 | 不在计时段内；相关计数见 §7.1、§11 第 10 条 |

### 14.6 两条链路的最小命令

```bat
:: pose：20 帧（需要 --task 才有 pose 后处理）
build\bin\Release\yolov8_demo\run_yolov8_e2e.exe --v3 ^
  --model yolov8n-pose-关键点-框选 ^
  --image build\t14_pose_evidence\input_C_real_20240315192826.png ^
  --npy-input build\t14_pose_evidence\input_letterbox_C_real.npy ^
  --task build\t14_pose_evidence\t6_pose_task.json --frames 20

:: office det-only：10 帧（不给 --task）
build\bin\Release\yolov8_demo\run_yolov8_e2e.exe --v3 ^
  --model yolov8n-office ^
  --image build\t14_pose_evidence\input_C_real_20240315192826.png ^
  --npy-input build\t14_pose_evidence\input_letterbox_C_real.npy --frames 10
```

> 本节的开关与 target 不改变 §11 的交付边界：`run_yolov8` 仍是唯一交付产物，`run_yolov8_e2e` 只是实验工具。

## 15. model 交付程序的训练引擎 v1|v3（T5-B）

> 模块文件：examples/model/app_config.h（`DemoTrainEngine` / `TrainAppConfig::train_engine`）、examples/model/ui/train_config_menu.cpp（第 19 项）、examples/model/ui/train_menu.cpp（状态行）、examples/model/train/start_training.cpp（单一分发）、examples/model/train/train_v3.cpp（v3 训练体）、include/AI/neural_network/v3/train/trainer.h（`Trainer::save_onnx`）
> 交叉链接：[train.md](./train.md) §13（Trainer 装配/错误码）、[frontend_onnx.md](./frontend_onnx.md)（标准域导出）

**定位**：examples/model 是训练 + 推理的交付程序；T5-B 把训练引擎做成 **v1|v3 并排可选**，界面形制照抄推理界面的引擎选择（枚举 + 状态行 + 子菜单 + 单一路由分发），产物与加载路径贴 v3 原生（ONNX-only）。

| 引擎 | 实现 | 产物（`res/models/<name>/`） | 性质 |
|---|---|---|---|
| V1（缺省） | v1 B 栈 DAGTrainer（examples/model/train/start_training.cpp 的 `training_body_v1`） | `<name>_config.json` + `<name>.onnx` + `class_name.txt` | **冻结**，除 T3 的 class_name.txt 写出扩展外行为与输出逐字不变 |
| V3 | `v3::train::Trainer` + `Trainer::save_onnx`（examples/model/train/train_v3.cpp） | `<name>.onnx` + `class_name.txt`（**不写 `_config.json`**） | v3 新训练后端 |

**v1 训练冻结（唯一权威处）**

v1 训练（DAGTrainer 路径与三件套产物）自 T5-B 起**冻结**：它只作数据导出/功能基线，不再是性能门，也不接受顺手增强/修复。v1 分支的代码是原训练体**原样搬运**（仅函数名 `training_body` → `training_body_v1`，参数、语句顺序、日志文本零改动），`select`/`infer` 的 v1/v2 路径不受影响。任何要改 v1 训练语义的诉求都必须先经用户裁定，不得以「统一形制」为由改动。**T3 例外（用户裁定 C5/D3）**：按 T3 要求把 category 清单写出块替换为库侧 `class_entries_from_dataset` + `save_class_entries_file` 共用路径（含保护类/槽位/kpt_shape 的扩展格式；无关键点元数据仍写旧纯类名格式），v1 训练其余代码不变。

**界面接线（三处）**

1. **训练子菜单状态行**（examples/model/ui/train_menu.cpp）：在模型名/数据集之后追加 `| 训练引擎: V1|V3`。
2. **训练参数菜单第 19 项**（examples/model/ui/train_config_menu.cpp）：「训练引擎 (Train Engine)」，1..18 项的编号与语义不变；子菜单两项 `V1 DAGTrainer（冻结基线）` / `V3 训练后端（ONNX-only）` + `[返回]`，当前值带 `[已选]`，选中后 `LOG_INFO` 回显并写回 `app_cfg.train_engine`。
3. **单一路由分发**（examples/model/train/start_training.cpp）：`training_body()` 只看 `app_cfg.train_engine`——`V3` ⇒ `run_training_v3()`，其余 ⇒ `training_body_v1()`；菜单路径与 `--train` 命令行路径共用该分发。
4. **CLI / 配置文件暴露（T8-5）**：`--train ... --engine <v1|v3>` 与 `--config` 的 `train.engine`（键值校验 v1/v3，其余按参数错误拒绝）；缺省仍为 V1（冻结基线）。该项只把既有 `TrainAppConfig::train_engine` 从 TUI 暴露到命令行，既有命令缺省行为不变；`--run` 的 `--engine v1|v2|v3` 语义不变。
5. **T4（2026-12-26）pose 预设入口**：v1 训练引擎下选中含 pose_head 的预设/配置/预设名时，训练子菜单与配置菜单状态行显示「不支持（v1 不支持 pose，请用 v3）」并禁用「开始训练」，确认前与 CLI `--train` 在训练体分发前拒绝；v3 训练引擎继续可选并启动 pose 预设（T1 注册、T2 训练链），详见 §18。

**app 配置 → v3 TrainOptions 映射表**（train_v3.cpp）

| TrainAppConfig | v3 `TrainOptions` | 说明 |
|---|---|---|
| epochs | `epochs` | 同义 |
| batch_size | `batch_size` | 同义（逐样本前向，批只是优化器步长单位） |
| optimizer | `optimizer` | `sgd`/`adam`/`adamw` 同键 |
| learning_rate | `lr` | 起点取 `sample_scope_train_config()`（sample 口径默认 0.02），被本项覆盖 |
| weight_decay | `weight_decay` | 同义 |
| lr_scheduler_type | `lr_scheduler_type` | cosine/step/exponential/none |
| warmup_epochs / warmup_lr / final_lr | 同名字段 | 同义 |
| log_every / save_every | 同名字段 | 同义 |
| val_interval | `val_interval`（+ `evaluate_val = val_interval > 0`） | T5：库侧 `val_interval` 缺省 1（保留每 epoch 验证），model 侧缺省 10；`<=0` 关闭验证；仅 `(epoch+1)%val_interval==0` 的 1-based 轮次运行验证并计算/输出 `val_loss`；无 val 划分时 Trainer 自动跳过评估。`ArtifactsOptions.val_interval` 取同一字段门控验证图/best（见 [train.md](./train.md) §13.21） |
| checkpoint_dir | `checkpoint_dir` | 落 `res/models/<name>/`（与 v1 同址） |
| （无对应项） | `momentum` / `max_grad_norm` / `seed` | 沿用 TrainOptions 缺省（0.937 / 10.0 / 42），不另造 demo 开关 |
| gpu_backend | `device` | T8-5 起真映射：CPU（`None`）→ `CPU`；`DirectX12`（RHI-DX12）→ `RHI`（DX12 设备由 Trainer/TrainSession 建立，失败 V3TR1028 硬失败，不静默回退 CPU）；`OpenGL` → 启动训练前 `LOG_ERROR` 确定性拒绝（v3 训练只支持 CPU 与 DX12，不支持 OpenGL） |
| autocast | `autocast` | T13：真实映射（V3 不再静默忽略训练配置的混合精度项；库侧 `TrainOptions` 缺省仍 false）。CPU 下 no-op 告警；DX12 下路线 A（存储 fp16 + 计算 fp32，权重/优化器/BN 统计/loss 保持 fp32）。T13 实测 fp16 慢于 fp32（2.7–3.0×），收益待 T14 native half/快路 |
| loss_scale_init / loss_scale_growth_interval | 同名字段 | T13：新增 app 字段（缺省 0=库侧默认 65536/2000），真实透传到 v3 TrainOptions；无独立 UI/CLI 入口，默认 0 与 v1 同口径 |

**产物与落盘口径**

- 目录：`res/models/<model_name>/`；`class_name.txt` 与 v1 同口径，共用库侧 `class_entries_from_dataset` + `save_class_entries_file`：有关键点元数据的 DSWY 数据集写扩展条目格式（`#mylib-class-entries v1` + `#kpt_shape=K,3` + `protected`/`slot` 属性），其余数据集保持旧纯类名逐行格式（按 class id 升序）；格式定义与 T4 消费见 [models/class_entries.md](../models/class_entries.md)。DSWY 类别名取 `DswyDataset::meta().categories`（其 `class_names()` 为空的历史缺口已补齐）。
- `<name>.onnx`：结构取装配期同一份 IR（含 det 任务 head spec 与输入形状 `{1,3,img,img}`），权重取训练计划的算子表（只导前向节点）；导出走 T4 的标准域导出链路（`frontend::export_ir_to_onnx`，opset 13，自定义域计数 0；**T2 修复轮起支持面含 `pose_head`**，det+kpt 图导出为「检测出口 `Concat(dbox,cls)` + kpt 分支」两个图输出，见 [frontend_onnx.md](./frontend_onnx.md) §11.1），`input_dims` 按训练画布，`rule_set_version` / `bitmap_version` 取编译结果（导出端不编造）。
- **T2 落盘对齐（2026-12-18）起**，训练完成后的目录恰为 `class_name.txt` + `<name>.onnx` + `<name>_best.onnx` + `<name>_final.onnx` + `validation/epoch_N/val_epoch_N.png` + `visualization/`（loss/lr/pr/f1 曲线 csv+png、混淆矩阵、summary），写盘全部落在库侧 `v3::train::Artifacts`（demo 只做配置映射与目录定位），口径与取证见 [train.md](./train.md) §13.9.1。
- **不写 `_config.json`**（v3 弃用）；日志打印导出报告（nodes/initializers/elements/custom_nodes）与产物清单行。
- 「导出格式 (Export)」属于 v1 路径，v3 训练不消费；可视化相关项中 `vis_enabled` 接 `visualization/` 总开关、`val_interval > 0` 接验证图开关（与 v1 同门），逐曲线开关 v3 缺省全开、不消费；T5 起验证图/指标只在 `(epoch+1)%val_interval==0` 的验证轮触发，best 仅在验证轮用 `val_loss` 更新（非验证轮不以 `train_loss` 混比）。

**错误码**：`V3TR1027`（ONNX 产物导出失败；底层 `V3C*` 消息原样带在括号里，如写盘失败 `V3C1033`）；`V3TR1028`（设备建立失败：DX12 不可用/后端不是 directx12，详见 [train.md](./train.md) §13.7）。详见 [train.md](./train.md) §13.7。

**v3 训练设备（T8-5：放开 DX12）**

- **设备映射**（`examples/model/train/train_v3.cpp` 的 `resolve_train_device`）：
  - `GpuBackendType::None`（CPU）→ `compute_device::CPU`；
  - `GpuBackendType::DirectX12`（RHI-DX12）→ `compute_device::RHI`；`Trainer/TrainSession::set_device` 按 v1 训练体同款配方建立设备（`force_register_all` → `compute_context.initialize(directx12)` → 硬校验后端 == directx12）。失败返回 `V3TR1028`；`run_training_v3` 打印 `构造训练器失败: …（DX12 设备建立失败即终止，不静默回退 CPU）` 并返回，**不**改跑 CPU。
  - `GpuBackendType::OpenGL` → 训练开始前 `LOG_ERROR` 确定性拒绝：`v3 训练只支持 CPU 与 RHI-DX12，不支持 RHI-OpenGL；请改选 DX12 或 CPU（本次不启动训练）`，不初始化 GPU、不写产物。
- **GPU 强制逐样本档**：库侧 `V3TR1030` 明确拒绝 `device=RHI` 且批维栈化开启（`MYLIB_V3_TRAIN_BATCH` 缺省 1 / 非 "0"）的 `n>1` 批；`TrainSession::batch_enabled()` 每批读一次 env。`run_training_v3` 在 `device=RHI` 时用 RAII 临时把 `MYLIB_V3_TRAIN_BATCH` 置 `0`（退出时恢复原值，不影响同进程后续 v1 训练），并显式 `LOG_INFO`「GPU 训练仅支持逐样本节拍，本次强制 MYLIB_V3_TRAIN_BATCH=0（退出时恢复原值）」。`batch_size` 仍作为优化器步长单位（批内逐样本前向/反向、梯度累加）。库侧 `V3TR1030` 语义未改。
- **T8-5 取证**（本机 Release，2026-12-17，`build/bin/Release/model/model.exe`，日志 `build/t8_5/logs/`）：

| 命令 | 结果 |
|---|---|
| `model --train t85-v3-dx12 123 1 --device dx12 --engine v3 --batch-size 1 --lr 0.02 --log-every 1` | exit 0；日志 `<CPUDispatch> 最佳 GEMM 实现: AVX-512, 对齐: 64 字节`、`<DX12_Context> DirectX 12上下文初始化成功`、`caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1`、`[gpu-evidence] backend=directx12 device=non-null device_name="NVIDIA GeForce RTX 5060 Laptop GPU" plan_gpu_nodes=37 plan_cpu_nodes=0`；`train_loss=28.879126`（同协议 CPU 臂 28.879131）；产物目录仅 `class_name.txt` + `t85-v3-dx12.onnx`（**无 `_config.json`**）；导出 `nodes=281 initializers=361 elements=3026651 outputs=1 custom_nodes=0` |
| `model --run --model t85-v3-dx12 --engine v3 --camera 9`（`--infer` 等价） | exit 0；`入口判定: onnx —— 依据: ONNX 存在且无 _config.json ⇒ ONNX 主路径`；`入口=onnx：… 源图节点 281、被规则消费 281、未识别 0；IR nodes=37 outputs=1`；`权重回填: nodes_bound=23 tensors=240 elems=3016227 bn_running=57`；3/3 帧交付；`入口口径: onnx（标准 ONNX 直接 lowering 到 IR（主路径，不落盘中间 ONNX））` |
| `model --train t85-v3-dx12-try2 4 1 --device dx12 --engine v3 --batch-size 2 --lr 0.02 --log-every 1`（数据集 4：2 train / 2 val；`batch_size=2`） | 成功次 exit 0；`[trainer] 装配完成: … batches=1 train_samples=2 val_samples=2 … batch_size=2`；`epoch 0/1 batch 1/1 nb=2 loss=29.712435`（历史日志格式；T5 起逐批行改为 YOLOv8 风格列头 + 批行，见 [train.md](./train.md) §13.21）、`train_loss=29.712435 val_loss=25.583385`；产物仅 `class_name.txt` + `t85-v3-dx12-try2.onnx`。证明 GPU 逐样本强制在 `n>1` 批下不触发 `V3TR1030` |
| `model --train t85-v3-gl 123 1 --device opengl --engine v3` | exit 0（CLI 执行完毕）；仅打印 `ERROR [v3] 训练引擎=V3…` 后的确定性拒绝行，未创建产物目录（`t85-v3-gl` 不存在） |
| `model --train t85-v3-bad 123 1 --device cpu --engine v2` | exit 2；`选项 --engine 取值无效: v2（训练可用: v1 / v3）` |
| `model --train t85-v1-cpu 123 1 --batch-size 1 --device cpu`（缺省引擎 V1） | exit 0；v1 三件套产物（`*_config.json` + `*_best.onnx` + `*_final.onnx` + `class_name.txt`）、`网络配置 roundtrip 自证通过`、`训练完成！最终损失: 28.879131`，缺省行为未变 |
| `model --config train_cfg_v3_dx12.json`（`train.engine=v3`、`device=dx12`） | 单独打印配置：`[train] engine = v3` 等键值；`--config … --train` 成功次 exit 0，日志与 `--engine v3 --device dx12` 路径一致（`gpu-evidence` 37/0、`train_loss=28.879126`、ONNX-only 产物），配置键 `train.engine` 生效 |

- **既有 flake 登记**：T8-5 取证窗口内 v3+DX12 出现**启动期进程崩溃 `exit -1073740791`**，崩溃点在校验设备已初始化之后、`[gpu-evidence]` 之前（日志停在 `<NN_Compute> 设备选择日志`）：数据集 4 共 4 次尝试 1 次成功；`--config` 路径 5 次尝试 1 次成功；同一条数据集 123 命令重复运行也出现成功/崩溃交替。成功运行读数一致（`gpu-evidence` 37/0、loss 与产物同上）。该 flake 与 T8-3/T8-7 已登记的「探针/bench 偶发启动期崩溃 exit -1073740791」及 `test_v3_train_gpu` 的 AV flake 同类，**非 T8-5 改动引入**（本轮只改 examples/model 设备映射/CLI/UI 文本 + 训练期间 env 开关，未改库）。**根因已于 T3.5 定位并修复**（train.md §13.17），本条保留为修复前状态。

**取证**（ctest `test_trainer_onnx_export`，2 用例全绿）：合成 CBS 小网（画布 64、nc=2、reg_max=16，stride 4/8/16）+ 合成数据集，`max_train_samples=8`、batch=4 跑 1 epoch（train_loss=25.0118，batches=2，steps=2）⇒ 导出 `<name>.onnx` 21667 B，目录清单 `class_name.txt,<name>.onnx`（**无 `_config.json`**），report `nodes=37 initializers=41 elements=3902 outputs=1 custom_nodes=0`；`lower_onnx_file → compile → bind_frontend_weights` 回读后前向与训练计划（同权重、eval 语义）逐位相同：`len=22176`、`max_abs=0`。写盘失败路径（父路径是普通文件）确定性返回 `V3TR1027`，不抛异常。

## 16. examples/model 的 v3 推理入口判定（T5-C：ONNX 优先 + 受控回退）

> 模块文件：examples/model/run/v3_entry_decision.h（判定契约：`V3EntryKind` / `V3EntryDecision` / `decide_v3_entry`）、examples/model/run/v3_entry_decision.cpp（唯一实现）、examples/model/run/inference_v3_run.cpp（装配：主路径 / 旧版兼容 / 受控回退）、examples/model/CMakeLists.txt（末尾纯追加源文件）
> 交叉链接：[frontend_onnx.md](./frontend_onnx.md)（ONNX 前端与 matcher 支持面）、[train.md](./train.md) §13.9（v3 训练产物清单与 ONNX 出口）、本节对上位口径的落地见 §15（v3 训练产物不写 `_config.json`）

**为什么要改**：v3 训练产物不含 `_config.json`（T2 起为 `<name>.onnx`/`_best`/`_final` + `class_name.txt` + `validation/` + `visualization/`，仍无 `_config.json`）。改前入口判定的口径是「存在 `<名>_config.json` ⇒ 走 JSON」，于是三件套齐全的旧模型目录（`yolov8n-office-old`）会被旧配置劫持，而 v3 新产物只能靠「恰好没有配置文件」偶然走对主路径——语义与交付契约（§0.1）相反。T5-C 把优先级翻正。

**判定优先级（唯一实现在 `decide_v3_entry`，三种组合全覆盖）**

| 模型目录内容 | 判定 | 入口 | 说明 |
|---|---|---|---|
| `<名>.onnx` 存在（含 `_best` / 无后缀 / `_final` 三种候选） | `V3EntryKind::onnx` | ONNX 主路径 | **即使同时存在 `<名>_config.json` 也优先 ONNX** |
| ONNX 不存在、`<名>_config.json` 存在 | `V3EntryKind::json_legacy` | JSON 旧版兼容 | 遗留入口（v1/v2 产物与旧模型）；日志标注「旧版兼容/遗留」 |
| 两者都不存在 | `V3EntryKind::none` | 确定性失败 | 错误日志**同时列出两个候选路径**（候选一 ONNX / 候选二旧版配置）后返回 false |

- ONNX 候选后缀顺序与 `ModelManager::resolve_model_file` 一致（`_best` > 无后缀 > `_final`）；判定只做存在性检查，实际打开的文件仍由 `ModelManager` 解析。

**受控回退（只有一条，且必须出声）**

| ONNX lowering 结果 | `_config.json` | 行为 |
|---|---|---|
| 成功 | 有无皆可 | 走 ONNX 主路径，不回退 |
| 失败 | 存在 | **只打一行 `LOG_WARN`**：「受控回退: 该模型 ONNX 为旧版自定义域，v3 前端不支持，属预期（原因: …）且 <配置路径> 存在 ⇒ 已按遗留路径回退 JSON 旧版（旧版兼容，非主路径；ONNX 修复后应回到主路径）；未识别首项: <节点名> (<op_type>)」→ 仍出推理结果。失败要点不丢：V3C1021 与首个未识别节点类型并入该行，其余未识别节点降为 `LOG_INFO`；非自定义域失败时前缀改为「ONNX lowering 失败」（旧模型每次启动的注定失败不再刷 2×ERROR 噪音，见本节末「修复轮」） |
| 失败 | 不存在 | **禁止回退**：三行 `LOG_ERROR`（lowering 失败原因 + 未识别节点清单 + 「无可回退的 JSON 旧版配置（… 不存在）⇒ 不回退，本次按确定性失败处理」）后返回 false |

**日志齐全性**：①判定依据与两条候选的「存在=是/否」一次打全；②最终选中入口在启动行（`入口=onnx：…` / `入口=json（旧版兼容/遗留）：…`）与退出汇总行（`入口口径: …`）两处回显；③若发生回退，回退理由在 WARN 行里写明，`入口口径` 行同时标注回退形态。旧**判定分支**已删除：以「`_config.json` 存在 ⇒ 直接走 JSON」为判据的分支 0 处，判定唯一收口在 `decide_v3_entry`。新 reason 文本里仍含该子串 2 处（examples/model/run/v3_entry_decision.cpp:49、examples/model/run/v3_entry_decision.h:15），属**新语义**的「遗留入口」说明，不是旧判定逻辑。复核命令与命中数：`rg -n "存在 ⇒ JSON 旧版兼容路径" examples/model` ⇒ 2 命中（即上述两处）；`rg -n "has_legacy_cfg" examples/model` ⇒ 0 命中。

**能力边界（勿外推为通用标准 ONNX 支持）**：v3 图加载成功依赖内置 ONNX 规则对 **Ultralytics 形态**的展开；非 Ultralytics 形态的标准图会**确定性失败**——实测自建最小标准域 `Conv + Relu` 图（opset 13、无自定义域）⇒ `V3C1021 [unrecognized_pattern]`（`Relu` 不属于任何已登记形态）。支持面为 yolov8 检测系列的 `Conv / SiLU / Split / Concat / Add / MaxPool / Resize` + detect 头。**不能**表述为通用「标准 ONNX 支持」。

**易错点**

- `_config.json` 在本方案里**只剩两个用途**：ONNX 缺失时的遗留入口、ONNX lowering 失败时的受控回退。它不是主路径，也不是新产物的依赖。
- 回退**不得静默**：任何「降级到 JSON」都必须在日志里出现 WARN 与失败原因；无配置文件时禁止降级。
- 本节的优先级属 **examples/model**；`examples/yolov8_demo` 仍是 §3.1 第 1 条的旧口径（T5-C 未改该程序，登记为后续同步项）。

**取证（2026-12-13 本机 Release，`build\bin\Release\model\model.exe`；`--camera 9` 用于强制「本次无相机 ⇒ 确定性合成输入」的 3 帧无人值守路径）**

| 命令（`--infer --engine v3 --camera 9`，追加 `--model`） | 实测判定 | 结果 |
|---|---|---|
| `yolov8n-office`（仅 `.onnx` + `class_name.txt`） | `入口判定: onnx`（依据「ONNX 存在且无 `_config.json` ⇒ ONNX 主路径」） | 主路径出结果：`入口=onnx`、源图 262 / 消费 262 / 未识别 0、IR nodes=37、`plan_hash=994217e5d4df800d`、`权重回填 nodes_bound=23`、`样本=3 与台账基线一致=3/3`（`0x12695833469466058055`，与 T9 台账同值 ⇒ 改前改后逐位一致）。该 ONNX 为**外部 PyTorch 2.9.1 导出**的 Ultralytics 形态标准图（`producer=pytorch`、opset 12、262 节点全标准域），**不是 v3 自产件**，来源与证据边界见下方「模型来源」 |
| `yolov8n-office-old`（三件套齐全） | `入口判定: onnx`（依据「ONNX 与 `_config.json` 同时存在 ⇒ 按 ONNX 优先」） | **ONNX 失败 → 一行 WARN 受控回退**：`WARN 受控回退: 该模型 ONNX 为旧版自定义域，v3 前端不支持，属预期（原因: V3C1021 ONNX→IR 识别失败 [fused_graph_input]: 节点属于自定义算子域 "mylib" …）且 <配置路径> 存在 ⇒ 已按遗留路径回退 JSON 旧版…；未识别首项: op_0 (conv2d)` → `入口=json（旧版兼容/遗留）operators=37 connections=42`、`plan_hash=994217e5d4df800d`、JSON 权重帧校验和 `0x16395558381906335156`（与 §3.1 T9 台账同值 ⇒ 回退后的旧版链路数值未变）、`submitted=3 completed=3`。噪音计数：ONNX/回退相关 ERROR 2→0、WARN 1→1（整次运行另有相机 9 缺失的既有 WARN/ERROR 各若干，与本判定无关） |
| `t5c-cfg-only`（仅 `<名>_config.json`，合成目录） | `入口判定: json`（依据「ONNX 不存在、`_config.json` 存在 ⇒ JSON 旧版兼容路径（遗留）」） | 走旧版链路后在权重装载处确定性失败：`ERR 旧版 ONNX 权重缺失: No model file found for 't5c-cfg-only'`（入口判定本身正确） |
| `t5c-none`（空目录，合成目录） | `入口判定: none`（依据「ONNX 与 `_config.json` 都不存在 ⇒ 确定性失败」） | 三行 ERROR：判定失败 + `候选一(ONNX): …\t5c-none.onnx` + `候选二(旧版配置): …\t5c-none_config.json`，随后返回 false |

> 无配置文件时的「禁止回退」分支已**实测触发**（2026-12-13 修复轮复核）：合成两套「ONNX 必失败 + 无 `_config.json`」资产——① 把 `yolov8n-office-old.onnx` 复制成独立的无配置目录；② 自建最小标准域 `Conv + Relu` 图（opset 13、无自定义域）。两者均打出 `ERROR ONNX lowering 失败: V3C1021 …` → `ERROR 未识别节点: …` → `ERROR 无可回退的 JSON 旧版配置（… 不存在）⇒ 不回退，本次按确定性失败处理`，随后 `return false`、不出推理结果。判据仍是同一处分支（`!entry.legacy_cfg_present` ⇒ ERROR + return false），不是静态推断。

**模型来源（证据边界，勿误读）**

- `yolov8n-office`：**外部 PyTorch 2.9.1 导出**的 Ultralytics YOLOv8n 标准 ONNX——`producer=pytorch`、`producer_version=2.9.1`、opset 12、262 节点全在标准域（`domain=""`）、127 initializer。**不是 v3 自产件**（v3 训练产物由 T4 标准域导出链路产出，见 §15：opset 13、生产者为库内导出端而非 pytorch）。office 的成功只证明「v3 matcher + 内置 ONNX 规则可加载 Ultralytics 形态的标准图」，不证明 v3 训练产物（`Trainer::save_onnx`）能经本 demo 端到端加载——后者是 T6 取证项（§15 已登记其库侧证据）。
- `yolov8n-office-old`：`producer=mylib_neural_network`、37 节点**全在 `mylib` 自定义域**（`domain="mylib"`）、254 initializer 的旧版图；与 office **不同类**（旧版自定义域 vs 外部标准域）。它的 ONNX lowering 注定失败、按遗留路径回退 JSON 是设计行为。
- 元数据由 onnx 1.23.2 读 `res/models/**/*.onnx` 复核（producer / opset / 节点域名 / 节点数）。

**修复轮（2026-12-13）更动与自查**

- F1 死 include：examples/model/run/inference_v3_run.cpp、examples/model/run/inference_v3_stage.cpp、examples/model/run/run_common.cpp、examples/model/run/start_inference.cpp、examples/model/ui/run_menu.cpp 中 `onnx_network_config.h` / `ultralytics_recognizer.h` 的 include 共 10 条（5 文件 × 2）已全部删除（五个文件里这两个文件的 include 命中数 0）；这两个头文件在这些文件里零符号使用，删除后 `model` 目标重编通过 ⇒ 既不引用其符号，也不靠它们间接取得任何符号。v1 识别器桥接只存在于 examples/model/run/inference_v1v2.cpp（v1/v2 路径，本轮未动）；§16 的 v3 前端无任何识别器调用。
- F2 三处不精确：无配置不回退的脚注改为「已实测」；office 证据行与「模型来源」块标注外部 PyTorch 2.9.1 导出，并写明 office-old 是自定义域旧图且两者不同类；「旧文案 grep 0 命中」改为「旧判定分支 0 处 + 新 reason 文本 2 处属新语义」并给命令与命中数；补「能力边界」段。
- F3 噪音降级：旧模型 ONNX lowering 失败后的回退路径由「2×`LOG_ERROR` + 1×`LOG_WARN`」改为「1×`LOG_WARN`」（V3C1021 与首个未识别节点并入同一行）；回退行为与判定优先级不变，无配置不回退分支复测仍为 3×ERROR + `return false`。
- 自查：上面两张表（优先级三态、回退两条件）与 examples/model/run/v3_entry_decision.cpp 的 `decide_v3_entry`、examples/model/run/inference_v3_run.cpp 的装配与回退分支逐条一致。

## 17. examples/model 推理侧实时截图流输入源（T4，2026-12-18）

> 模块文件：examples/model/app_config.h（`ModelInputSource` / `input_source()` / `validate_mutex()` / `select_input_source()` / 截图流字段）、examples/model/app_config.cpp（三源互斥统一辅助实现与 scheme 委托）、examples/model/ui/run_menu.cpp（11 项配置菜单 + 实时截图流二级配置界面）、examples/model/cli/command_parser.cpp（`--screenshot-window` / `--screenshot-scheme` 与 `run.screenshot_window` / `run.screenshot_scheme`）、examples/model/run/inference_v3_run.cpp（V3 fetch_frame 截图分支）、examples/model/run/inference_v1v2.cpp（V1/V2 循环取帧截图分支）、examples/model/run/inference_v3_stage.cpp（`v3_options_from_config` 映射）、examples/model/CMakeLists.txt（链 `mylib_cv_screenshot_hook`）
> 交叉链接：[screenshot.md](../../../cv/capture/screenshot.md)、[screenshot_hook.md](../../../cv/capture/screenshot_hook.md)、[rhi_hook.md](../../../rhi/hook/rhi_hook.md)、§15（examples/model 训练引擎）、§16（examples/model 推理入口判定）

**定位**：examples/model（模型训练/推理交付程序）的推理侧新增第三图像获取口「实时截图流」，与既有「相机」「视频流」三者互斥；复用已完成且通过质量门的 CV/RHI 截图能力（`CV::capture::screenshot_hook::grab_screenshot` 六 scheme + `CV::capture::WindowManager::enum_visible_windows()` 窗口枚举）。图像获取口是 **V1/V2/V3 共用配置面**，推理后端在上级共用：同一 `cv::Mat` 走现有 letterbox→Tensor→submit（V3）/ `submit_frame`（V1/V2）链路，**推理后端零改动**。

**11 项配置面与三源互斥**（上承 §3.1 的 9 项口径，`examples/model` 适用）

| 项 | 取值 | 说明 |
|---|---|---|
| 1 相机位置 | 索引 | 输入源=相机/视频/截图流共用；已选视频或截图流时显示 `[已锁定：…]` 并禁用 |
| 2 相机类型 | RGB / 深度相机 (RealSense) / 双目 | 同上（锁定规则同第 1 项） |
| 3–8 | 同 §3.1 | 模型选择 / 置信度阈值 / NMS IoU 阈值 / 计算设备 / 混合精度 / 运动补偿 |
| 9 推理引擎 | V1 / V2 / V3 | 同 §3.1 |
| 10 视频源 (Video Source) | 子菜单：选择视频文件 / 改用相机 | 已选截图流时显示 `[已锁定：已选实时截图流]`；选视频后相机与截图流锁定 |
| 11 实时截图流 (Screenshot Stream) | 子菜单：截图函数 / 目标窗口 / 返回配置界面 | 见下「二级配置界面」 |

- 三源互斥收敛到统一辅助函数：`ModelInputSource`（`camera` / `video` / `screenshot` 三值 snake_case 枚举）、`input_source(cfg|opt)` 推导当前输入源、`validate_mutex(cfg|opt)` 返回多源并存的 `invalid_argument`（含具体冲突组合文案）、`select_input_source(cfg, source)` 清另两源字段并置本源标记。UI 状态行/禁用项、CLI 校验、运行期打开输入源三处均走同一辅助，不再各写各的判断；保留既有 `video_path` / `camera_chosen` / `use_camera` 字段组合，不引入单一枚举替换配置结构。
- 主菜单推理项描述更新为「11 项配置菜单 + V1/V2/V3 引擎」（examples/model/ui/main_menu.cpp:64）；推理子菜单状态行显示当前输入源三态：`输入: 相机` / `输入: 视频 <文件名>` / `输入: 实时截图流 <scheme> (<窗口标题>)`（examples/model/ui/run_menu.cpp:196-206）。
- 二级「实时截图流配置」界面（examples/model/ui/run_menu.cpp:512-591）：项 1 截图函数、项 2 目标窗口、0 返回配置界面；两个三级子菜单选完返回二级，二级返回配置界面。推理后端在上级配置界面共用。

**截图函数（六 scheme）**：三级子菜单列出 `gdi` / `gdi_plus` / `bitblt` / `dx12` / `opengl` / `vulkan` 六项，当前值带 `[已选]`；名称/解析委托库侧 `CV::capture::screenshot::to_string` / `parse_scheme`（examples/model/app_config.cpp 的 `screenshot_scheme_name` / `parse_screenshot_scheme`）。缺省 `gdi`。rhi 三值（dx12/opengl/vulkan）在 Release（`RHI_HOOK_ENABLE=0`）下整头为空、走软失败分支返回 unsupported（联合聚合库口径见 [screenshot_hook.md](../../../cv/capture/screenshot_hook.md)）。

**目标窗口列表**：复用 `CV::capture::WindowManager::enum_visible_windows()`（可见、非最小化、标题非空）；demo 侧再经 `title_has_printable_char` 过滤——ASCII 字节按 `std::isprint` 判定，字节 ≥ 0x80 视为多字节字符（中文标题存在即可打印）以保中文窗口不被单字节 isprint 误滤（examples/model/ui/run_menu.cpp:164-172）；显示与日志标题按 ACP(ANSI)→UTF-8 转码（`demo_ansi_to_utf8`），与 CLI/运行期口径一致。选中后用 `WindowInfo.hwnd` 直接传入 `capture_scope::for_window(handle)`，**不按标题回查**（避免同名窗口歧义）；选中窗口即视作显式选择截图流（调 `select_input_source` 清相机/视频字段并清互斥动作）。

**运行期取帧（不改后端）**：

- **V3（examples/model/run/inference_v3_run.cpp）**：入口先 `validate_mutex(opt)` 拒绝多源并存（:822-829）；`input_source(opt)` 推导三源，`screenshot` 分支校验 `IsWindow(hwnd)` 有效后置 `screenshot_mode=true`、`live_display=true`（:851-860），与视频/相机同一条实时显示循环；`fetch_frame`（:1144-1160）的截图分支经 `CV::capture::screenshot_hook::grab_screenshot(opt.screenshot_scheme, capture_scope::for_window(hwnd))` 抓目标窗口帧，失败按读帧失败口径返回 false（不静默回退相机/视频）；`show_frame`（:1180）对截图流帧按 1280x720 以内等比缩放显示（框仍在原图坐标绘制）；`key_delay` 截图流固定 **40ms**（:1194-1198）、`cv::waitKey(key_delay)` 轮询 **ESC** 退出；目标窗口关闭后 `IsWindow` 失败，按读帧失败口径等待 ESC，不回退其他输入源。
- **V1/V2（examples/model/run/inference_v1v2.cpp）**：打开输入源前 `validate_mutex(app_cfg)`（:1060-1068），`input_source` 分派三源；截图流分支校验句柄（:1088-1097）；主循环 `screenshot_mode` 分支（:1174-1192）抓窗口帧，失败时 `cv::waitKey(30)` 轮询 ESC 并继续，不回退其他源；显示缩放覆盖 `screenshot_mode`（:1287）；`key_delay` 截图流固定 40ms（:1302-1307）；推理循环启动日志带输入源名（`推理循环启动（… 输入源=实时截图流）`，:1157）。同一 `cv::Mat` 走 `submit_frame`，`letterbox` 在执行侧，后端零改动。
- **映射（examples/model/run/inference_v3_stage.cpp）**：`v3_options_from_config` 按 `input_source(c)` 置 `o.use_camera = (src == camera)`，并映射 `screenshot_scheme` / `screenshot_window_handle` / `screenshot_window_title` / `screenshot_chosen`；`start_inference`（examples/model/run/start_inference.cpp:151-157）入口统一 `validate_mutex` 拒绝三源并存。
- **链接**：examples/model/CMakeLists.txt 追加 `$<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_cv_screenshot_hook>`（六 scheme 经 hook 聚合库覆盖工厂分派；WHOLE_ARCHIVE 保 rhi present 钩子静态注册符号）。

**CLI 与配置键**（examples/model/cli/command_parser.cpp）

| 来源 | 选项/键 | 语义 |
|---|---|---|
| `--run` / `--infer` 选项 | `--screenshot-window <标题>` | 实时截图流目标窗口标题（三选一）；按 `path_utf8_to_acp` 转 ACP 后 `WindowManager::find_window_by_title`（`FindWindowA`）查找；空标题或找不到 ⇒ 参数错误退出码 2 |
| `--run` / `--infer` 选项 | `--screenshot-scheme <名>` | 截图函数，缺省 `gdi`；取值 `gdi / gdi_plus / bitblt / dx12 / opengl / vulkan`，非法 ⇒ 参数错误退出码 2 |
| 配置 `run` 节键 | `screenshot_window` / `screenshot_scheme` | 字符串；`screenshot_window` 显式给出即置 `screenshot_chosen`；`screenshot_scheme` 非法 ⇒ 参数/配置错误退出码 2 |
| 配置文件 `--config` 单独使用 | — | 只做键值摘要与互斥校验，标题存在性校验与句柄解析留到链式 `--run` 执行期（`finalize_config_standalone`） |

- **三选一互斥**：`--screenshot-window` / `--video` / `--camera`（以及 `--config` 的 `run.screenshot_window` / `run.video` / `run.camera`）两两或三者同时给出 ⇒ `validate_mutex` 判定冲突，错误文案写明具体冲突组合并附三选一说明（`kMutexMessage` / `cli_mutex_error`），打印后**退出码 2**；什么都不给 = 相机索引 0。CLI 帮助（`--help`）含两选项与三选一说明，`--help` 退出码 0。
- 摘要行 `CLI 推理开始` 按 `input_source(plan.run_)` 打印三态：`输入源=实时截图流 <scheme> 窗口=<标题>` / `输入源=视频 <路径>` / `输入源=相机 <索引>`（:1096-1108）。

**验收记录（2026-12-18）**：T4 质量轮独立 Release/Debug 构建链接通过（model.exe）；CLI 冒烟覆盖三源两两冲突与三源并存均 exit 2、非法 scheme exit 2、不存在窗口标题 exit 2、`--config` 摘要与 `run` 内互斥/非法 scheme；TUI fallback 管道驱动覆盖 11 项菜单、二级/三级界面路径、六 scheme 列表、可打印标题窗口过滤与选中、相机两项禁用（禁用项不可绕过）；V3 截图流经用户人工验收「v3人工验收正常」；V1/V2 走 `yolov8n-office-old` 实跑进入截图流循环（V1 输出性能行、V2 进入循环无 ERROR）。详见 CHANGELOG 2026-12-18 条目。

**挂账 / 注意**

- `rhi::context*` 注入为进程级原子裸指针槽（`set_active_context`，`screenshot_hook` 侧），生命周期由调用方保证；`grab_screenshot_with_context` 之外需先注入有效 context 才能走 rhi 抓帧，未注入/关闭态走 unsupported 软失败。
- 真机 GPU DX12/GL 抓帧未独立验证（本环境无 GPU 真上下文，假钩子用例 + 代码审阅 + 软失败覆盖）；OPENCV 缺失构型（`MYLIB_CV_HAS_OPENCV=0`）与非 Windows 联合构型未实跑（仅代码层互补门控与 TU 级验证）。
- 纯空白标题（`std::isprint(' ')` 为真）仍会显示在目标窗口列表；空标题/纯控制字符已被过滤。
- `interactive_menu` 的 raw 模式数字键 `'0'` 会令 `selected_index_ = -1` 并访问 `items_[-1]`（既有控件缺陷，非本次改动）；交互约定用 ESC/q 返回，fallback 模式用 0。另行挂账。
- Debug 构型运行期 0xC0000005 为既有 vcpkg debug DLL/环境问题（旧 Debug exe 同样），不归因本次；V1/V2 用 `yolov8n-office-old` 属模型资产差异（`v3` 与 `v1/v2` 各自可用模型），非缺陷。
- 退出阶段偶发 005xc 属线程池与日志模块的既有退出竞态，按用户裁定不归因本次变更、不声称已规避、对逻辑无影响。


## 18. T4 model 侧联动：v1 pose 拒绝、按类多色绘制与关键点绘制（2026-12-26）

> 模块文件：examples/model/pose_model_detect.h / examples/model/pose_model_detect.cpp（v1 pose 判定与统一拒绝文案）、examples/model/run/outcome_data.h / examples/model/run/outcome_data.cpp（V3FrameOutcome 关键点字段与搬运）、examples/model/run/visual_style.h / examples/model/run/visual_style.cpp（调色板/取色/关键点绘制资格/vis 阈值）、examples/model/run/pose_spec_from_entries.h / examples/model/run/pose_spec_from_entries.cpp（class 条目槽位 -> kpt head spec）、examples/model/run/inference_v1v2.cpp、examples/model/run/inference_v3_stage.cpp、examples/model/run/inference_v3_run.cpp、examples/model/ui/run_menu.cpp、examples/model/ui/train_menu.cpp、examples/model/ui/train_config_menu.cpp、examples/model/train/start_training.cpp、examples/model/run/start_inference.cpp、examples/model/CMakeLists.txt、tests/ai/neural_network/test_model_linkage.cpp、tests/ai/neural_network/CMakeLists.txt
> 交叉链接：[models/class_entries.md](../models/class_entries.md) §8（T4 消费说明）、[models/class_palette.md](../models/class_palette.md) §6（颜色推导）、[train.md](./train.md)（v3 训练链）、本页 §15（训练引擎 v1|v3）、§16（v3 推理入口判定）、§17（截图流）
> 用户裁定（唯一权威）：v1 对 pose 的拒绝形态 = UI 状态行提示（推理与训练两入口）并阻止进入 v1；v1 冻结不做性能线、pose 与 v1 无关；框绘制不再固定绿、更多颜色与 class 条目挂钩（颜色按条目数量由程序推导）；关键点绘制走黑盒层内部处理（V3FrameOutcome 扩展 kp 字段、v3_build_outcome 搬运），尽量绘制可能存在的关键点数据，det-only 兜底与既有消费方不破坏；保护框（辣椒苗）不绘制关键点。

### 18.1 v1/v2 对 pose 的拒绝（状态行提示 + 阻止进入）

v1/v2 冻结：不新增对 v1 冻结件的改动，不改造 v1 训练/推理语义；pose 与 v1 无关。拒绝判定只看模型结构/元数据事实，`不读取 class_name.txt`（其 kpt_shape 来自数据集元数据，DSWY 做 det 训练也会写 kpt_shape，不能当作模型有 kp 输出的充分条件）。

| 入口 | 判定函数（examples/model/pose_model_detect.h） | 依据（结构/元数据事实） |
|---|---|---|
| 训练（TUI 状态行 / 确认前 / CLI `--train`） | examples/model/pose_model_detect.h:37（training_selection_pose） | 所选网络结构 operators[].type 含 pose_head：配置文件 JSON > 显式预设 > model_name 匹配预设 > 默认预设（解析顺序与训练体一致）；预设名/model_name 只是解析键，不是判定依据 |
| 推理（TUI 状态行 / 开始推理前 / CLI `--run`） | examples/model/pose_model_detect.h:42（detect_model_pose） | ① 模型目录 <名>_config.json 的 operators 含 pose_head；② ONNX metadata mylib_config 含 pose_head；③ ONNX metadata mylib_tasks_json 的任一任务含 kpt（v3 训练导出的 pose 模型）；④ ONNX metadata kpt_shape=[K,3] 或 task=pose 或 head=Pose（Ultralytics 官方 pose 导出） |

> 局限（如实）：若 pose ONNX 被剥离全部 metadata 且模型目录无 _config.json，本守卫无法从文件元数据识别 pose；但 v1 仍会在 T3 识别器/建图阶段确定性失败（pose 不在 v1 识别支持面内），不会静默进入 v1 跑通。

- 统一拒绝文案：examples/model/pose_model_detect.h:46（kPoseV1RejectText = 不支持（v1 不支持 pose，请用 v3））。
- 训练入口：examples/model/ui/train_menu.cpp:57-68（状态行追加拒绝文案并禁用「开始训练」）；examples/model/ui/train_config_menu.cpp:56-63（网络配置项状态行）、:116-122（训练引擎项状态行）、:141-149（预设选单对 pose 预设加提示）、:173-184 / :353-364（选中预设/切换引擎时的 WARN）；examples/model/train/start_training.cpp:54-59（pose_blocked_for_v1 判定）、:336-343（training_body 分发前拒绝，CLI 路径）、:378-386（start_training 确认菜单前拒绝）。
- 推理入口：examples/model/ui/run_menu.cpp:208-220（推理子菜单状态行追加拒绝文案并禁用「开始推理」）、:256-269（模型选择项状态行）、:401-408（选中模型后 WARN）；examples/model/run/start_inference.cpp:169-180（开始推理前拒绝，菜单/CLI 共用）。
- 判定失败/解析失败不误判：按错误路径返回 false（例如只有 class_name.txt 的 kpt_shape、无结构/元数据事实时不会判 pose）；V3 引擎不受影响（guard 条件均为非 V3 引擎，见 start_inference.cpp:159 与 start_training.cpp:55），v3 训练菜单继续可选 pose 预设并启动。
- v1 det 回归：非 pose 模型（如 yolov8n-office）不触发拒绝，继续走原 v1 识别器与相机路径（取证日志 build/t4_evidence/v1_det_not_rejected.log：T3 识别成功 37 算子/80 类，随后相机 9 初始化失败）。
- 取证（2026-12-26 本机 Release，build/bin/Release/model/model.exe）：
  - `model --run --model yolov8n-pose-关键点-框选 --engine v1 --device cpu --camera 9` ⇒ 日志 `不支持（v1 不支持 pose，请用 v3）：模型 … 为 pose 模型（依据: ONNX metadata kpt_shape=[K,3]（Ultralytics pose 导出））`，未进入 v1 推理（build/t4_evidence/v1_infer_reject.log）。
  - `model --train yolov8n-pose-kpt 辣椒苗 1 --engine v1 --device cpu` ⇒ 日志 `不支持（v1 不支持 pose，请用 v3）：所选训练网络结构为 pose（依据: 预设 yolov8n-pose-kpt 含 pose_head 算子）…（本次不启动 v1 训练）`（build/t4_evidence/v1_train_reject.log）。
  - `model --train yolov8n-pose-kpt 辣椒苗 1 --engine v3 --device cpu --batch-size 1` ⇒ 未拒绝，`[v3] 使用预设模型: yolov8n-pose-kpt`、`数据集加载成功，样本数: 31`、`[trainer] 装配完成: nc=5 …`、`[v3] 开始训练: 1 轮 … 设备=CPU`（取证进程在启动后被停止，完整 e2e 以 T2 真实数据验收检查点为准；build/t4_evidence/v3_train_pose_start.log）。

### 18.2 按类多色绘制（v1/v2 与 v3）

- 颜色只由 class 条目数派生，不写文件：`make_display_palette(entry_count, fallback_count)`（examples/model/run/visual_style.h:23）在 v1/v2 与 v3 共用；条目数为 0/缺失时用模型 nc（v1 取 detect_head num_classes，v3 取运行时 merged.nc）兜底；`display_color_for`（examples/model/run/visual_style.h:27）对越界 class_id 走库侧 `class_color_at(class_id, count)`，负 id 按 0 处理。
- 调色板一次派生，不在逐框/逐帧重新派生：v1 在 examples/model/run/inference_v1v2.cpp:1049 进入循环前派生；v3 在 examples/model/run/inference_v3_run.cpp:1155 首帧成功交付时定型（`DisplayPalette palette` + `palette_ready`），绘制调用只索引。
- 框色与标签底色同步：examples/model/run/inference_v1v2.cpp:1257-1259（框）、:1285-1288（标签底色）；examples/model/run/inference_v3_stage.cpp:1091-1093（框）、:1113-1114（标签底色）。`ClassColor` 是 RGB，OpenCV 用 `cv::Scalar(c.b, c.g, c.r)`；不再出现固定绿 `cv::Scalar(0,255,0)` 的框/标签底色。
- 标签语义保持：类名取 `load_class_entries(...).names()`，class_id 越界/条目缺失回退 `cls<id>`（v1 与 v3 一致）。
- v3 的 `V3FrameOutcome.class_count`（运行时 det 类别数）作为条目缺失时的颜色计数兜底；与 `boxes/labels/class_ids/keypoints` 四表对齐（见 18.3）。

### 18.3 关键点数据走黑盒层（V3FrameOutcome 扩展 + 搬运 + 绘制）

- `V3FrameOutcome` 定义移到 examples/model/run/outcome_data.h:28（inference_v3.h:37 包含、并保留原 `V3FrameOutcome` 名称），新增：
  - `class_ids`（与 boxes 对齐，按类取色/关键点判定）；
  - `keypoints`（与 boxes 对齐的 `V3KeypointData`：examples/model/run/outcome_data.h:19，字段 valid / slot / x / y / vis）；
  - `has_keypoint_output`（本帧模型实际产出关键点分支）；
  - `class_count`（运行时 det 类别数，调色板兜底）。
- 搬运：examples/model/run/outcome_data.cpp:21（keypoint_from_pose_record）与 :34（outcome_push_pose_record）从 pose 裁剪链 `Record` 取 `kp` / `kp_slot` / `kp_conf`：非目标记录（保护区作物/证据记录）恒无效；目标记录缺 kp/kp_slot 无效；坐标是原图像素、`kp_conf` 已是 sigmoid 概率，**不二次解码/不二次 sigmoid**（沿 T6/C7 契约）。
- `v3_build_outcome`（examples/model/run/inference_v3_stage.cpp:954）：pose 分支对每条 Record 调 `outcome_push_pose_record`（:1043），det-only 分支对每个 Detection 调 `outcome_push_box`（:1061，关键点占位无效）；`out.has_keypoint_output = (kpt != nullptr)`（:997）、`out.class_count = merged.nc`（:996）。det-only 帧 `has_keypoint_output=false`，行为与旧消费方一致。
- v3 绘制（examples/model/run/inference_v3_stage.cpp:1074 v3_draw_overlay）：框后按 `keypoints[i]` 画点（同类颜色实心圆 + 暗色描边，:1095-1106），条件全部满足才画：`last.has_keypoint_output`、`kp.valid`、`kp.vis >= kKeypointMinVisible`（visual_style.h:38，0.55，与库默认 keypoint_gate.min_kp_conf 同值）、`keypoint_draw_allowed`（visual_style.h:33：条目存在、非保护类、条目槽位 >=0 且与模型输出槽位一致且 < `entries.keypoint_count()`）。保护框（辣椒苗 protected）与无槽位类不画；det-only 模型不画（has_keypoint_output=false）。**不画骨架连线**：class_name.txt 无 skeleton 字段，当前 DSWY 每类仅 1 个 slot 单点，没有真实骨架数据，不伪造连线。
- 槽位与输出通道：槽位 s 对应 pose 输出通道 [3s, 3s+3)，不按类序重编号（沿 [models/class_entries.md](../models/class_entries.md) §8）。examples/model 的 v3 推理在无 --task 时优先用 class_name.txt 的 protected/slot 构造显式 slot 物种的 head spec（examples/model/run/pose_spec_from_entries.h:27 / .cpp:14：保护类 -> crop 物种，K 个槽位各一个显式物种，无槽位类 class_species=-1；派生 kpt_channels 必须等于 IR pose 事实）；仓库真实 pose 资产已带扩展槽位元数据，因此 v3 推理正常走「类条目槽位」来源。判定辅助 `pose_entries_have_slot_metadata`（examples/model/run/pose_spec_from_entries.h:34 / .cpp）要求「有 kpt_shape 且至少一个非保护类声明 slot>=0」；不成立（旧纯类名/条目缺失/无槽位/条目数或通道不符）时回退既有通用 spec（每类读全部通道），不改变无类条目模型行为。构造调用点 examples/model/run/inference_v3_stage.cpp:469-544（v3_build_generic_pose_spec_once），spec 来源在日志中回显（类条目槽位/通用）。
- 缺槽位元数据 WARN（T4 修复）：模型有 kp 输出（IR pose 事实，进入 v3_build_generic_pose_spec_once）但类条目没有可信槽位元数据时，每次运行只打一条 WARN：`[V3] 模型有 kp 输出（IR pose 事实 head=…），但 class_name.txt 缺少槽位元数据（类条目无 #kpt_shape 元数据/类条目为空/没有任何非保护类声明 slot）⇒ 关键点不会绘制；请把 class_name.txt 改为扩展格式（#mylib-class-entries v1、#kpt_shape=K,3、每个非保护类写 slot=N、保护类写 protected）；本次运行只提示一次`；一次性门复用 V3PoseRunState::slot_metadata_notice（examples/model/run/inference_v3.h:81，v3pp::OnceNotice），不逐帧刷屏。绘制门禁保持 fail-closed：无可靠槽位时不盲画；有槽位元数据时不打该 WARN（spec 来源=类条目槽位）。有 kpt_shape 但槽位 spec 因条目数/通道不符失败时走既有回退 WARN（也只在本次运行打一次）。
- 资产（数据文件，仅元数据；不改 examples/yolov8_demo 代码/UI）：examples/model/res/models/yolov8n-pose-关键点-框选/class_name.txt 与 examples/yolov8_demo/res/models 下同名副本（数据一致性同步）均为扩展格式，内容（TAB 分隔、LF、末尾换行、UTF-8）：
  头行 `#mylib-class-entries v1`、`#kpt_shape=3,3`、`asparagus<TAB>protected`、`grass_a<TAB>slot=0`、`grass_b<TAB>slot=1`、`grass_c<TAB>slot=2`。语义来源仅 python 真源 src/keypoint_schema.py 的 PROTECTED_CROPS=(asparagus)、GRASS_SPECIES=(grass_a, grass_b, grass_c)、KPT_SHAPE=(3,3)、CLASS_KEYPOINT_SLOT（asparagus=None、grass_a=0、grass_b=1、grass_c=2），不是辣椒苗 5 类 slot1/2+slot0 padding 口径。
- 取证（2026-12-26 本机 Release，build/bin/Release/model/model.exe；日志 build/t4_evidence/v3_pose_real_asset_slots.log）：真实 pose 资产（class_name.txt 已扩展）运行 `model --run --model yolov8n-pose-关键点-框选 --engine v3 --device cpu --camera 9`（相机 9 不可用，回退确定性合成输入 3 帧）⇒ exit 0；日志 `类别条目: 4 个（kpt_shape K=3，保护类=1，有槽位类=3）`、`形态推导命中 IR pose 事实（kpt_channels=9、kpt_shape=[3,3]、head=n37）`、`通用 pose spec: spec 来源=类条目槽位（class_name.txt 的 protected/slot 与 IR pose 事实，nc=4）…`；无「缺少槽位元数据」WARN。合成输入 0 候选 ⇒ 3 帧均 `records=0 targets=0`，本次 CLI 未产生 kp_slot 0/1/2 的 Record（如实记录）；槽位 spec 的通道/物种映射（kpt_channels=9、slot 0/1/2）与 grass_a/b/c 绘制资格由 test_model_linkage.real_pose_asset_slot_metadata 单测钉住（见 §18.4）。T2 的真实数据 e2e 证明的是训练侧 kpt 目标/损失与导出闭环，不等于推理侧 kp 绘制产出了 Record；推理 kp 画面级验证仍需人工目视。
- 旧纯类名文件（仅 4 行类名、无 kpt_shape/slot）仍兼容解析为 4 个条目（无保护/无槽位/kpt_shape 空），不画关键点，且模型有 kp 输出时打上面的一次性 WARN；框仍按条目数多色绘制。仓库真实 pose 资产已不再是旧纯类名文件。

### 18.4 测试与验收

| 目标/命令 | 结果 |
|---|---|
| `test_model_linkage`（tests/ai/neural_network/test_model_linkage.cpp，7 用例：pose_fact_from_structure / model_pose_fact_from_files / display_palette_and_color / keypoint_draw_gate / outcome_pose_alignment / pose_spec_from_entries / real_pose_asset_slot_metadata） | 7/7 PASSED、exit 0（Release；build/tests/Release/neural_network/test_model_linkage.exe；新增用例内嵌真实 pose 扩展文本并读取仓库资产核对，缺失时 [SKIP]、main 返回 77，CTest SKIP_RETURN_CODE 77） |
| `test_class_entries`（T3） | 19/19 PASSED、exit 0 |
| `test_model_manager` | 17/17 PASSED、exit 0 |
| `test_pose_config`（T1） | 4/4 PASSED、exit 0 |
| `ctest -C Release -R '^(test_model_linkage|test_class_entries|test_model_manager)$'` | 3/3 Passed（本修复轮复跑） |
| `cmake --build build --config Release --target model -- /m /v:minimal` | exit 0（build/bin/Release/model/model.exe；POST_BUILD 复制扩展后的 res 资产到运行目录） |
| `cmake --build build --config Release --target examples -- /m /v:minimal` | exit 0（examples 聚合全绿） |
| CLI 冒烟（v1 pose 拒绝两入口 / v1 det 不拒 / v3 pose 类条目 spec / v3 office det-only） | 见 18.1、18.3 与 build/t4_evidence/*.log；v3 office `后处理形态推导: 结论=单任务 det-only`、校验和与台账基线一致=3/3 |
| v3 真实 pose 资产推理（class_name.txt 已扩展） | `--run --model yolov8n-pose-关键点-框选 --engine v3 --device cpu --camera 9` ⇒ exit 0；`类别条目: 4 个（kpt_shape K=3，保护类=1，有槽位类=3）`、`spec 来源=类条目槽位（…nc=4）`、无缺槽位 WARN；合成输入 0 候选（records=0），无 Record kp_slot（build/t4_evidence/v3_pose_real_asset_slots.log） |
| v3 旧纯类名资产 WARN | 构建产物目录仅本地 fixture（build/bin/Release/model/res/models/pose-legacy-warn-check，旧纯类名 4 行；不入库）运行同一命令 ⇒ exit 0，`缺少槽位元数据` WARN 恰 1 条（3 帧不刷屏），`spec 来源=通用`（build/t4_evidence/v3_pose_legacy_warn.log） |

- 测试资产口径：ONNX 元数据判据用 parser::onnx::to_file 生成最小带 GraphProto 的模型；临时目录用完删除；不写仓库资产。real_pose_asset_slot_metadata 在 SOURCE_DIR 定义下读取 examples/model/res/models/yolov8n-pose-关键点-框选/class_name.txt（与内嵌期望文本逐字比对），资产缺失时该用例打印 [SKIP] 且其它断言全过时 main 返回 77（STANDARDS §4.8，CMake 设 SKIP_RETURN_CODE 77）。
- 未自动化项：UI 状态行/禁用项与关键点画面级绘制需人工目视（原因：examples/model 推理 CLI 无 --image，TUI 需显示/交互；本轮以 CLI 日志 + 单元测试 + 代码路径取证；合成输入 0 候选，推理 Record kp_slot 0/1/2 未在 CLI 产出）。

### 18.5 易错点

| 易错点 | 后果 | 规避 |
|---|---|---|
| 用 class_name.txt 的 kpt_shape 当模型有 kp | DSWY det 训练也会写 kpt_shape，误拒 v1 det 或误画关键点 | 模型结构/ONNX 元数据事实决定；class_name.txt 只提供条目与槽位 |
| 按类别顺序重编号槽位 | 点位落到错误通道（slot0 padding） | 用条目 slot 与模型输出 kp_slot 一致才画；spec 显式 slot 物种 |
| v1 拒绝误伤 V3 | v3 pose 预设/模型无法用 | guard 条件限定非 V3 引擎；start_inference.cpp:167、start_training.cpp:55 |
| 逐框重新派生调色板 | 颜色序不稳定、换模型串色 | v1 循环外派生一次；v3 首帧定型后只索引 |
| 忘记 RGB->BGR | 颜色通道错位（红蓝互换） | cv::Scalar(c.b, c.g, c.r) |
| 对已解码 kp 再 sigmoid/再解码 | 数值错误 | 直接搬 Record 的 kp/kp_conf（沿 C7） |
| 模型有 kp 输出但 class_name.txt 无槽位元数据 | 绘制门禁恒拒绝（fail-closed 不盲画），无提示时难以发现关键点为何不画 | v3 推理每次运行打一次 WARN 提示改为扩展格式（V3PoseRunState::slot_metadata_notice）；资产补 kpt_shape 与 slot/protected；旧纯类名仍兼容解析但不画 |
