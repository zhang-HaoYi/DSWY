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

## 1. 定位、范围与数字口径

T11/D1 是**交付产物**，不是对拍臂：本页出现的任何耗时/校验和/候选数都是**本次运行实况**，**不参与三臂（V1/V2/V3）对拍、不作任何比值来源**，也不声称精度。

D1-v3 之后的职责划分（用户 2026-11-21 裁定）：

1. **demo = 真 demo**：V3 与 V1/V2 同构地走进**真实相机**并 `imshow` **实时显示**；推理**3 帧在途**（提交队列深度 3、队满丢最旧），显示循环按相机帧率继续刷新，**绝不等推理**。
2. **demo 零新增配置项**：V3 只复用既有「3. 模型选择」「6. 计算设备」「7. 混合精度」「9. 推理引擎」；入口（ONNX/JSON）由模型目录自动判定、后处理形态由编译后的 plan 自动推导、**编译预算取运行期池核心线程数**（本机 32，不是固定常量）、**不落盘**。
3. **测试职能迁到 tests**：显式入口/线程预算/结构化落盘/逐节点 CPU 参考对拍/T5 合成多任务用例都在无人值守目标 `test_v3_acceptance`（§13），demo CLI 不再接受这些开关（给了会明确报错并指向该目标）。
4. **V1/V2 分支保持可用且零改动**：不带参数进原交互菜单；`--engine v1|v2` 等价于回退菜单。

入口参数结构见 examples/yolov8_demo/run_yolov8.cpp:1786（`V3DemoOptions`，含相机/设备/精度），执行入口见 examples/yolov8_demo/run_yolov8.cpp:2667（`run_v3_demo`）；配置面 → 参数映射见 examples/yolov8_demo/run_yolov8.cpp:1933（`v3_options_from_config`）。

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
| `--model <名>` | `res/models/` 下模型目录名（缺省 `yolov8n-office`）；**不接受路径/文件名**（含 `/`、`\` 或 `.onnx` 后缀 ⇒ 明确报错并指向 `--image` / 目录名，examples/yolov8_demo/run_yolov8.cpp:3340） |
| `--image <路径>` | 真实图片输入（宽路径读取 + `imdecode`，中文路径可用）；缺省为确定性合成张量 |
| `--frames N` | **总帧数**（缺省 **3**）；仍走**同一条 3 帧在途流水线**（不是串行整帧循环） |
| `--conf X` | det-only 解码的 NMS 置信度门（缺省 0.25；与配置面第 4 项同一份值） |
| `--help` | 打印用法（examples/yolov8_demo/run_yolov8.cpp:3314） |

**D1-v3 删除的开关**（用户 2026-11-21 裁定；给了会 `LOG_ERROR` 并以退出码 2 拒绝，不静默忽略）：

| 旧开关 | 现状 | 替代 |
|---|---|---|
| `--entry onnx\|json` | 删除 | 入口自动判定：模型目录内存在 `<名>_config.json` ⇒ JSON 旧版兼容，否则 ONNX 主路径（§3.1） |
| `--threads N` | 删除 | 编译预算 = 运行期池核心线程数（`v3_demo_thread_budget`，口径见 §3.1；tests 侧仍可用 `--threads`） |
| `--out <目录>` | 删除 | demo 无落盘；结构化落盘改用 `test_v3_acceptance --out` |
| `--multitask` | 删除 | 后处理形态由编译后的 plan 推导（§9）；T5 合成用例改用 `test_v3_acceptance --multitask` |

参数解析见 examples/yolov8_demo/run_yolov8.cpp:3340（`parse_v3_args`，三态 `ok` / `help` / `usage_error`）；`main` 在无 `--v3` 时保持原菜单流程（examples/yolov8_demo/run_yolov8.cpp:3431）。

**退出码**（D1-v3 收口）：被删开关 / 非法参数（含未知参数、`--model` 传路径、数值非法——如 `--frames abc`、`--conf 2`；`--frames` 要求 1..1000000 整数、`--conf` 要求 0..1，整串必须被消费，尾随垃圾/空串同样拒绝）⇒ 打印 `LOG_ERROR` 并以 **2** 退出（脚本/CI 可与成功区分）；`--help` ⇒ 打印用法并 **0** 退出；正常路径 **0**、真失败路径 **1**（均不变）。

### 3.1 V3 作为引擎选项（终端菜单，D1-v3）

无参数启动 `run_yolov8` 进入交互菜单，主菜单为 V1/V2 原形态（1 开始推理 / 2 配置参数 / 0 退出）；V3 是「配置参数 → 9. 推理引擎」的第三个选项（examples/yolov8_demo/run_yolov8.cpp:500 `config_menu`、examples/yolov8_demo/run_yolov8.cpp:3274 `main_menu`）。「开始推理」按引擎分发：V1/V2 ⇒ `run_inference`，V3 ⇒ `run_v3_demo`（examples/yolov8_demo/run_yolov8.cpp:3261 `start_inference`）。

**配置参数菜单 = 9 项**（D1-v3 删掉原第 10–15 项，**V3 不新增任何配置项**）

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

★ 『[返回主菜单]』由控件按**显示位置**编号（本菜单显示为 `10.`），**不是配置项**；配置项恒为 1–9。

**V3 的四条「无开关」口径**（每条都在启动日志里显式打印依据与结论）

1. **入口自动判定**：模型目录内存在 `<名>_config.json` ⇒ `json`（旧版兼容，如 `yolov8n-office-old`），否则 `onnx`（主路径）。日志形如 `[V3] 入口自动判定: onnx —— 依据: 模型目录 … 内不存在 …_config.json`。
2. **后处理形态推导**（examples/yolov8_demo/run_yolov8.cpp:2298 `v3_derive_post_shape`）：优先级 ①IR `tasks[]` 声明了 `kpt` 任务；②编译后 plan 含 `kpt` 分支节点；③图输出 ≥ 2 ⇒ 多任务七步管线；三者皆不满足 ⇒ 单任务 det-only（**推导不出按单任务**）。office 命中第 3 类否定结论：`IR tasks[] 无 kpt 任务、plan 无 kpt 分支节点、图输出 1 个 ⇒ 单任务 det-only`。
3. **编译预算 = 运行期池核心线程数（2026-11-21 口径变更）**：`v3_demo_thread_budget`（examples/yolov8_demo/run_yolov8.cpp:1775 声明、:3466 定义）取值链 = `thread::get_pool().core_threads()`（本机缺省 init = `default_core_threads()` = **32**）→ `std::thread::hardware_concurrency()` → 4，再 clamp 到 1..64（与 compile 的 `clamp_budget` 一致）。该值**既进** bitmap/plan_hash（`bitmap_version` 内含 `budget=`），**又是** `derive_bitmap()` 里 `blocks = min(ceil(cost/kGrain), budget)` 的**单节点列块并行上限**（src/AI/neural_network/v3/compile/exec_plan.cpp:156-158）——固定 4 会把 conv 节点压到 4 路。可复现口径因此改为「**同机同池配置下可复现**」：本机实测 budget=32 ⇒ `plan_hash=3438dcde6ccf0240`、`bitmap_version=0dd58424a8453268`；旧值 `041c8bda42cf7007`（budget=4）**保留为 tests `--threads 4` 验收台账**，不再是 demo 的启动值。启动日志原文：`[V3] 编译预算: budget=32（= runtime 池核心线程数；bitmap 的 blocks 上限，即单节点列块并行上限）；运行期线程来自同一池（core=32 max=64）`。
4. **无落盘**：demo 运行期不写任何结构化候选 JSON；候选只打印日志、画在画面上（落盘改 `test_v3_acceptance --out`）。

**3 帧在途 + 实时显示（D1-v3 核心验收点）**

- **CPU 臂**：`run::Session{max_inflight=3, policy=DeliveryPolicy::latest}`（examples/yolov8_demo/run_yolov8.cpp:2667 内构造）。主线程循环 = 采集 → `submit()` 逐帧提交 → `try_take()` **非阻塞**取最新完成帧 → 后处理 → 在当前帧上画框 → `imshow` → `waitKey(1)`；ESC 退出。队满时执行器丢最旧；若在途 3 帧全在跑（无可丢），`submit` 返回 `V3R1008`，demo 计 `submit_rejected` 并继续显示（**等价丢最新，不阻塞**）。
- **GPU 臂（DX12，用户 2026-11-21 裁定）**：T10.3 只交付**单帧** GPU 执行器（`gpu_output_cache_` 不可当帧数据），故保持**流水线级** 3 帧在途——提交队列深度 3、队满丢最旧，工作线程**串行**执行 `GpuExecSession::run_frame`（执行 inflight=1），主线程采集/显示不阻塞（examples/yolov8_demo/run_yolov8.cpp:2538 `V3GpuPipe`）。启动日志固定打印一行事实：`[V3] GPU 臂：队列在途=3，执行串行（inflight=1），显示不阻塞`。**每帧 GPU 槽/算子实例克隆超出 T10 范围**，登记为后续项（方案 §10）。
- **GPU 臂 `compare_per_node=false`**：逐节点 CPU 参考对拍属测试职能，已迁到 `test_v3_acceptance --device dx12`（§13）；demo 只打印 `gpu_nodes/cpu_nodes/回退计数/帧耗时`（examples/yolov8_demo/run_yolov8.cpp:1952 `v3_print_gpu_frame_report`）。
- **相机不可用不静默**：相机初始化失败时打印 `[V3] **本次无相机**（索引 …）：日志告警后回退确定性合成输入继续跑（无实时画面），共 3 帧`，跑满一个在途窗口后回菜单（可自动化验证）。相机采集循环不因推理慢而阻塞。
- **在途统计行**（examples/yolov8_demo/run_yolov8.cpp:2416 `v3_print_pipeline_stats`）：
  `[V3 stats] CPU 在途=3 submitted=… completed=… delivered=… dropped=… submit_rejected=… 显示循环=… 帧耗时 p50=…ms p95=…ms 样本=…`
  ⇒ 同一行里「显示循环」远大于「completed」即可证明显示未被推理阻塞（实时模式每 60 次显示打印一行）。

**设备/精度如何影响 V3**（选择面就是第 6/7 项那同一份 `RunAppConfig::gpu_backend / mixed_precision`）

| 配置 | V3 执行器 | 语义 |
|---|---|---|
| 设备 = CPU（缺省） | `run::Session`（T4 并行执行器，max_inflight=3 + latest） | demo（budget=32）`plan_hash=3438dcde6ccf0240`；tests `--threads 4` 台账 `plan_hash=041c8bda42cf7007`、合成输入帧校验和 `0x9427604722699381522`（两种预算下校验和实测一致，位级不变） |
| 设备 = RHI-DX12 | `run::GpuExecSession`（T10.3）+ `V3GpuPipe`（队列 3、串行执行） | 设备自证（adapter/feature_level/fp16/compute_queue/ssbo/vram）+ 后端计划（`gpu_nodes/cpu_nodes/multi_nodes`）；每帧路由与回退计数、回退节点逐条给确定性原因 |
| 设备 = RHI-OpenGL | `run::Session` | V3 后端计划只认 DX12 ⇒ 打印告警后按 CPU 执行；混合精度同时 no-op（打印原因） |
| 混合精度 = 开启 | `GpuExecOptions::fp16=true`（轨 A：fp32 算 + fp16 存） | 仅 DX12 生效；每帧打印 `fp16=1 fp16_nodes=… fp16_native=… fp16_unsupported=…` |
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

- **b)** 真实相机打开成功（`<RgbCamera> 初始化成功: 后端 DSHOW 实测 fps 27.7`），实时循环连续刷新：`[V3 stats] CPU 实时 在途=3 submitted=12 completed=9 delivered=9 dropped=0 submit_rejected=528 显示循环=540 帧耗时 p50=5801.53ms`（单次实况读数，非门；门见下）——**单帧 ~5.8 s 而显示循环 540 次/约 9 帧推理**，证明显示未被阻塞；候选画在画面上（如 `person 0.91`）。
- **d)** `[V3] **本次无相机**（索引 0，双目）：…回退确定性合成输入继续跑（无实时画面），共 3 帧` ⇒ `submitted=3 completed=3`；`delivered/dropped` 由 latest 语义与完成序决定（实测 `delivered=2..3 / dropped=0..1`），**不以计数为门**，验收以「已交付帧校验和 == 台账基线」为准（三帧校验和均 `0x9427604722699381522`）、`plan_hash=3438dcde6ccf0240`（demo budget=32），正常退出回菜单。
- CLI：`--v3 --model yolov8n-office --frames 3` ⇒ 入口判定 onnx、`max_inflight=3 policy=latest`、`submitted=3 completed=3`；**`delivered/dropped` 不是定值**——由 latest 语义与完成序决定（同一命令实测 3 次：2 次 `delivered=3 dropped=0`、1 次 `delivered=2 dropped=1`，即 `delivered=2..3 / dropped=0..1`），**不以计数为门**；验收以「已交付帧校验和 == 台账基线」为准（合成输入各帧逐字节相同 ⇒ 任何已交付帧都等于帧 0 基线），三帧校验和同基线；`--v3 --model yolov8n-office-old` ⇒ 入口判定 json（`operators=37 connections=42 operator_fusion=false`）、`plan_hash=3438dcde6ccf0240`（demo budget=32 实测）、JSON 权重包的帧校验和 `0x9584091927318484525`（与 ONNX 导出权重不同值，如实登记）。**JSON 帧校验和的两臂实测归属**：**demo 真权重入口**（本命令 `--v3 --model yolov8n-office-old --frames 1`）= `0x9584091927318484525`（demo 的 `{:016x}` 按十进制输出、`0x` 为历史前缀，十进制真值即 `9584091927318484525`）；**tests 入口**（`build\tests\Release\neural_network\test_v3_acceptance.exe --entry json`，装载同一旧 JSON 权重与合成输入）= printf `%016llx` 的十六进制写法 `0x850188d44681d62d` = `9584091927318484525`，两臂 `plan_hash` 因编译预算不同而不同（demo budget=32 ⇒ `3438dcde6ccf0240`；tests `--threads 4` ⇒ `041c8bda42cf7007`），与上面的**帧校验和**归属无关。两者是**同一 uint64 的两种进制写法**（`0x850188d44681d62d` 换算十进制即 `9584091927318484525`），不是不同臂的不同值。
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

- 前端：include/AI/neural_network/v3/frontend/onnx/frontend_onnx.h:52（`lower_onnx_file`）；
- 编译：include/AI/neural_network/v3/compile/compile.h:72（`compile`）；
- 权重回填：include/AI/neural_network/v3/frontend/weight_bind.h:49（`bind_frontend_weights`）；
- 执行：include/AI/neural_network/v3/run/executor.h:139（`Session`）。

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
- 权重包转换：examples/yolov8_demo/run_yolov8.cpp:1835（`v3_bundle_from_dag`，demo 本地适配层，与 test_frontend_onnx_parity.cpp 的 `bundle_from_dag` 同构）。

运行命令（D1-v3：不再有 `--entry`，入口由目录内容判定；旧资产目录名是 `yolov8n-office-old`）：

```
run_yolov8 --v3 --model yolov8n-office-old
```

## 5. det-only 后处理口径（office / COCO 80 类）

`yolov8n-office` 是 **80 类 COCO 检测模型**：无关键点、无作物/草种语义。T6 的七步安全链路（类别条件 gather、框滤关键点、保护区安全区、allowed_offset、时序、风险分级）**在这里不适用**。demo 的显式口径是：

**decode-only（第 1 步 NMS + DFL 解码），第 2–7 步 `not_applicable`。**

- 只调用 `v3.pp.nms` 语义的 `decode_detections`（include/AI/neural_network/v3/run/processors/decode.h:141）与 `make_head_binding`（include/AI/neural_network/v3/run/processors/decode.h:66）；
- 不调用 `run_postprocess`（include/AI/neural_network/v3/run/processors/pipeline.h:71），**绝不**把 COCO 类别塞进草种 slot；
- 候选记录显式打印 `veto_reason=not_applicable_det_only`、`priority=not_applicable`，并列出被跳过的六步名；
- 结构化落盘（含 `det_only=true`、`not_applicable_steps` 与 NMS 参数）在 **tests 目标**的 `--out`（§13），demo 不落盘。

实现：examples/yolov8_demo/run_yolov8.cpp:2240（`v3_decode_det_only`）；HeadSpec 由 `nc` 派生、`class_species` 全 -1（结构上无关键点通道），见 `v3_det_only_spec`。该口径同时写入 [postprocess.md](./postprocess.md) 的 det-only 节。

★ 读法：det-only 的 `priority` 是**占位/不适用**，不是 7 步定档的数值；任何下游不得把它当风险档位。

★ 诊断口径：缺省 `--conf 0.25` 下合成噪声输入的候选 **0** 条是**空集证据**（不是链路失败）；真实图片则有非空候选（实测可复现：`--image "examples/ai_cli/tools/res/datasets/4/images/img (121).jpg"` ⇒ `person 0.755` / `vase 0.306` / `vase 0.278`；`examples/ai_cli/tools/res/datasets/123/images/img (57).jpg` 实测候选为 0，**不要**用它举例）。

## 6. RawPrediction 合并口径（T6 移交项）

RawPrediction 是「4+nc+kpt_channels 行 × anchors」合并口径。实现见 examples/yolov8_demo/run_yolov8.cpp:2015（`v3_merge_det_kpt`，tests 侧同构实现在 tests/ai/neural_network/v3/test_v3_acceptance.cpp:419）。它做三件事：

1. **det 原始块 → 已解码行**：v3 的 `detect_head` 算子 forward 返回**未解码**拼接：每尺度按 `block_order`（缺省 `cls_first`）为 `[cls(nc) 块, reg(4*reg_max) 块]`。每尺度 H/W 优先取计划内 `detect_head` 输入 value 的形状；**真实 ONNX/JSON 前端的中间 value 不携带形状** ⇒ 退回 `detect_head` 算子缺省 strides `{8,16,32}` 由画布边长推导（640 → 80/40/20），并用「分尺度累加 == 输出元素数」做自证（不通过即确定性报错，不猜）。逐 anchor 将 reg 分布送入 `DetectHeadOperator::dfl_decode`（include/AI/neural_network/operators/detect_head_operator.h:110，与 v1 解码同一实现）。
2. **kpt 合并**：多任务分支若与 det 同网格则按 (scale,row,col) 直接取；形状不同按最近网格比例映射（仅演示/合成用）。
3. **letterbox 反算参数**：`raw.letterbox_ratio` / `letterbox_pad` / `image_hw` 来自预处理同一 `letterbox_meta`（相机帧每帧由 `letterbox_bgr_to_nchw` 回填；合成输入为恒等 meta）。

★ **残余（如实登记）**：真实多任务资产（单 ONNX 标注协议导出的 `[1, K, 3, anchors]` kpt 张量等）尚未接入；kpt 合并只覆盖同构分支形态。接入真实导出件时必须按导出布局复核行序/通道映射（见 §11）。

## 7. 统计：在途/显示循环、Session::stats() 与时序计数

### 7.1 在途/显示循环（D1-v3 新增，证明显示不阻塞）

`[V3 stats] <臂> 在途=3 submitted=… completed=… delivered=… dropped=… submit_rejected=… 显示循环=… 帧耗时 p50=…ms p95=…ms 样本=…`

- CPU 臂：`submitted/completed/delivered/dropped` 取自 `Session::stats()`（`frames_*`），`submit_rejected` 是 demo 侧 `V3R1008` 背压计数；实时模式每 60 次显示打印一行。
- GPU 臂：取自 `V3GpuPipe`（队列 submitted/completed/丢最旧 dropped/丢最新 rejected）。
- `显示循环` = `imshow` 次数（相机帧率驱动）；与 `completed` 对比即可判断「显示是否被推理拖住」。

### 7.2 Session::stats()（C16，CPU 路径退出打印）

退出时打印 include/AI/neural_network/v3/run/executor.h:100（`SessionStats`）的全部可证字段（examples/yolov8_demo/run_yolov8.cpp:1896 `v3_print_session_stats`）：

| 组 | 字段 |
|---|---|
| 计划身份 | `plan_hash`、`rule_set_version`、`bitmap_version` |
| 交付/在途 | `delivery_policy`、`inline_policy`、`inline_intraop`、`max_inflight`、`inflight_frames` |
| 帧 | `frames_submitted` / `frames_completed` / `frames_delivered` / `frames_dropped` / `frames_failed` |
| 块 | `node_count`、`blocks_dispatched`、`blocks_completed`、`inline_waits`、`nodes_inlined`、`block_kernel_nodes`、`block_kernel_fallback_nodes` |
| **每节点块数** | `node_blocks`（顺序 == plan.nodes，值 == plan.schedule[i].blocks） |
| 计划/内存 | `nodes` / `outputs` / `inputs` / `bitmap_thread_budget` / `arena_bytes`（取自 `plan.memory.arena_bytes`） |

demo 还会把 `stats.plan_hash` 与 `plan.plan_hash()` 现场比对并打印「一致: 是/否」。

**DX12 路径的退出统计**：设备选 RHI-DX12 时 V3 走 `run::GpuExecSession`（不改 T4 `Session` 语义），每帧打印 `gpu_nodes/cpu_nodes/exception_fallback/fail_fallback/no_gpu_entry/internal_cpu/single_device_calls/multi_device_calls/fp16_*`、回退节点逐条原因、帧耗时（examples/yolov8_demo/run_yolov8.cpp:1952），退出时再打印后端计划摘要与设备自证。

### 7.3 时序计数（迁到 tests）

时序计数（`PerStreamStateStore::total_counters()` 等）随多任务七步后处理一起迁到 `test_v3_acceptance`（tests/ai/neural_network/v3/test_v3_acceptance.cpp:824 `print_temporal_stats`）。demo 只在推导出多任务时持有一个 store（examples/yolov8_demo/run_yolov8.cpp:2326 `v3_run_multitask_derived` 内创建）并打印帧级结构化候选，不再打印时序全表——**demo 不为测试口径服务**。

## 8. 结构化候选字段

### 8.1 det-only（office）

每条候选打印：`class_id` / `class_name` / `conf` / `bbox=[x1,y1,x2,y2]`（原图像素）/ `veto_reason=not_applicable_det_only` / `priority=not_applicable` / `anchor`；帧级打印 `nc` / `anchors` / 尺度数 / 候选数以及 NMS 参数。`--out` 的 JSON（**tests 目标**）同时含 `det_only`、`not_applicable_steps`、`priority=null`（见 §5、§13）。

### 8.2 多任务

使用 T6 的 `FrameDocument` / `Record`（include/AI/neural_network/v3/run/processors/postprocess_types.h:97），每条记录打印：`class_id` / `class_name` / `conf` / `priority` / `vision_pass` / `veto_reason` / `kp_slot` / `temporal_frames_seen` / `risk_flag`；帧级打印 `n_records / n_targets / n_vision_pass / n_vetoed / n_crop_records`。`--out` 落盘 `frame_<i>_candidates.json`（**tests 目标**，`frame_document_to_json`）。

## 9. 多任务形态：demo 由 plan 推导，合成用例在 tests

- **推导**（examples/yolov8_demo/run_yolov8.cpp:2298 `v3_derive_post_shape`）：IR `tasks[]` 含 `kpt` 任务 / plan 含 kpt 分支节点 / 图输出 ≥2 任一成立 ⇒ 多任务七步管线；否则单任务 det-only；head spec 由 IR task 的 `head_spec` 重建（不硬编码草种表）。推导成功后的通用七步入口见 examples/yolov8_demo/run_yolov8.cpp:2326（`v3_run_multitask_derived`），它**不落盘**。
- **T5 nc=4 合成用例（无真实权重）已迁到 tests**：`test_v3_acceptance --multitask`（tests/ai/neural_network/v3/test_v3_acceptance.cpp:300 `make_multitask_ir`、:374 `multitask_task_json`、:394 `fill_synthetic_weights`、:729 `run_multitask_postprocess`）——stem + p3/p4/p5 + detect_head + 1×1 kpt 分支（det/kpt 共享 backbone，节点只实例化一次），4 类真 schema 草种表注入，kpt 通道派生为 9，走完整七步后处理并打印时序计数。

★ **不假装真实精度**：合成 IR + 合成权重只证明「编译→执行→后处理→结构化输出」链路可运行；不产生任何精度/安全结论。demo 侧不保留合成资产用例（用户 2026-11-21 裁定：测试职能迁 tests）。

## 10. 复现与自检

- **确定性输入**：合成输入用整数线性同余（不依赖 `rand`/时间/硬件），同参数两次运行逐字节一致；
- **输出校验和**：每帧打印各输出张量形状 + FNV-1a 校验和（仅取证用途）；
- **编译预算 = 运行期池核心线程数**：`v3_demo_thread_budget`（本机 32）⇒ `bitmap_version`/`plan_hash` **同机同池配置下**可复现；**不同池配置/不同机器会得到不同 `plan_hash`**（这是口径变更的代价，台账以 tests `--threads 4` 的 `041c8bda42cf7007` 为跨机对照）；
- **CPU 定锚**：`--v3 --model yolov8n-office --frames 3` ⇒ `plan_hash=3438dcde6ccf0240`（budget=32 实测）、每帧校验和 `0x9427604722699381522`（ONNX / 合成输入；与 budget=4 的校验和实测一致，位级不变）；日志会额外打印一行 `帧校验和 vs 台账基线 …: 一致=是`；tests `--threads 4` 的台账 `plan_hash=041c8bda42cf7007` 仍由该目标断言；
- **实测（2026-11-21 本机，干净窗 `build/qa_perf_budget32/`）**：demo `--frames 1` 单帧 3.05–3.20 s（4 次）；`--frames 3` p50 3.59–3.65 s / p95 4.02–4.10 s（3 帧在途，吞吐更高）。同一 tests 目标的 `--threads 4` vs `--threads 32` 单帧 ≈3.16 s vs ≈3.06 s（≈1.03×，2 帧差值法口径）⇒ **把 budget 从 4 提到 32 对单帧耗时几乎无影响**，瓶颈不在列块并行上限；详见收口记录；
- **3 帧在途**：`--frames N` 仍走提交队列深度 3 的流水线；`[V3 stats] CPU 在途=3 submitted=… completed=… delivered=… dropped=…` 为证；
- **两次运行**：同命令跑两次，比较 `[V3] seq=… 校验和=` 行与 `[V3 stats]` 行。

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

## 11. 范围边界与残余

**本轮做了**：V3 分支接真实相机 + 实时显示 + 3 帧在途（CPU 臂 `Session{3,latest}`、GPU 臂队列 3 串行执行）；配置面删回 9 项（V3 零新增）；入口自动判定、后处理形态推导、编译预算 = 运行期池核心线程数、无落盘；测试职能迁到 `tests/ai/neural_network/v3/test_v3_acceptance.cpp`（target `test_v3_acceptance`）。

**未做 / 残余（不掩盖）**：

1. **GPU 臂执行 inflight=1**：T10.3 单帧 GPU 执行器（`gpu_output_cache_` 不可当帧数据）⇒ 3 帧在途只在**流水线级**（队列深度 3），执行串行。每帧 GPU 槽/算子实例克隆超出 T10 范围，登记为后续项（方案 §10）。
2. **demo 无结构化落盘**：候选只打印/画框；落盘在 tests 的 `--out`。若后续需要 demo 落盘，需用户重新裁定（本轮明确「实时相机无落盘需求」）。
3. **真实多任务资产未接入**：kpt 合并按同构分支形态实现；demo 的「多任务」分支只能靠 plan 推导触达，真实导出件需按导出布局复核（§6）。
4. **JSON 前端非主路径**：仅用于旧资产兼容，不能承载新能力。
5. **demo 数字不参与对拍**：本页任何数字都不作为 V1/V2/V3 性能结论。
6. **资产缺失即报错/77**：office ONNX、旧 JSON+ONNX 缺失时 demo 明确报错退出（不静默）；测试侧沿用 77 跳过口径。
7. **DX12 + fp16 下 `detect_head` 节点回退 CPU**：实测 #36 `detect_head` 在 fp16 档失败并回退（原因 `gpu_failure: … ConvBnSiLU GPU 回退缺少 CPU 输入（推理态）`），demo 按「逐节点回退 + 打印确定性原因」处理，不崩、不整帧失败；这是库侧 GPU 算子行为，本轮**未改**。fp32 档 37/37 节点走 GPU、回退 0。
8. **设备初始化是进程级单例**：同进程先以 RHI-OpenGL 跑过 V1/V2 再切 V3+DX12，V3 会看到 GL 后端 ⇒ 按「未进 GPU 计划」回退 CPU 并打印原因；要得到 DX12 设备自证请在新进程里直接选 V3+DX12。
9. **CLI 无设备/精度参数**：`--v3` 恒 CPU（DX12/fp16 走菜单或 tests）。若后续要给批处理加开关，需另行裁定 CLI 形态。
10. **demo 实时模式的背压计数**：相机帧率（~28 fps）远高于 CPU V3 单帧耗时（~5.8 s @640），绝大多数采集帧被拒（`submit_rejected` 单调增），这是「不阻塞显示」的必然代价；日志只对首次若干次告警，避免刷屏。

## 12. 锚点与用例索引

- 代码锚点：见各节 file:line（run_yolov8.cpp 的 V3 段、tests 目标、CMake 追加、库公共头）；
- 配置面：examples/yolov8_demo/run_yolov8.cpp:500（`config_menu`，9 项）；
- V3 入口与装配：examples/yolov8_demo/run_yolov8.cpp:2667（`run_v3_demo`）、examples/yolov8_demo/run_yolov8.cpp:1786（`V3DemoOptions`）；
- 推导/后处理：examples/yolov8_demo/run_yolov8.cpp:2298（`v3_derive_post_shape`）、examples/yolov8_demo/run_yolov8.cpp:2240（`v3_decode_det_only`）；
- 在途与显示：examples/yolov8_demo/run_yolov8.cpp:2538（`V3GpuPipe`）、examples/yolov8_demo/run_yolov8.cpp:2506（`v3_draw_overlay`）、examples/yolov8_demo/run_yolov8.cpp:2416（`v3_print_pipeline_stats`）；
- 测试目标：tests/ai/neural_network/v3/test_v3_acceptance.cpp:1299（`main`）、tests/ai/neural_network/CMakeLists.txt:2867（`NAME test_v3_acceptance` 目标声明）；
- 质量门回核：`check_anchors.ps1 -Md docs\开发手册\ai\neural_network\v3\demo.md`（与 postprocess.md 各跑一次）。

## 13. tests 目标 test_v3_acceptance（迁出的测试职能）

**用途**：承接 D1-v3 从 demo 迁出的全部测试职能——显式入口、线程预算、结构化落盘、逐节点 CPU 参考对拍、T5 合成多任务用例——作为**无人值守验收**（非 0 退出即 FAIL，逐条打印 `[ACCEPT] PASS|FAIL`）。

**形态**：独立 `main`、**不进 ctest**（无 `add_test`）、**不进默认构建**（`EXCLUDE_FROM_ALL`，无新增 `-D`/option），与 `t10_gpu_probe` 同一风格；链接配方照抄探针（DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12 + `if(TARGET mylib_rhi_vulkan)` + `SOURCE_DIR` + `/bigobj`）。CMake 见 tests/ai/neural_network/CMakeLists.txt:2854。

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
| `--help` | 用法 |

**验收断言（D1-v3 台账，改动即口径破了）**：

1. **注册表组合与旧 demo 完全一致**（`ensure_built_in_registered` + `v3c::ensure_builtin_registered` + `v3r::ensure_builtin_onnx_rules` + `v3pp::ensure_builtin_processors`）⇒ ONNX office + `--threads 4` 的 `plan_hash` == **`041c8bda42cf7007`**。
2. **CPU 单帧合成输入的帧校验和 == `0x9427604722699381522`**（十进制真值 `9427604722699381522`；日志里 `0x` 前缀是历史写法——message/fmt 的 `{:016x}` 不解析 x 类型符、按十进制输出，比较用十进制真值）。
3. **`--device dx12`**：设备自证（adapter/feature_level/fp16/compute_queue/ssbo/vram）+ 后端计划（`gpu_nodes/cpu_nodes/multi_nodes`）+ 逐节点 CPU 参考对拍（`compare_per_node=true`，打印 `max_abs`/良态 ULP）+ 回退计数与逐条原因；**fp32 门 `max_abs ≤ 1e-4`**，fp16 链级 `max_abs` **只作诊断不设门**（方案 §1 G2）；无 DX12 机器 ⇒ `[SKIP]` + 77。
4. **JSON 旧版入口跑通并打印其 `plan_hash`**：实测 `041c8bda42cf7007`（与 ONNX 同 IR ⇒ 同值；「不与 041c 同值」的前提**不成立**，如实登记），JSON 权重包的帧校验和 `0x850188d44681d62d`（tests 用 printf `%016llx` 的十六进制写法；十进制真值 `9584091927318484525`，与 ONNX 导出权重不同值；demo 真权重入口日志同值写作 `0x9584091927318484525`，是十进制写法，见 §3 实测）。

**D1-v3 实测（2026-11-21 本机；日志 `build/d1v3_logs/`）**：

| 命令 | 结果 |
|---|---|
| `--entry onnx --threads 4 --frames 1` | `ALL PASSED failures=0`；`plan_hash=041c8bda42cf7007`、`frame=0 校验和=9427604722699381522 期望=9427604722699381522`、det-only 候选 0 |
| `--entry json --frames 1` | `ALL PASSED failures=0`；`json_plan_hash_recorded: plan_hash=041c8bda42cf7007`；帧校验和 `0x850188d44681d62d` |
| `--multitask --frames 3` | `ALL PASSED failures=0`；2 输出（`[52224x]` + `[1x9x16x16x]`）、`n_records=154`、时序 `frames_advanced=3 tracks_created=131 tracks_matched=220` |
| `--device dx12 --frames 1` | `ALL PASSED failures=0`；`adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1 compute_queue=1`；`gpu_nodes=37 cpu_nodes=0 multi_nodes=5`；`max_abs=4.959e-05 门=fp32 1.0e-04`、良态 ULP 最差 2848（只诊断） |
| `--device dx12 --fp16 --frames 1` | `ALL PASSED failures=0`；`fp16_nodes=37 fp16_native=7`；#36 `detect_head` 回退（`ConvBnSiLU GPU 回退缺少 CPU 输入`）；fp16 链级 `max_abs=3.708e-01` **只作诊断**、回退原因齐备 |
| `--entry onnx --out build\d1v3_logs\out_onnx` | 写出 `frame_0_det_only_candidates.json`（345 B，含 `det_only=true` / `not_applicable_steps`） |

★ 退出码：0 = 全 PASS、1 = 有 FAIL、77 = 资产缺失/无 DX12（skip 不是通过）。
