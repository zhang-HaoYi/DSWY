# T10-demo-ui-align-实现轮

生成时间：2026-11-20T15:27:37.486Z
> 会话：s-6be2ea3dcb

## 本轮目标
D1-v2（T10 路线 2）：把 demo 的 V3 入口从「独立 7 问向导 + 主菜单第 3 项」重做成与 V1/V2 同构的引擎选项——统一配置面（DemoEngine 三选 + V3 专属项）、主菜单回原形态、开始推理按引擎分发、V3 设备(CPU/DX12)与混合精度(fp16)真正生效（复用 app_cfg.gpu_backend/mixed_precision），保留 CLI，删净旧向导，同步文档/方案并锚点 PASS。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp：新增 `enum class DemoEngine {V1,V2,V3}` + `demo_engine_name` / `demo_engine_to_infer_rev` / `v3_default_model_for`；`RunAppConfig` 增 `engine` 与 6 个 V3 专属字段（v3_model/v3_entry/v3_multitask/v3_frames/v3_thread_budget/v3_out_dir），设备/精度**直接复用既有 `gpu_backend`/`mixed_precision`**，不另造开关。
- examples/yolov8_demo/run_yolov8.cpp：配置菜单第 9 项由「推理引擎 (InferRev)」V1/V2 二选改成「推理引擎 (Engine)」V1/V2/V3 三选（选 V1/V2 同步映射 `infer_rev`；选 V3 提示走 v3 编译执行链路）；新增第 10–15 项（V3 模型来源 ONNX/JSON、V3 前端模型路径、V3 后处理形态 单/多任务、V3 帧数、V3 线程预算、V3 输出目录），全部 `ui::menu_item(id, 名称, "当前: …")` 同风格，ESC 返回后持久；第 6 项设备子菜单加副标题「V3 GPU 路径只认 DX12」。
- examples/yolov8_demo/run_yolov8.cpp：主菜单回到 V1/V2 原形态（1 开始推理 / 2 配置参数 / 0 退出，删除独立「V3 引擎 (V3 Engine)」第 3 项与 `v3_menu_status` 副标题）；新增 `start_inference`：V1/V2 → 映射 `infer_rev` → `run_inference(app_cfg)`；V3 → `v3_options_from_config(app_cfg)`（新增，RunAppConfig→V3DemoOptions 唯一映射）→ `run_v3_demo`。
- examples/yolov8_demo/run_yolov8.cpp：V3 设备/精度真正生效——`V3DemoOptions` 增 `device`/`mixed_precision`；`run_v3_demo` 执行器分支：CPU/RHI-OpenGL → `run::Session`（OpenGL 打印告警后按 CPU；fp16 no-op 打印原因），RHI-DX12 → `run::GpuExecSession`（`GpuExecOptions::fp16=mixed_precision`、`fp16_track="A"`、`compare_per_node=true`），构造后打印设备自证与后端计划、每帧打印路由/回退/fp16 计数与回退节点原因、逐节点对拍汇总；退出统计按执行器分支（CPU 用 `v3_print_session_stats`，DX12 用新增 `v3_print_gpu_totals`）；新增 `v3_print_gpu_frame_report`。
- examples/yolov8_demo/run_yolov8.cpp：helper 迁移/改名（删除旧位置副本）——`v3_ansi_arg_to_utf8`→`demo_ansi_to_utf8`、`v3_trim_copy`→`demo_trim_copy`、`v3_is_valid_utf8`→`demo_is_valid_utf8`、`v3_menu_text_utf8`→`demo_menu_text_utf8`、`v3_parse_int_strict`→`demo_parse_int_strict`、`v3_menu_ask_int`→`demo_ask_int`；`v3_path_from_utf8`/`v3_path_to_utf8` 与 `V3DemoAssets`/`v3_resolve_demo_assets`/`v3_path_readable`/`v3_demo_asset_problem` 一并前移到配置菜单之前（配置菜单第 11 项复用同一份资产解析做当场校验）。
- 删除项（examples/yolov8_demo/run_yolov8.cpp，共 -228 行向导 + 旧 helper 副本）：`v3_menu()` 整段 7 问向导、`v3_menu_status()`、`g_v3_menu_opt`、`g_v3_menu_configured`、`v3_menu_ask_conf`、`v3_parse_double_strict`、末尾重复的 `v3_path_from_utf8`/`v3_ansi_arg_to_utf8`/`v3_path_to_utf8`/`v3_trim_copy`/`v3_is_valid_utf8`/`v3_menu_text_utf8`/`v3_parse_int_strict`/`v3_menu_ask_int`；主菜单 `case 3: v3_menu()`；`v3_print_usage` 的「独立 V3 项/逐项询问」文案。无注释掉的死代码（`git grep v3_menu` 零命中）。
- docs/开发手册/ai/neural_network/v3/demo.md：§3.1 整节重写为「3.1 V3 作为引擎选项（终端菜单，D1-v2）」——配置菜单 15 项表、每项当前值/回退规则、开始推理按引擎分发、设备/精度如何影响 V3 的表、与 CLI 等价关系表、管道自检序列 b–f；§1 定位、§3 参数表（--v3/--engine/--model 语义）、§2 executor 库说明、§7.1（DX12 出口统计改用 GpuFrameStats）、§10（CPU 定锚基线 + DX12 菜单自检命令）、§11（新增残余 7 detect_head fp16 回退 / 8 compute_context 幂等 / 9 CLI 无设备参数）同步；全部 run_yolov8.cpp 行号锚点重算。
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md：D1 节改写为「D1-v2 引擎选项模型」（改动意图/涉及范围/9 条质量门，明确不再独立向导、V3 库侧零改动）；§2 交付面与 §5「demo UI」行同步。
- 未改：examples/yolov8_demo/CMakeLists.txt（v3 executor 库已链接，无需追加）；include/AI/neural_network/inference/infer_rev.h 与任何库侧文件（零库改动）。

## 关键决策
- 为何这样映射引擎：用户裁定方案 A（不动库头 `infer_rev.h`，其枚举仍只表达 V1/V2）⇒ demo 层用独立 `DemoEngine` 三选；选 V1/V2 时立即写 `infer_rev`（菜单日志打印「映射 InferRev=…」），`start_inference` 分发时再按引擎映射一次兜底，保证未经菜单改动的默认路径（engine=V1, infer_rev=V1）行为不变；V3 不产生任何 InferRev 取值，避免给库工厂塞未知 rev。
- 为 demo 选设备新增了什么最小 API：**0 行库改动**。设备入口用 T10.3 已交付的公共头 `v3::run::GpuExecSession`（构造内 `compute_context::initialize(directx12)`，RHI 候选链自带回退）与 `GpuExecOptions::fp16`（fp16 存储轨），CPU 用既有 `v3::run::Session`。两者都只吃 `const ExecPlan&` ⇒ 编译期 plan 完全不变、plan_hash 不受影响（实测 CPU 041c8bda42cf7007 与 DX12 同值），也不需要给 CompileOptions/SessionOptions 加字段。
- 设备三态映射：CPU→Session（逐位同 --v3）；DX12→GpuExecSession（GPU 计划 + 逐节点回退）；RHI-OpenGL→Session 并打印「V3 GPU 计划只认 directx12 ⇒ 按 CPU 执行」告警。与 V2×GL 的「拒绝启动」不同：V3 的库合同本身就是「非 DX12 ⇒ 整计划 CPU（gpu_plan_fallback）」，拒绝启动反而违背库语义；fp16 在非 DX12 下同条告警说明 no-op。
- fp16 与 mixed_precision 一一对应（`GpuExecOptions::fp16 = opt.mixed_precision`，轨 A：fp32 算 + fp16 存，与 V1/V2 混合精度同义）；CLI 未加 `--device/--fp16`（用户要求 CLI 行为不变）⇒ `--v3` 恒 CPU，DX12/fp16 只在菜单配置面。
- 第 11 项（前端模型路径）复用 `v3_resolve_demo_assets` + `v3_demo_asset_problem` 当场校验——与实际装配同一份解析，不建第二套路径规则；目录名形态仍留给 run_v3_demo 的 ModelManager 解析（CLI 行为不变）。
- 旧向导的通用 helper（字符集归一/整数输入）不是向导专属，改名 `demo_*` 并前移到配置菜单前复用；向导专属的 `v3_menu`/状态缓存/conf 小数解析随向导一并删除。

## 验证方式与结果
构建：build 工具 `cmake --build build --config Release --target run_yolov8` → `run_yolov8.vcxproj -> build\bin\Release\yolov8_demo\run_yolov8.exe`（仅既有 onnx_proto.h C4244 告警）。
a) `"0"|run_yolov8 --engine v1`、`--engine v2` → exit 0，输出无任何 `[V3]` 行；`--v3`、`--engine v3` → exit 0，仍 `plan_hash=041c8bda42cf7007`、`校验和=0x9427604722699381522`。
b) 菜单序列 "2,9,3,0,1,0"（配置→引擎 V3→返回→开始推理→退出）→ `[V3] 设备=CPU`、`plan_hash=041c8bda42cf7007`、`frame=0 校验和=0x9427604722699381522`（与改前基线逐字一致）。
c) 菜单 "2,9,3,6,3,7,2,0,1,0"（V3+DX12+混合精度关）→ 设备自证 `backend=directx12 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248`；后端计划 `available=1 backend=directx12 gpu_nodes=37 cpu_nodes=0 multi_nodes=5`；帧 `gpu_nodes=37 cpu_nodes=0 exception_fallback=0 fail_fallback=0 … 回退数=0`、`精度档 fp16=0 fp16_nodes=0`。
d) 菜单 "2,9,3,6,3,7,1,0,1,0"（V3+DX12+fp16）→ `精度档 fp16=1 fp16_nodes=37 fp16_native=7`；`回退数=1` 且逐条原因：`[V3 GPU] 回退节点 #36 n36 (detect_head): gpu_failure: DetectHead GPU: cls_heads[0] 前向失败或降级: DetectBranch GPU: 层[0] 前向失败: ConvBnSiLU GPU 回退缺少 CPU 输入（推理态）`（已登记为残余 7）。
e/f) 菜单 "2,9,3,13,3,0,1,1,0"（只改第 13 项帧数=3）→ `[配置] V3 帧数: 3`；ESC 返回后连跑两次「开始推理」均 `frame=0/1/2` 三帧、三帧校验和均 `0x9427604722699381522`、`plan_hash` 不变，未重走任何问答。
额外：非法数字 `13→abc`、`14→0` 各打印 `[配置] … 输入非法…回退当前值` 后继续；第 11 项喂 `Z:\nope` 三次 → 每条 `不可用（…）: 目录不存在`、三次后「保持当前值 yolov8n-office」；`--v3 --entry json --model yolov8n-office-old` 仍跑通（37 节点、编译成功、frame=0 校验和 0x9584091927318484525）；`--help` 文案已同步。
锚点：`pwsh -File docs\compose\tools\check_anchors.ps1 -Md docs\开发手册\ai\neural_network\v3\demo.md` → `SCALE=36 OK=36 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`。
git status：仅 `M examples/yolov8_demo/run_yolov8.cpp`、`M docs/开发手册/ai/neural_network/v3/demo.md`（均在允许改清单内）+ 方案文件（本就未跟踪）；构建日志在 `build/d1v2_logs/`（被 .gitignore 忽略）。

## 未完成项
- 库侧 DX12+fp16 下 detect_head(#36) 的 ConvBnSiLU GPU 前向失败（demo 已如实打印回退原因，未改库；是否属 T10.3 质量缺口需父会话/库侧裁定）。
- TTY 真实交互未在本会话实测：只能用管道 fallback（编号菜单 + getline 文本输入）驱动；「当前值」在 TTY 下按控件既有行为显示在底栏（管道 fallback 只印标签，属 `ui::interactive_menu` 既有行为，未改库控件）。
- 同进程先以 RHI-OpenGL 初始化过 compute_context 再切 V3+DX12 时只能回退 CPU（幂等初始化）；未在切引擎时 shutdown 重建上下文，已登记为使用约束（文档 §11.8）。
- 菜单路径不提供 `--image` 真实图片输入（沿用原设计：V3 菜单固定合成输入）；未新增 CLI 设备参数。

## 遗留风险
- DX12 实测依赖工作树中 T10.3 的未跟踪新文件（`v3/run/gpu_executor.*`、`v3/compile/gpu_device_plan.*`）与并行 vk/C8 会话对 compute_context/RHI 的未提交改动；若单独回滚到 d9425474 构建，demo 的 gpu_executor.h include 将不可用。
- 同进程设备初始化幂等：先 GL 后切 DX12 只能回退 CPU（文档已登记），非破坏性但需使用者知情。
- 构建告警均为既有 `onnx_proto.h` C4244（非本次引入）。
- TTY 下的「当前值」显示与按键导航本次只能用管道 fallback 验证，未做真实交互录像。

## 下一步建议
质量轮独立验收：①重跑 b/c/d 三条菜单序列并核对设备自证与 plan_hash/校验和；②复核 `git diff` 无库侧/CMake 改动、无向导残留；③check_anchors 两个文档（demo.md 与 postprocess.md）各跑一次；④若父会话要求，再议「是否为 detect_head fp16 回退补库侧修复」与「CLI 是否加 --device」。回父会话摘要。
