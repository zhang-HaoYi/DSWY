# T10 · DX12 二期（推理 GPU）与 DEMO-UI 终端入口

> 状态：**定稿（2026-11-20）**
> 定稿时间：2026-11-20T19:50+08:00（T10.1 轮）；草案：2026-11-18T23:10+08:00（session-fa25609d-937e-48e8-8afe-2c514fdada57 / s-55ce5208b4）
> 定稿依据：**T10.0 探针实测（2026-11-20；`tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp`，原始日志 `build/t10_probe_logs/`）+ 用户 2026-11-20 裁定**。**本文所有实测数字一律取 19:48 最终批**（`t10_gpu_probe.log`，含 T10.0b 修复后 dense）；该日志文件 mtime 为 **2026-11-20 20:06:48**——dense 质量轮同值复跑覆盖了 19:48 批写出的文件，其 `[THRESH]`/`[SUM]` 数值与 19:48 批**逐字一致**，本文仍按「19:48 批」标注取数批次（§7 抬头同注）。19:06 首轮批为「修复前」对照，不作口径。
> 行号核对基线：**`d9425474`（git main）+ 当前工作树**。其中 `include/AI/neural_network/gpu/shaders/dense_shader.h` 与 `src/AI/neural_network/operators/dense_operator.cpp` 已于 2026-11-20 19:45–19:46 由 **T10.0b** 改动（工作区未提交），**这两份文件的行号按当前工作树**；`include/rhi/{context.h,device.h,buffer_pool.h,directx12/dx12_device.h}` 与 `include/AI/neural_network/compute/compute_context.h` 已由 **T10.2** 于 2026-11-20 20:09–20:59 改动（工作区未提交），行号同按当前工作树；§9.3 已按 2026-11-20 21:20 工作树全量重核（`check_anchors.ps1` MISMATCH=0）。其余行号按 `d9425474`。
> 关系：本文件是 T0–T12 主方案 `docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md` 之后的新二期方案；**主方案保持 T0–T12 历史台账不变**。T12 已于 2026-11-18 按用户裁定收口（性能门缺口作为已知偏离），提交 `d9425474`。
> 路线：T10 内部路线 1（共享 v3/compile、v3/run、v3/registry，严格串行，共享最终质量轮）；DEMO-UI（D1）为路线 2（完全独立，只动 examples）。
> 口径来源：2026-11-18 用户对 T10 八问的裁定 + 2026-11-20 用户对探针数据的九项裁定（落点见 §1 各条与 §4）+ T10.0 只读审计 + `dx12-research` 只读调研。

---

## 0. 目标与范围

T10 = 把 V3 的**推理**执行接到 GPU（**DX12 单后端主路径**），复用同一份 ExecPlan（节点/位图/调度/内存计划），保持 v1/v2 零改动；GPU 与 CPU 的对拍采用**容差门 + 回退位级**；fp16 作为 DX12 原生加速纳入（**部分覆盖**，见 G6）；设备能力由 rhi 新增**通用查询 API** 暴露（现状没有可复用的查询面，见 G8）。

边界（本轮裁定，不得回退）：

| 项 | 裁定 |
|---|---|
| 训练 | **T10 只做推理**。训练 GPU（反向/梯度缓冲/训练→保存→推理闭环）为三期，T10.5 只登记，不属 T10 交付 |
| GL | **能力不足、暂不接**。T10.2 **不扩 GL 能力/行为**（唯一例外是 G3 必需的 `buffer_pool` 签名适配，裁定 a）；后续另立能力补充项（缺 `set_frame_count`、无三队列/跨队列衔接、多帧在途未验，见 G5） |
| VK | 保留注册与图形能力，AI compute **不得选中**（9 处 `not_implemented`，见 G4）。通用 auto 的 vk 位保留（裁定 b），AI 侧靠 `excluded={vulkan}` 排除 |
| 执行器入口 | 不是「只有 `forward(Tensor)`」：多输入节点走 `forward_multi`，而 `concat`/`detect_head` **只有** `forward_multi_device` ⇒ GPU 入口必须按节点输入数分流（§4、T10.3） |
| 帧数据承载 | **不得**把 `GpuOperator::gpu_output_cache_` 当帧数据源（每实例可变状态），帧数据只能经返回值或显式 GPU 槽传递（§4、T10.3） |

**T10 首版交付面**（非训练）：`v3/compile/gpu_*`、`v3/run/gpu_executor.*`、`tests/ai/neural_network/v3/test_gpu_parity_*.cpp`、`docs/开发手册/ai/neural_network/v3/gpu_backend.md`。

**D1 · demo 终端 UI 的 V3 引擎选项**（独立交付项；D1-v2 已完成，见 §6）。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|---|---|---|
| **G1 v1/v2 零改动** | 不改 v1/v2 生产路径可观测行为；共享算子如必须改，只允许「增加后端入口/契约」且 v1/v2 回归全绿 | `git diff --name-only` 不含 `include/runtime/**`、`src/runtime/**`；`t9_v1_v2_outputs_memcmp_identical` 通过（`memcmp_fail=0`）；`test_gpu_*` 全绿 —— 仓内共 **35** 个 `test_gpu_*.cpp`（31 + 第 2 部分新增 4 个 `test_gpu_parity_*` / `test_gpu_dense_backward_dx12`；其中 `tests/ai/neural_network/` 下 **26** 个、`neural_network/v3/` 下 **4** 个）：`ctest -C Release -R "^test_gpu_" --output-on-failure` = **35 条 / 33 Passed / 2 Failed**，除 §1.2 豁免外全 0 退出（2 例为 §1.2 的 GL 侧首现/未定性项，按 G5 豁免）（**2026-11-20 构建前现状**：仅 9 个 `test_gpu_*` 的 Release exe 已构建，`ctest -R "^test_gpu_(dense|conv2d|conv2d_gemm|batch_norm|batch_norm_fp16|backward_tensor|dx12_cbs_silu|activation|batch_recording)$"` **9/9 Passed**；其余 21 个 `test_gpu_*` 由 **T10.4** 补齐构建后纳入本门）。**2026-11-21：35 个 `test_gpu_*` 目标全部构建；`ctest -C Release -R "^test_gpu_"` = 35 条 / 33 Passed / 2 Failed**（第 1 部分批次曾为 31 条 / 29 Passed / 2 Failed，Total 920.12 s，2026-11-21 12:13 批次；12:45 复核批次 908.61 s，批次相关、属环境波动，只作诊断、不作 §8 性能门证据），2 例失败均为 **GL 侧失败、2026-11-21 全量 ctest 首现**（Release），根因**未定性**——GL renderer=`AMD Radeon(TM) 610M`，此前 9/9 台账未区分 Release/Debug、无 Release 历史日志；`test_gpu_batch_norm_fp16` 的 GL fixture 与 `test_gpu_cpu_benchmark` 的 GL 训练发散均在 2026-11-21 全量 ctest 首现；其中 fp16 fixture **若** 11-20 Release 版曾通过则为回归、否则首现（9/9 台账未区分 Release/Debug，两种情形都待定性）；`test_gpu_cpu_benchmark` 属 13 个新建 target，此前从未运行，**不存在「由过转败」**，其 GL 训练发散按首现登记。**豁免依据仍为 §1 G5（GL 能力不足、暂不接入 T10）+ T10 不含 GL 训练（T10.5 三期）**，按 §1.2 新增豁免条款处理、不计入本门失败（**DX12 臂全绿**）；豁免例仍须在 ctest 汇总里如实列出（35 条 / 33 Passed / 2 Failed 全量照登；第 1 部分批次为 31 条 / 29·2）；若后续确认 11-20 Release 曾通过，须另立定性任务** |
| **G2 数值口径 = GPU 容差 + 回退位级** | GPU 通道不承诺位级；**fp32 档**：`max_abs ≤ 1e-4`（**19:48 批**实测最差 **8.34e-7**，余量约 **120×**）**且**良态 `max_ulp ≤ 256`，良态定义 `|ref| ≥ 5e-2`（同批实测 **92**）；**朴素 max_ulp 只打印不设门**（同批实测 6,017,893，全部来自近零元素）。**fp16 档**：`max_abs ≤ 5e-3`（同批实测最差 2.36e-3）；**ULP 只打印不设门**（`ulp@5e-2` 同批 1.77e5~2.36e5、`max_rel` 到 0.52，不得设门）。**参考口径（已定）**：fp16 档**双参考都打印**——CPU fp32 与 GPU fp32；**判定以 CPU fp32 参考为准**，GPU fp32 参考只作归因诊断（分离「fp16 存储/计算误差」与「GPU fp32 基线误差」）。回退到 CPU 的节点与「全 CPU」**逐字节一致**；CPU vs CPU 仍位级。**验收层级（用户 2026-11-20 22:50 裁定，T10.3 首次链级套用后补）**：容差门**只卡算子级**——官方门 = T10.4 的 13 键逐算子对拍；**链级（整网 37 层）`max_abs` 仍设门**（fp32 ≤1e-4；fp16 按算子级口径不设链级门），**链级 `max_ulp` 只作诊断、不设门**（理由：5e-2 处 256 ULP ≈ 9.5e-7，比 1e-4 门紧约 100×，两条子门在链级不自洽）；**fp16 只按算子级验收**（`max_abs ≤5e-3`、ULP 只打印、双参考以 CPU fp32 判定），**链级 fp16 不承诺**（实测累积到 0.25），只记录 + 计数、不当门，混合精度策略另立任务 | T10.4 报告表逐行含列：`op_key / track(fp32|fp16-A|fp16-B) / backend / max_abs / max_ulp / ulp@5e-2 / max_rel / ref_cpu_fp32_max_abs / ref_gpu_fp32_max_abs / 判定`；断言阈值按上面数值；回退档 `memcmp==0`；`git grep -n "1e-4\|5e-3" -- src/ include/`（**路径限定到代码树**，否则会命中 `gpu_backend.md` 自述）证明容差不作为缺省参数泄漏到代码路径；当前基线 11 命中均与 GPU 容差无关（`include/CV/**` 的遮挡 epsilon、`src/AI/neural_network/v3/data/synthetic.cpp` 的退化判据、`src/ai_network/layers/detect_head.cpp` 的噪声 σ、`include/AI/neural_network/inference/async_inference_engine.h` 的 dt_epsilon），T10.4 后不得新增 |
| **G3 后端只做通用抽象** | rhi 侧改动仅限图形 API 通用能力（设备能力查询、buffer/pool 句柄、回退语义）；**不新增 rhi→AI 依赖**；把 `include/rhi/buffer_pool.h` 对 `AI::network::gpu::gpu_tensor` 的依赖解耦为 rhi 通用句柄 | `git grep -n --untracked "AI/" -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan` **零匹配**（2026-11-20 21:20 复跑 exit 1，含未跟踪的 vk 目录）；`include/rhi/buffer_pool.h:45` 起为 `rhi::buffer_handle`，`acquire`（`include/rhi/buffer_pool.h:64`）/`release`（`include/rhi/buffer_pool.h:68`）收发句柄，依赖只剩 `resources.h` + 标准库；`cmake --build build --config Release --target mylib_rhi` + 三后端 lib 全绿；`ctest -R "^test_rhi" --output-on-failure` 除**既有失败豁免**（§1.1-c）与 §1.2 豁免（含 2 条 2026-11-21 首现、未定性的 GL 侧失败）外全 0 |
| **G4 VK 显式占位、不选** | VK 工厂已返回**真实** `vk_context`（`vkGetPhysicalDeviceFeatures2` 填 features），但 `create_shader / create_pipeline_layout / create_graphics_pipeline / create_compute_pipeline / create_command_pool / create_descriptor_pool / create_swapchain / create_render_pass / create_framebuffer` 仍 **9 处 `not_implemented`**（`include/rhi/vulkan/vk_device.h:187` 至 `:238`）⇒ AI compute 跑不了；T10 设备选择一律 `preferred = directx12`（候选 `{dx12, opengl}`，天然不含 vk），并修 C9（G4 落地项见 T10.2） | 设备选择日志必须能打印「`backend=directx12`」；`create_with_fallback(none)` 中「dx12 失败 + vk 已注册」**不得**抛异常穿出 `compute_context::initialize`。**已落地（T10.2）**：`test_rhi_fallback_matrix` 的 `fallback_no_vk_throw` 等 5 段 `=== ALL PASSED ===`（2026-11-20 21:24 复跑）。**2026-11-20 裁定 b**：通用 RHI 的 auto 顺序保留并行 C8 会话的 `{dx12, vulkan, opengl}`（`include/rhi/context.h:523`），**AI compute 恒 `excluded={vulkan}`**（`include/AI/neural_network/compute/compute_context.h:78`），不受通用 auto 顺序影响 |
| **G5 GL 能力不足、暂不接** | GL 单帧 compute+fence 已具备（`begin_batch/end_batch_submit/deferred/wait` + `glFenceSync` + 8 帧槽）；**缺**：`set_frame_count` 未实现（基类返回 false，只有 DX12 override）、队列层无三队列/跨队列按帧在飞登记、多帧在途正确性未验证 ⇒ **T10 只 DX12**，GL 记「能力不足、暂不接」并在设备选择日志标注。**2026-11-20 裁定 a**：门措辞精确为「T10.2/T10.3 的 `git diff` **不含 GL 能力/行为改动**（除 `buffer_pool` 签名适配这一必需项）」——理由：G3 去 AI 依赖必须把抽象基类 `rhi::buffer_pool` 的 `acquire`/`release` 改成收发 `rhi::buffer_handle`，所有实现（含 GL 池）必须跟改签名，否则 G3 无法实现；该适配只换类型签名 + 删 `host_data` 预填，分桶/pending 延迟退役/epoch/LRU/溢出语义逐字未变，**GL 能力/行为仍不纳入 T10** | `docs/开发手册/ai/neural_network/v3/gpu_backend.md` §8.2 写明 GL 三条缺口与「T10 不接」结论；设备选择日志含 `gl=deferred(capability)`；`git diff -- include/rhi/opengl/ src/rhi_opengl/` 只含 `include/rhi/opengl/gl_buffer_pool.h` 的 **22 行变更（11+/11−：签名适配 + 删 `host_data` 预填 + 6 处注释改写）**（`tests/ai/test_gl_command_batch.cpp` 的调用点适配另计），另含 `include/rhi/opengl/gl_resources.h` **2+/2− 纯注释**（注释措辞改为「调用方主机镜像」，无行为改动）——**无越界**，`src/rhi_opengl/**` 零改动；GL 池回归 `test_rhi_buffer_pool` 3/3、`test_gl_buffer_pool_overflow` 5/5 Passed |
| **G6 fp16 进 T10（部分覆盖）** | DX12 原生 fp16 纳入，但 native fp16 源全仓只有 `conv2d`（含 gemm）与 `dense`；`conv_bn_silu` **显式拒绝 fp16**（`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:338` 起，cbs 无 fp16 变体）⇒ fp16 档是**部分覆盖**：有 native 源的键跑 fp16 双轨，其余键走 fp32 并**计数**。**fp16 两轨必须显式钉住**：A 轨 `fp16_legacy_fp32=true`（fp32 算 + fp16 存），B 轨 `g_dx12_native_fp16_avail_override=1` 强制 native；不钉则 DXC 可用时 A 会自动选 native、两轨同值（首轮实测即如此）。DXC/设备不支持时回退 fp32 并计数 | 对拍报告含 `track=fp16-A / fp16-B` 两行且两者数值**不得恒等**（恒等 ⇒ 轨道未钉住，FAIL）；计数列 `fp16_unsupported_keys`（应包含 `conv_bn_silu`）与 `fp16_native_keys`（应恰为 `conv2d`、`dense`）；`tests/ai/neural_network/v3/test_gpu_parity_fp16.cpp` 断言两轨开关已置 |
| **G7 plan_hash 台账不变** | `PlanNode.backend` 等后端字段**不入 canonical_json/plan_hash**（先例 `block_kernel_kind`，`include/AI/neural_network/v3/compile/exec_plan.h:50`）。**台账更正**：`dc1972e3b1876bbb` 是 `test_plan_repro` 的**合成图**基线（`repro_synth`：conv→bn→silu→conv→silu，budget=4），**不是 office 计划**。office 未融合计划按注册表口径记：demo（含七步处理器规则）`041c8bda42cf7007`、parity 注册表 `bb0067336ec62d80`、不含 onnx 规则 `9e329b572655bcbb`；且 **`thread_budget` 参与 hash**（`bitmap_version` 内含 `budget=` 且进 `canonical_json`；D1 实测 `threads=4 → 041c8bda42cf7007`）。**D1-v3 口径（2026-11-21 两段裁定，后者覆盖前者）**：先撤「线程预算」UI 改固定 4；再经用户 2026-11-21 裁定——`derive_bitmap()` 的 `blocks = min(ceil(cost/kGrain), budget)`（src/AI/neural_network/v3/compile/exec_plan.cpp:156-158）使 budget **同时是单节点列块并行上限**，故 demo 侧编译预算改为**运行期池核心线程数**（`v3_demo_thread_budget`，examples/yolov8_demo/run_yolov8.cpp:1775 声明、:3466 定义；本机 32 主 64 副），`plan_hash` 随预算变化——**实测新值 `3438dcde6ccf0240`**（`bitmap_version=0dd58424a8453268`）；`041c8bda42cf7007` **降级为 tests `--threads 4` 验收台账**（该目标缺省 4 不变）。可复现口径 = **同机同池配置下可复现**；输出帧校验和 `0x9427604722699381522` 在 budget=4 与 32 下实测一致（位级不变）。tests 侧 `test_v3_acceptance --entry onnx --threads 4` 仍断言该台账值 | **门**：①`test_plan_repro` **4/4** 仍回 `dc1972e3b1876bbb`；②office 计划在**同一注册表 + 同一 thread_budget** 下，加 `backend` 字段前后 `plan_hash()` **逐字节不变**（三值各测：`041c8bda42cf7007` / `bb0067336ec62d80` / `9e329b572655bcbb`）。③**D1-v3 门**：`test_v3_acceptance --entry onnx --threads 4` 打印 `[ACCEPT] PASS office_plan_hash: 实测=041c8bda42cf7007 台账=041c8bda42cf7007`；demo `--v3 --model yolov8n-office` 启动日志打印 `budget=32` 与 `plan_hash=3438dcde6ccf0240`（台账 041c 只由 tests `--threads 4` 断言）。复现命令见 §9.4 |
| **G8 设备能力 = 新增 API（不是「暴露已有」）** | 现**无** feature level（只在 `dx12_context` 内部查完即弃）、**无** adapter 真名（`dx12_device::get_device_info()` 把 name 填成占位 `"DirectX 12 Device"`）、**无** fp16 设备能力、**无** compute queue 查询；`device_info` 只有 name/workgroup/SSBO/显存，且探针实测 `max_storage_buffer_size=0`、`dedicated_video_memory=0`（未上报）；DX12 成功路径无任何日志。⇒ T10.2 必须**新增**通用能力查询 API，用例据此 skip/硬失败，不靠环境猜测 | **已落地（T10.2）**：`tests/rhi/test_device_caps.cpp` 4/4 PASSED（2026-11-20 21:22 复跑），`[CAP] device_info: backend=3 name="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248`；`supports_capability` 9 键由 `device_info` 派生、未知键 false；无 DX12 机器行为按 §1.1-d 分级（对拍/bench 硬失败、普通单测 skip(77)） |
| **G9 构建/性能纪律** | 只定向 target，禁全量/`--clean-first`；机器不干净时性能只作相对指标并记录环境；不达标不改阈值、不挑窗 | 构建日志只含 `--target <name>`；性能证据必须含两干净窗 + `powercfg /getactivescheme` 前后取值 + `[BENCH-ENV]` 行（`tests/ai/neural_network/bench_inference_v1v2.cpp:375` 打印）；不达标只记录环境，由用户裁定 |

**§1.1 用户 2026-11-20 补充裁定（5 条；落点见括号）**

| # | 裁定 | 落点 |
|---|---|---|
| a | **G5 措辞**改为「不含 GL **能力/行为**改动（除 `buffer_pool` 签名适配这一必需项）」；理由：这是 G3 去 AI 依赖的唯一可行接口适配，GL 能力/行为仍不纳入 T10 | §1 G5、§2 GL/rhi 行、§5 R1、§10 已关闭项 |
| b | **auto 的 vk 位**：保留并行 C8 会话的 `{dx12, vulkan, opengl}`；写明「AI compute 恒 `excluded={vulkan}`，不受通用 RHI auto 顺序影响」 | §1 G4、§2 VK 行、§4、§9.3 |
| c | **既有失败豁免**：`test_rhi_dx12` 2 例（`vector_add (3,34)`、`grayscale (3,37)`，`error X3000`）与 `test_gl_command_batch` 的 `f.batch_release_reacquire` 列为既有失败豁免，不计入门；依据与同根因见 §1.2 | §1 G3、§1.2、§5 R1/R2/R4、§10 |
| d | **无 DX12 机器分级**：对拍/bench 类**硬失败**（非 0 退出）；普通单测 **skip(77)** 并打印原因 —— 写成可判定门，替换 §10 原「需裁定」 | §10-6、`gpu_backend.md` §10 第 2 行 |
| e | **验收机型固定**：本机 `NVIDIA GeForce RTX 5060 Laptop GPU` + 当前驱动，每轮 `[BENCH-ENV]` 取证；换机则旧数据作废重测 | §10-5（`[BENCH-ENV]` 取证协议另见 §8） |

**§1.2 失败豁免证据（裁定 c；前两行日志均早于 T10.2；后两行为 2026-11-21 首现的 GL 侧失败（未定性，豁免不计门））**

| 用例 | 现象 | 既有证据 / 首现证据 |
|---|---|---|
| `test_rhi_dx12` 2 例：`vector_add`（`Shader@…(3,34)`）、`grayscale_conversion`（`Shader@…(3,37)`），`error X3000: syntax error: unexpected token ':'` | 5/7 Passed（其余 5 例 OK） | `build/tests/rhi/Testing/Temporary/LastTest.log`（2026-11-15 15:44:38）第 309/326 行同列 X3000；`include/rhi/directx12/README.md:697`（2026-08-21 确认在案） |
| `test_gl_command_batch` 的 `cmd_batch_fixture.batch_release_reacquire` | 8 例 7 过 1 失败，2 条断言同签名：`首个不一致 @idx=0 actual=0.000000 expected=0.313153` | `build/_p1_cmb_base.log`（2026-10-09 22:42:23）第 89-103 行**逐字相同**（同 actual/expected、同两条断言） |
| `test_gpu_batch_norm_fp16` 的 `fp16_bn_gl_fixture.bn_inference_on_vs_cpu_gl`（GL fp16 推理包络；2026-11-21 全量 ctest 首现） | 同 target 9 例中 **8 例过**（含 DX12 原生 fp16），只此 1 例失败：`[bn_inf(GL)] n=8192 max_ratio=1.39491 超限=500/8192` —— bound≈**8.7e-5**，实际误差≈**1 个 half ulp**（fp16 在该量级的量化步长本身） | 该 exe 为 **2026-11-20 20:25** 由 T10.2 产出的构建产物；T10.4 第 1 部分**未改其源码、未改任何阈值**；500/8192 元素仅超 bound 1.39× ⇒ **候选解释**是 GL 侧中间量（x̂ 写端）量化包络缺口（**未定性**），不是 DX12 实现差异 |
| `test_gpu_cpu_benchmark`（GL **训练**臂） | loss 第 0 轮 **28.879** → **245.57** 并平台化；断言 `rel<0.5` 与 `gpu.last<gpu.first-1.0` 双失败；**同一断言**在 `test_gpu_cpu_benchmark_dx12` 通过（**367 s**，断言全过） | 根因含 cwd：两 bench 用仓库根相对路径加载 `examples/ai_cli/tools/res/datasets/123.ndjson`，已用 `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}` 修（`tests/ai/neural_network/CMakeLists.txt` 的 `set_tests_properties`），**未改断言**；修 cwd 后 dx12 臂转绿、GL 臂才暴露训练发散。GL 设备实测为 `AMD Radeon(TM) 610M`，DX12 臂走 `NVIDIA GeForce RTX 5060 Laptop GPU` |

**首现与未定性（2026-11-21；证据边界）**：后两行 **不是「既有」**——它们是 **2026-11-21 全量 ctest 首现**（Release）。此前 9/9 台账（2026-11-20）的命令 `ctest -R "^test_gpu_(dense|conv2d|conv2d_gemm|batch_norm|batch_norm_fp16|backward_tensor|dx12_cbs_silu|activation|batch_recording)$"` **没有 `-C Release`**（VS 多配置生成器缺省 Debug）⇒ 无法断言 11-21 前 Release 版该例通过；且同一 exe、GL 源码未变却由过转败，存在**并行会话 GL/rhi 未提交改动**或 **GL 设备差异**（本机 GL renderer 实测 `AMD Radeon(TM) 610M`）导致回归的可能，**未定性**。**豁免依据仍为 §1 G5（GL 能力不足、暂不接入 T10）+ T10 不含 GL 训练（T10.5 三期）**，不计入 G1 失败，但必须在 ctest 汇总如实列出；**若后续确认 11-20 Release 曾通过，须另立定性任务**。

**两条 2026-11-21 新增豁免的依据**：`test_gpu_batch_norm_fp16` 的 GL 例与 `test_gpu_cpu_benchmark` 的 GL 训练臂都属 **§1 G5「GL 能力不足、暂不接」**；且 **T10 不含 GL 训练**（训练 GPU 属 **T10.5 三期**，见 §0 边界与 §6 T10.5）⇒ **不计入 §1 G1 失败**（G1 门按「除本节豁免外全绿」判）。但**必须在 ctest 汇总里如实列出**：全量输出照登 `35 tests / 33 Passed / 2 Failed`（第 1 部分批次为 `31 tests / 29 Passed / 2 Failed`），不得删行、不得改 `SKIP`、不得改阈值。DX12 臂（13 键 GPU 用例 + `test_gpu_cpu_benchmark_dx12`）**全绿**。

**同根因说明**：上述 X3000 与 `dense` 修复前的 `(3,33)` 是**同一根因**——GLSL→HLSL 翻译器的 `[numthreads]` 就地替换缺陷（`include/rhi/directx12/dx12_shader.h:587` 的 `hlsl.replace` 把属性挂到首个资源声明），`error` 的列号随首个资源名长度精确位移（`Input`=5→33、`InputA`=6→34、`InputRGBA`=9→37）。T10.0b 以手写 HLSL 绕开，**未改翻译器**；是否单开一轮修翻译器（修好即解除本豁免）仍是开放项（§10-2）。

## 2. 当前基线与目标

| 指标 | 现状（2026-11-20 实测/核对） | 目标 |
|---|---|---|
| V3 执行后端 | 纯 CPU；`PlanNode` 无 backend 字段；注册表 `backends` 恒 `{"cpu"}`（`src/AI/neural_network/v3/compile/lower.cpp:59`、`:234`）；执行器固定 `op->forward`（`src/AI/neural_network/v3/run/executor.cpp:952`）与 `forward_multi`（`:972`，内联路径 `:1145`/`:1156`） | plan 节点后端可选 dx12；单帧 GPU 全链跑通；回退显式计数 |
| GPU 家底 | v1 **12** 个注册表键有 GPU 入口（`concat`/`detect_head` 只有 `forward_multi_device`）；`include/AI/neural_network/gpu/shaders/` 下 **15** 个着色器头 + `fp16_select.h`（共 16 个 .h）；**31** 个 `test_gpu_*.cpp`（`tests/ai/neural_network/` 下 26 个）；AI 批处理在任何后端都走软 `gl_submitter` | 复用 v1 数值内核与着色器资产；V3 按 13 个注册表算子键对拍 |
| 数值口径 | T9 位级 + 融合 C2 例外（`max_abs ≤ 2e-5` 且良态 ULP ≤ 8）；GPU 通道**未设门**（探针前只有 `max_diff<1e-4` 的零散用例） | GPU 容差门（fp32/fp16 分档，§1 G2）+ 回退位级 |
| 设备能力 | **T10.2 已落地（2026-11-20）**：`device_info` 尾部追加 8 字段（`include/rhi/device.h:35` 结构；`backend` `include/rhi/device.h:50`、`feature_level` `include/rhi/device.h:53`、`feature_level_name` `include/rhi/device.h:55`、fp16 三层 `include/rhi/device.h:61` / `include/rhi/device.h:62` / `include/rhi/device.h:63`、`compute_queue_count` `include/rhi/device.h:65`），`supports_capability` 9 键（`include/rhi/device.h:232`），`context_factory::probe_backend` / `probe_backends`（`include/rhi/context.h:303` / `include/rhi/context.h:360`）；本机实测 adapter `NVIDIA GeForce RTX 5060 Laptop GPU`、`feature_level=12_2`、fp16 native 1(dev=1,compiler=1)、compute_queue=1、ssbo=1099511627775、vram=8281653248；DX12 成功路径打印一行能力摘要日志（`include/rhi/context.h:589`） | 已达成（`test_device_caps` 4/4）；DX12→CPU 明确回退；VK 由调用方显式占位（`excluded={vulkan}`） |
| VK | 工厂返回真实 `vk_context`；**9** 处 `not_implemented` 仍在（`include/rhi/vulkan/vk_device.h:187` 至 `:238`）。**C9 已修（T10.2）**：旧「已注册 vk 失败 ⇒ 不回退、直接抛 `rhi_error`」特判（`vk_no_fallback`）已删除（**代码树** `include/`、`src/`、`tests/` 零命中，判据 `git grep -n "vk_no_fallback" -- include/ src/ tests/` 无输出），`select_with_report` 对 excluded/未注册/create 异常/空 ctx/initialize 失败逐候选记原因后 `continue`（`include/rhi/context.h:421`，排除分支 `:437`）。Windows 通用 `auto` 候选 `{dx12, vulkan, gl}`（并行 C8 会话，`include/rhi/context.h:523`；裁定 b），`preferred=directx12` 候选 `{dx12, opengl}` 天然不含 vk（`:538`）；AI compute 传 `excluded={vulkan}`（`include/AI/neural_network/compute/compute_context.h:78`）并在选择期 try/catch 降级 `available()==false`（`include/AI/neural_network/compute/compute_context.h:83`） | 已达成：vk 不挡路、不抛穿；AI compute 永不选 vk |
| GL | 单帧 compute+fence 具备；**缺** `set_frame_count`（基类默认 false，仅 DX12 override）、无三队列/跨队列衔接、多帧在途未验 | T10 不接 GL，记「能力不足」；T10.2 仅为 G3 必需动过 `include/rhi/opengl/gl_buffer_pool.h` 的 `buffer_pool` 签名（裁定 a），能力/行为零改动 |
| rhi 分层 | **已解除（T10.2）**：`include/rhi/buffer_pool.h:45` 新增 `rhi::buffer_handle`（`shared_ptr<rhi::buffer>` + `element_count`=字节/4），`acquire`（`include/rhi/buffer_pool.h:64`）/`release`（`include/rhi/buffer_pool.h:68`）收发句柄；依赖只剩 `resources.h` + 标准库（旧 `AI/network/gpu/gpu_backend.h` include 已删） | 已达成：rhi 不再依赖 AI；通用 buffer/pool 句柄 |
| 显存计划 | `plan.memory` 对 office **恒为 0**（两前端不传 shape ⇒ 槽全 dynamic，`peak_bytes=0`、`arena_bytes=0`），`memory_plan.md` §5 已承认；实测口径须走三路：`compute_context::query_vram()` 前后差（`include/AI/neural_network/compute/compute_context.h:232`）+ `buffer_pool()`（`include/AI/neural_network/compute/compute_context.h:192`）的 `stats_summary()`（`include/rhi/buffer_pool.h:162`）+ 几何推算 | 帧 GPU 槽与 plan 逻辑槽一一对应；显存验收按三路并列，**预算按实测 4× 放大并接受释放后池驻留** |
| AI 批处理队列 | 所有后端都用软 `gl_submitter`（`include/rhi/compute_shader.h:1752` 的 `frame_slot::queue` 默认构造 ⇒ `include/rhi/command_queue.h:609` 的 `gl_submitter`）；`dx12_submitter` **只在 tests 构造** | 记录事实；T10 不改队列层（差距是 AI 路径整体的，不是 GL 独有） |
| 性能门 | 三臂 bench 已有 `--device rhi` 臂（`tests/ai/neural_network/bench_inference_v1v2.cpp:270`）；机器近期不干净 | 相对指标 + 两干净窗；GPU 吞吐/延迟判定口径见 §8 |
| demo UI | 无参数进 V1/V2/V3 同一菜单；V3 是「配置参数 → 推理引擎」的第三选项（D1-v2，不再是独立向导）；CPU 路径 `plan_hash=041c8bda42cf7007`、DX12 设备自证 + `gpu_nodes=37` 实测 | D1-v2 已完成 |
| 探针 | T10.0 已完成（取 **19:48 批**，含 T10.0b 修复后 dense）：真机 RTX 5060 Laptop，DX12 12_2、fp16 native(DXC) 可用、compute queue=1、debug layer OFF、VRAM 7130 MB；13 键 × 多 shape × 3 轨 = 73 行，`OK=69 / SKIP=3(conv_bn_silu fp16) / N/A=1(dfl_anchor)`、**无 GPU-FAIL**，`hard_failures=0`；dense 六行全 `OK`（该日志文件 mtime 2026-11-20 20:06:48 = 同值复跑覆盖，数值与 19:48 批逐字一致，见 §7 抬头） | 数据齐，可定稿 |

## 3. 明确不做

- 不做训练 GPU（反向/收敛/保存→推理）——三期，单独方案（T10.5 只登记）。
- 不实现 Vulkan compute；VK 只占位，不进入 AI compute 选择。
- **不做 GL**（T10.2 不扩 GL 的**能力/行为**；仅为 G3 必需改动 `buffer_pool` 签名，裁定 a）：能力补齐另立项。
- 不做多 GPU / crossfire / 分布式。
- 不做纹理化 NCHW（AI GPU 数据只有 storage buffer；`upload_data` 不支持 mip>0）。
- 不改 v1/v2 生产行为；不改 `runtime/**`、`thread_pool.*` 的语义。
- 不把 GPU 容差放宽到「能过就行」：阈值已由探针数据 + 用户裁定钉死（§1 G2），不得在实现轮调整。
- 不在 T10 内改 AI 批处理的队列层（`gl_submitter` → `dx12_submitter` 属另一项，见 T10.4 只登记观测口径）。
- 不在本方案内做 CI/非 Windows 门禁（仓内无 `.github`；DX12 目标 Windows-only）。

## 4. 关键决策

- **后端字段进 plan、不进 hash**：`PlanNode.backend`（`"cpu"`/`"dx12"`）由 `OperatorDesc::backends`（`include/AI/neural_network/v3/registry/registry.h:95`）+ 成本模型在编译期定；与 `block_kernel_kind` 同款先例，避免破坏既有 `plan_hash` 台账（G7）。
- **GPU 槽 = plan.memory 槽**：帧结构 = `vector<Tensor>`（CPU）+ 可选 `vector<GpuTensor>`（GPU），槽号/别名沿用 `plan.memory`；不引入第二套编号。
- **权重编译期一次上传**：`bind_weights` 后逐节点 `warm_prologue_params`（`include/AI/neural_network/gpu/gpu_operator.h:119`），帧内不再上传；跨帧共享。
- **帧数据承载 = 返回值 / 显式 GPU 槽，禁读 `gpu_output_cache_`**：`gpu_output_cache_` 是每实例可变成员（`include/AI/neural_network/gpu/gpu_operator.h:226`），`run_gpu_forward` 入口失效、成功处覆写（`:63`）。探针「算子级两帧」实测 PASS（`cache_points_frame2=1`，第一帧结果在第二帧后仍正确），但那只是在**顺序两帧 + 每帧立刻下载**下的结果，不能推出跨帧读缓存安全 ⇒ T10.3 必须用返回值/显式槽承载帧数据。
- **执行器按输入数分流 GPU 入口**：单输入 → `forward_device`；多输入 → `forward_multi_device`。`concat`/`detect_head` 没有 `forward_device`，漏分流会直接漏两键（§6 T10.3）。
- **回退路径 = 现 CPU 路径**：对同一 `Tensor&` 调 `op->forward` / `forward_multi`，因此回退 vs 全 CPU 天然位级；只需显式声明 + 计数（先例 `block_kernel_fallback_nodes`）。
- **rhi 回退语义单一实现（T10.2 落地）**：`select_with_report` 是唯一候选链实现（`include/rhi/context.h:421`，排除分支 `:437`），`create_with_fallback` 保旧「不抛、全败 `nullptr`」契约（`include/rhi/context.h:392`），`create_with_fallback_or_throw` 全败抛 `rhi_error` 且文案含候选链与逐候选原因（`include/rhi/context.h:406`）；「排除 vk」是**调用方语义**（`excluded`，`include/AI/neural_network/compute/compute_context.h:78`），不是 rhi 特判——rhi 的 auto 顺序仍由 `build_candidates` 的平台优先级决定（auto `candidates` 列表，`include/rhi/context.h:523`，裁定 b）；设备选择成功/失败各打一行结构化日志（`log_selection`，`include/rhi/context.h:565` / `capability_summary`，`include/rhi/context.h:589`）。
- **GPU 异常一律降级为「该节点回退 CPU + 计数」，绝不崩**：`dense` 在 T10.0b **修复前**于 DX12 抛 `着色器编译失败 … X3000` 且 `GpuOperator` 不捕获 ⇒ 进程 `0xC0000409` 终止（19:06 探针批实测；19:48 批已随 T10.0b 转 OK，但异常路径仍需兜底）。执行器现已有 `try/catch`（`src/AI/neural_network/v3/run/executor.cpp:953`/`:973`），但语义是「帧失败（V3R1003）」；T10.3 要把 GPU 分支的 catch 改为「回退 CPU 再试 → 成功则计数、失败才帧失败」。**注意**：解释器路径 `src/AI/neural_network/v3/run/interpreter.cpp:66` 无 try/catch，GPU 只走执行器，不动解释器。
- **fp16 两轨显式钉住**：A 轨 `rhi::fp16_legacy_fp32 = true`；B 轨 `rhi::g_dx12_native_fp16_avail_override = 1`。DXC 可用时不钉 ⇒ A 自动走 native、A/B 同值。
- **显存口径三路并列**：`compute_context::query_vram()`（`include/AI/neural_network/compute/compute_context.h:232`）+ `device_limits()`（`include/AI/neural_network/compute/compute_context.h:214`）+ `buffer_pool()`（`include/AI/neural_network/compute/compute_context.h:192`）的 `stats_summary()`（池接口在 `include/rhi/buffer_pool.h:162`；**其 `bytes` 只含 free+pending、不含活跃缓冲**）+ 几何推算；**预算按实测放大 4× 并接受释放后池驻留**（实测：单帧 +32.9 MB vs 几何 7.8 MB、两帧 77.4 MB、释放后池驻留 46 MB 不回落）。
- **性能相对化**：机器近期不干净；性能门用同窗相对指标（GPU vs CPU、三臂），两干净窗；不达标只记录环境，不改阈值/不挑窗（§8）。
- **GL 不预设纳入**：审计结论是「能力不足」，T10 只 DX12（G5）。

## 5. 风险

| # | 风险 | 证据（探针/审计实测） | 缓解 |
|---|---|---|---|
| R1 | ~~rhi 反向依赖 AI~~ **已解除（T10.2，2026-11-20）** | 旧状态：`include/rhi/buffer_pool.h:32` include `AI/network/gpu/gpu_backend.h`、`:43`/`:47` 以 `gpu_tensor` 收发。现状：`include/rhi/buffer_pool.h:45` 起为 `rhi::buffer_handle`，`acquire`（`include/rhi/buffer_pool.h:64`）/`release`（`include/rhi/buffer_pool.h:68`）收发句柄，include 只剩 `resources.h` + 标准库；`git grep -n --untracked "AI/" -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan` exit 1 零匹配 | 已达成。**残留**：GL 池签名适配属 G3 必需（裁定 a）；AI 侧调用点已适配（`tests/ai/test_gl_command_batch.cpp:440` 的 `release(rhi::buffer_handle{…})`）；并行 vk 会话若再改 `vk_buffer_pool.h` 需保留句柄签名 |
| R2 | ~~VK 占位 + C9 不回退~~ **已修（T10.2，2026-11-20）** | `include/rhi/vulkan/vk_device.h:187` 起 9 处 `not_implemented` 仍在（AI compute 仍排除 vk）；C9 旧特判 `vk_no_fallback` 已删除（**代码树** `include/`、`src/`、`tests/` 零命中；文档自身提及该 token 不计）；现逐候选回退（`include/rhi/context.h:421`），`create_with_fallback` 全败返 `nullptr`（`include/rhi/context.h:392`）；auto 候选 `{dx12, vulkan, gl}`（`include/rhi/context.h:523`，裁定 b） | 已完成：`fallback_no_vk_throw` 等 5 段矩阵用例 `=== ALL PASSED ===`；AI compute `excluded={vulkan}`（`include/AI/neural_network/compute/compute_context.h:78`） |
| R3 | GL 能力不足 | 缺 `set_frame_count`（`include/rhi/context.h:143` 默认 false，仅 `include/rhi/directx12/dx12_context.h:626` override）；无三队列；在途帧未验 | G5 不接 GL，写进 `gpu_backend.md` §8.2 |
| R4 | ~~dense 在 DX12 完全不可用~~ **已修复（T10.0b，2026-11-20 19:45–19:46）** | 修复前（19:06 批）6 档全 `GPU-FAIL`：`error X3000: syntax error: unexpected token ':'`（`Shader@…(3,33)`）。根因一句话：GLSL→HLSL 翻译把 `[numthreads]` 挂到**首个资源声明**上（dense GLSL 的 `layout(local_size_x = 256) in;` 被就地改写成 `[numthreads(256, 1, 1)]`，而该行在 buffer 声明之前 ⇒ 属性落到资源声明；翻译器实现见 `include/rhi/directx12/dx12_shader.h:587` 的就地 `replace` + 删尾随 `in;`）⇒ fxc 报 `(3,33) X3000`。T10.0b 以**手写 HLSL** 解决（`dense_shader.h` 新增 9 个 `k_dense_*_hlsl`，四调用点按 `ctx.backend()` 选源），**未改翻译器**。19:48 批复跑：dense 六行（2 shape × 3 轨）全 `OK`——fp32 `max_abs` 8.34e-7 / 良态 ULP 92；fp16-A 2.01e-3、fp16-B 2.13e-3 | 已完成。**遗留**：①翻译器未修 ⇒ 其它 GLSL 若同样把 `layout` 写在首个资源声明前仍会踩（`attention` 的 4 个 dense-着色器调用点即同型，见 §10-2 与 `gpu_backend.md` §8.1）；该缺陷的既有失败已按裁定 c 豁免（`test_rhi_dx12` 的 `(3,34)`/`(3,37)`，见 §1.2）；②执行器侧「GPU 异常 → 回退 CPU + 计数」仍须 T10.3 补（R5） |
| R5 | GPU 异常终止进程 | 探针首轮整进程终止（dense）；执行器现有 catch 只把节点判失败 | §4 决策：GPU catch → 回退 CPU + 计数；`gpu_backend.md` 写承诺 |
| R6 | 在途帧 + 算子缓存踩踏 | `gpu_output_cache_` 每实例可变（`include/AI/neural_network/gpu/gpu_operator.h:226`）；探针两帧 PASS 但只覆盖「顺序两帧 + 立刻下载」 | 先 `max_inflight=1`；T10.3 用返回值/显式槽；`max_inflight=2` 单独用例 |
| R7 | 显存低估 | 实测单帧 +32.9 MB ≈ 几何 4×；释放后池驻留 46 MB；`stats_summary` 的 `bytes` 不含活跃缓冲；office `plan.memory=0` | 三路并列口径 + 4× 预算；写入验收口径（T10.4） |
| R8 | fp16 覆盖不足与轨道同值 | 只有 `conv2d`/`dense` 有 native 源；`conv_bn_silu` 拒绝 fp16（`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:338`）；DXC 可用时 A 轨自动 native ⇒ 两轨同值 | G6：显式钉轨 + 分键计数 + 断言两轨不同值 |
| R9 | 多输入节点漏键 | `concat`/`detect_head` 只有 `forward_multi_device`（`src/AI/neural_network/operators/concat_operator.cpp:532`、`src/AI/neural_network/operators/detect_head_operator.cpp:1100`） | T10.3 按输入数分流；13 键双向集合断言（缺一即 FAIL） |
| R10 | 构建/链接静默退 CPU | `mylib_rhi` 不链后端；靠 exe WHOLE_ARCHIVE 拉注册 | 新目标照抄 parity/probe 链接配方（`tests/ai/neural_network/CMakeLists.txt:2746`）；设备自证打印 |
| R11 | 机器不干净/无 CI | 性能读数漂移；DX12 Windows-only | §8 相对指标 + 环境取证；两干净窗；无 DX12 机器行为按 §1.1-d 裁定分级（对拍/bench 硬失败、普通单测 skip(77)） |
| R12 | 复用 `gl_submitter` 的三队列缺口被误读为 GL 独有 | `include/rhi/compute_shader.h:1750` 起 `frame_slot` 内的 `command_queue` 是默认构造 + `include/rhi/command_queue.h:609` 默认构造 ⇒ 所有后端都走软实现；`include/rhi/directx12/README.md:345` 明示「生产批处理路径仍走 `gl_submitter`」 | 口径统一写成「AI 路径整体未接三队列」，不作为 GL 的独有缺口；T10 不改队列层 |
| R13 | plan_hash 台账被误记 | `dc1972e3b1876bbb` 是 `repro_synth` 合成图（`tests/ai/neural_network/v3/test_plan_repro.cpp:58`）而非 office；office 按注册表分三值；`thread_budget` 进 hash（`src/AI/neural_network/v3/compile/exec_plan.cpp:167`） | G7 按新台账 + 复现命令（§9.3） |

## 6. 任务分解（T10 内部路线 1 串行；D1 路线 2）

### T10.0 · 探针（**已完成 2026-11-20**；只读/测试代码，不改生产）

**改动意图：** 用最小探针取得阈值与后端取舍所需的数据。
**涉及范围：** `tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp`（约 1850 行）+ `tests/ai/neural_network/v3/probe/CMakeLists.txt`（target `t10_gpu_probe`，`EXCLUDE_FROM_ALL`、**无 `add_test`**）+ `tests/ai/neural_network/CMakeLists.txt:2834` 纯追加 `add_subdirectory`。
**质量门（已验收）：**
- [x] 设备矩阵（dx12/vk/gl 注册与可用性、feature level、fp16/DXC、compute queue、adapter、VRAM）
- [x] 13 键 × 多 shape × {fp32, fp16-A, fp16-B} 的 `max_abs/max_rel/分档 ULP` 表（无 GPU 实现/不可测键显式标注）
- [x] inflight 缓存复用行为有确定性结论
- [x] GL batch/fence 审计结论（可承载部分 + 缺什么）
- [x] 不改生产源码（`git status` 仅新增 probe 目录 + 11 行纯追加）

### T10.0b · dense 的 DX12 着色器缺口（**已完成 2026-11-20 19:45–19:46**；前置 T10.3）

**改动意图：** 补上 `dense` 在 DX12 的 HLSL 源与选择点，使 `dense` 的 GPU 前向在 DX12 可用（修复 R4）。
**涉及范围（已落地）：** `include/AI/neural_network/gpu/shaders/dense_shader.h:409`（新增 **9** 个 `k_dense_*_hlsl`：fp32 forward 在 `:409`，反向三核 bwd_input/bwd_weight/bwd_bias 在 `:443`/`:476`/`:509`，fp16-A 同四核在 `:537`/`:589`/`:636`/`:677`，native forward 在 `:711`）、`src/AI/neural_network/operators/dense_operator.cpp:407`（四个 `pick_shader` 调用点 `:401-409`/`:574-580`/`:625-631`/`:675-681` 的 `dx12` 实参改为 `ctx.backend() == rhi::backend_type::directx12`；forward 判在 `:407`、反向三核判在 `:580`/`:631`/`:681`，与 `conv2d` 同型）。`attention` **不在本任务范围**（不在 13 键内，只在 `gpu_backend.md` §8.1 记为同型已知缺口）。
**质量门（已验收）：**
- [x] `dense` 在 DX12 上 `forward_device` 成功：`build/t10_probe_logs/child_key_dense.log` 六行（2 shape × 3 轨）由 `GPU-FAIL` 全变 `OK`；19:48 汇总 `[SUM] OK=69 / SKIP=3 / N/A=1`、`hard_failures=0`、无 `GPU-FAIL`
- [x] `dense` fp32 档过 G2 的 fp32 门：`max_abs` 8.34e-7（≤1e-4）、良态 `max_ulp` 92（≤256）；fp16-B 档 `max_abs` 2.13e-3（≤5e-3）、fp16-A 2.01e-3
- [x] 反向三核（input/weight/bias）的 `pick_shader` 同步改判（`:574-580`/`:625-631`/`:675-681` 均按 `ctx.backend()`）；v1 GPU 反向回归 `ctest -R "^test_gpu_dense"` 见下「证据边界」
- [x] 「补不上则显式回退 + 计数」分支**不再触发**（dense 已可跑）；该兜底语义仍保留给 T10.3 的 GPU 异常路径（R5/§5）
- [x] 定向构建只跑 `--target t10_gpu_probe`（及其依赖 `mylib_ai_neural_network`）；19:48 批产出该 exe 并跑通，无全量/`--clean-first`

**证据边界（2026-11-20 21:20 更新）：** T10.1 定稿/修复轮是**文档只读轮，未构建、未跑 ctest**，当时第 3、5 门没有本机文件证据。**这两门已由 T10.2 补齐**：①门 3 的 `test_gpu_dense`（含反向回归）在 T10.2 质量轮实跑通过——`test_gpu_dense` 2/2（`build/Testing/Temporary/LastTest.log`，2026-11-20 20:56；**该日志只含 `test_gpu_dense` 一个 GPU target**）；9 个代表用例合计 **9/9** 系由 T10.2 质量轮**逐 target 独立复跑**补证（9 个 target 各 EXIT=0），不以该 LastTest.log 为来源；②门 5 的定向构建由 T10.2 修复轮补齐：`test_gl_command_batch`/`test_device_caps`/`test_rhi_fallback_matrix`/`test_rhi_buffer_pool`/`test_gl_buffer_pool_overflow`/`test_dx12_buffer_pool`/`test_rhi_vk_buffer_pool`/`test_gpu_dense` 共 8 个定向 target + `mylib_rhi_dx12`/`mylib_rhi_opengl`/`mylib_rhi_vulkan` 三库全部产出、无 error C/LNK（exe 时间戳 20:51–20:56）。

**T10.4 已补齐（2026-11-21）**：其余 **21** 个 `test_gpu_*` 的 Release exe 已由 T10.4 第 1 部分全部构建（构建前 30 target/17 exe ⇒ **31 target/31 exe**；`ctest -R "^test_gpu_"` = **29 Passed / 2 Failed**，2 例 GL 侧失败按 §1.2 豁免），§1 G1 的「`test_gpu_*` 全绿」门（现 35 个；本批次为 31 个）据此判为「**除 §1.2 豁免外全绿**」，详见 §6 T10.4。

### T10.1 · 口径与方案定稿（**本任务，已完成**）

**改动意图：** 依据 T10.0 数据定稿阈值、GL 取舍、fp16 门槛、性能窗口、回退语义与显存口径；同步 `gpu_backend.md`；把口径写成逐条可判定的门。
**涉及范围：** 本文件、`docs/开发手册/ai/neural_network/v3/gpu_backend.md`（新建）。
**质量门（已验收）：**
- [x] 每条口径对应一个可执行门（命令/断言/阈值/路径），无「适当/合理/尽量」
- [x] 阈值有探针数据支撑，并注明「用户已接受容差、未改 CPU 位级」
- [x] GL 结论明确（能力不足、不接）与依据（三条缺口）
- [x] 性能窗口协议（两干净窗、相对指标、环境取证）写清
- [x] 锚点回核（`check_anchors.ps1`）MISMATCH=0 / VERDICT=PASS

### T10.2 · rhi 通用增强 + 回退语义（**已完成 2026-11-20**；实现轮/质量轮/修复轮检查点见 `%TEMP%/dsh-checkpoints/s-6be2ea3dcb/T10-rhi-generic-*`）

**改动意图（已交付）：** ①**新增**设备能力查询 API（DX12 feature level / adapter 真名 / fp16 三层 / compute queue / SSBO 与显存上报；GL/VK 可用性面）；②`buffer_pool` 去 AI 依赖，改通用 `rhi::buffer_handle`；③**修 C9 回退语义**（逐候选回退、不抛穿）；④与并行 vk 工作协调（vk 位由 C8 会话保留、AI 侧 `excluded`）。
**涉及范围（已落地）：** `include/rhi/device.h:35`（`device_info` 尾部追加 8 字段）+ `include/rhi/device.h:232`（`supports_capability`）；`include/rhi/directx12/dx12_device.h:437`（`get_device_info` 真值：adapter 名 `include/rhi/directx12/dx12_device.h:445`、专用显存 `:459`、feature level `:472`、fp16 两层 `:493` / `:496`、compute queue `:501`、SSBO `:512`）；`include/rhi/context.h:278`（`select_backend`）、`include/rhi/context.h:303` / `include/rhi/context.h:360`（`probe_backend` / `probe_backends`）、`include/rhi/context.h:392`（`create_with_fallback`）、`include/rhi/context.h:406`（`create_with_fallback_or_throw`）、`include/rhi/context.h:421`（`select_with_report`）、`include/rhi/context.h:516`（`build_candidates`）、`include/rhi/context.h:565` / `include/rhi/context.h:589`（选择日志/能力摘要）；`include/rhi/buffer_pool.h:45`（`buffer_handle`）、`include/rhi/buffer_pool.h:64` / `include/rhi/buffer_pool.h:68`（`acquire` / `release`）；`include/AI/neural_network/compute/compute_context.h:78`（`excluded={vulkan}`）、`include/AI/neural_network/compute/compute_context.h:83`（选择期 try/catch）、`include/AI/neural_network/compute/compute_context.h:105` / `include/AI/neural_network/compute/compute_context.h:118`（失败/成功选择日志）；`tests/rhi/**`（新增 `test_device_caps.cpp`、`test_rhi_fallback_matrix.cpp`）；`src/AI/neural_network/compute/compute_context_vram.cpp`（**G3 句柄适配 7 行（4+/3−）**：`buffer_pool::acquire` 改为返回 `rhi::buffer_handle`、删「为旧 AI `gpu_tensor` 预填 `host_data`」注释，NN 路径只用底层 `rhi::buffer`）；`tests/ai/test_gl_command_batch.cpp`（**G3 调用点适配**：`pool_->release(rhi::buffer_handle{std::move(out1.buffer), out1.element_count})` + 注释改写）。
**质量门（已验收）：**
- [x] 设备能力 API 单测：`build\tests\Release\rhi\test_device_caps.exe` → **4/4 PASSED**（2026-11-20 21:22 复跑；`[CAP] device_info: backend=3 name="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248`，adapter 真名成立、无占位）
- [x] `feature_level` / `fp16_native_available` / `compute_queue_count` 三值可查询；DX12 成功路径打印一行能力摘要（实测 `<RHI> 设备选择: backend=DirectX12 candidates=[DirectX12,OpenGL] failures=[] caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1(dev=1,compiler=1) compute_queue=1 …`，同次复跑）
- [x] **C9 用例 `fallback_no_vk_throw`**：`build\tests\Release\rhi\test_rhi_fallback_matrix.exe` → `=== ALL PASSED ===`（含 `vk_excluded` 正反证「不排除时 vk 会被选中 / 排除后绝不选 vk」、`dx12_preferred_excludes_vk` 链 `{dx12,opengl}`、`all_fail_throws_with_reasons` 两条出口、`unregistered_recorded`；2026-11-20 21:24 复跑 EXIT=0）；`compute_context::initialize` 在选择期 try/catch 降级 `available()==false`（`include/AI/neural_network/compute/compute_context.h:83`）
- [x] rhi 全 target 构建绿：8 个定向 target（`test_gl_command_batch`、`test_device_caps`、`test_rhi_fallback_matrix`、`test_rhi_buffer_pool`、`test_gl_buffer_pool_overflow`、`test_dx12_buffer_pool`、`test_rhi_vk_buffer_pool`、`test_gpu_dense`）+ `mylib_rhi_dx12` / `mylib_rhi_opengl` / `mylib_rhi_vulkan` 三库全部产出，无 error C/LNK（T10.2 修复轮证据）
- [x] `git grep -n --untracked "AI/" -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan` **零匹配**（exit 1；2026-11-20 21:20 复跑，含未跟踪 vk 目录）
- [x] 三池回归：GL `test_rhi_buffer_pool` 3/3、dx12 `test_dx12_buffer_pool` 7/7、vk `test_rhi_vk_buffer_pool` 9/9 Passed（`build/Testing/Temporary/LastTest.log`，2026-11-20 20:56）
- [x] v1/v2 GPU 回归：代表用例 **9/9 Passed**（dense / conv2d / conv2d_gemm / batch_norm / batch_norm_fp16 / backward_tensor / dx12_cbs_silu / activation / batch_recording；**来源**：9 个 target 由 T10.2 质量轮逐 target 独立复跑补证、各 EXIT=0；`build/Testing/Temporary/LastTest.log`（20:56）只含 `test_gpu_dense` 2/2 一个 GPU target，不能单独支撑 9/9）；位级 `test_interpreter_vs_v1.exe` → EXIT=0、`memcmp_fail=0 elems=1312416`；其余约 21 个 `test_gpu_*` 未构建，由 T10.4 补齐（§1 G1）
- [x] **不扩 GL（裁定 a）**：T10.2 的 `git diff`（按 hunk 归属）只含 `include/rhi/opengl/gl_buffer_pool.h` 的 `buffer_pool` 签名适配 **22 行变更（11+/11−：签名适配 + 删 `host_data` 预填 + 6 处注释改写）**、能力/行为零改动，另含 `include/rhi/opengl/gl_resources.h` **2+/2− 纯注释**（注释措辞改为「调用方主机镜像」，无行为改动）——**无越界**，`src/rhi_opengl/**` 零改动
- [x] 开工前核对 `git status` / HEAD，与并行 vk 会话无冲突（vk 侧仅在 `vk_buffer_pool.h` 的 acquire/release 签名处适配）
- [x] **既有失败豁免（裁定 c）**：`test_rhi_dx12` 2 例（`vector_add (3,34)`、`grayscale_conversion (3,37)`）与 `test_gl_command_batch` 的 `f.batch_release_reacquire` 为既有失败，证据与同根因见 §1.2，**不计入本任务失败**

### T10.3 · V3 GPU 执行器（单帧）（**已完成 2026-11-20**；实现轮/质量轮/文档收口轮检查点见 `%TEMP%/dsh-checkpoints/s-6be2ea3dcb/T10-gpu-exec-*`）

**改动意图：** plan 节点后端字段（不入 hash）、每帧 GPU 槽、权重驻留、按输入数分流 dispatch、CPU 回退计数、GPU 异常降级、fp16 路径；单帧（`max_inflight=1`）office 两前端跑通。
**涉及范围（已落地 2026-11-20）：** `v3/compile/gpu_device_plan.*`（新）、`v3/run/gpu_executor.*`（新）、`include/AI/neural_network/v3/compile/exec_plan.h`（`PlanNode::backend`）、`include/AI/neural_network/v3/registry/registry.h`（`OperatorDesc::gpu_backends`；`backends` **不动**——它进 RuleSetVersion，扩值会改 plan_hash 台账见 G7）、`src/AI/neural_network/v3/compile/lower.cpp`（GPU 能力声明 12 键）、`src/AI/neural_network/v3/compile/compile.cpp`（编译期后端落位）、`src/AI/neural_network/CMakeLists.txt`（executor 库 SOURCES 纯追加）、`tests/ai/neural_network/v3/probe/t10_3_gpu_exec.cpp` + `probe/CMakeLists.txt`（验收探针 target，`EXCLUDE_FROM_ALL`）、`gpu_backend.md` §11 回填。
**质量门（T10.3 实现轮 + 质量轮 2026-11-20 实测，探针 `t10_3_gpu_exec`；详见 `gpu_backend.md` §11；两条未达门已由用户 2026-11-20 22:50 裁定为诊断项，见 §1 G2 与 §10-7）：**
- [x] **PASS**｜office ONNX/JSON 两前端在 DX12 上跑通 + 设备自证：两臂 `plan_hash=bb0067336ec62d80`、`gpu_nodes=37/37`、`[DEV] available=1 backend=directx12`、`[CAP] adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1 compute_queue=1`
- [x] **PASS（口径修正）**｜**按「每节点按 arity 分流 + 计数可解释」判定**（不再硬写 `single_device_calls == 11`）：office 实测 `single_device_calls=32 / multi_device_calls=5`，`multi=5` 恰为 plan 中 arity>1 的节点数（4×`concat`（arity=2）+ 1×`detect_head`（arity=3））；13 键最小计划档**按键分类** 11 单 + 2 多、**运行期** 10 单 + 2 多——差额 1 为 `dfl_anchor`（编译期常量折叠、0 次派发，记 N/A）。原任务书写的 `single==11` 只在「按键分类」口径成立，运行期不可能为 11
- [x] **PASS**｜GPU vs CPU 逐节点打印 `max_abs/max_ulp/ulp@5e-2/max_rel` 并按 §1 G2 判定：**`max_abs` 门 PASS**（ONNX 最差 4.959e-05 / JSON 5.7e-05 ≤1e-4；终输出同值）
- [x] **改为诊断（裁定 a）**｜链级良态 ULP 2848(ONNX) / 2176(JSON)：链级 `max_ulp` 只作诊断、不设门（5e-2 处 256 ULP ≈ 9.5e-7，比 1e-4 门紧约 100×，两条子门在链级不自洽）；超门行数实测 **71 = 37（ONNX，37/37）+ 34（JSON，34/37）**
- [x] **改为诊断（裁定 b）**｜链级 fp16 `max_abs` 0.25：fp16 只按**算子级**验收（`≤5e-3`，探针 2.36e-3 PASS），链级 fp16 **不承诺**、只记录 + 计数；混合精度策略另立任务。钉轨成立（A=0.251915 vs B=0.257774 不恒等）
- [x] **PASS**｜无 GPU 实现/GPU 抛异常的节点显式回退 + 计数；回退 vs 全 CPU `memcmp=0`：`[MEMCMP] 回退档(整计划 CPU) vs 全 CPU Interpreter bytes=4838400 memcmp=0`（两臂）；四类计数（no_gpu_entry / exception / failure / operator_internal_cpu）齐备，office 全 GPU ⇒ 回退行 0，异常/无入口由 `keys` 与 `fp16` 档实证计数路径
- [x] **PASS（证据命令已修正）**｜**不得读 `gpu_output_cache_` 当帧数据**：证据命令改为含未跟踪文件——`git grep -n --untracked "gpu_output_cache" -- src/AI/neural_network/v3 include/AI/neural_network/v3`（等价 `rg -uu`）只回 **3 条注释**（`include/AI/neural_network/v3/run/gpu_executor.h:13`、`src/AI/neural_network/v3/run/gpu_executor.cpp:9`、`src/AI/neural_network/v3/run/gpu_executor.cpp:355`）⇒ **v3 树内仅注释提及、无代码读取**。旧的 `git grep`（不带 `--untracked`）会跳过本轮 4 个未跟踪新文件，零命中不构成证据
- [x] **PASS**｜`plan_hash` 四值不变：`test_plan_repro` 4/4 `dc1972e3b1876bbb`；office 两臂 `bb0067336ec62d80`；**改动后重链接** demo 两入口 `041c8bda42cf7007`；`9e329b572655bcbb` 复核；同一 plan 把 backend 全改 cpu/dx12 后 hash 逐字节不变且 `canonical_json` 无 `"backend"` 键
- [x] **PASS**｜`max_inflight=2` 有用例（顺序两帧）：帧 1 `max_abs=5.0e-5`、帧 2 `4.2e-5`，帧 1 结果在帧 2 之后仍同值，帧 1 vs 帧 2 参考 `7.94`（两帧确实不同）⇒ 帧数据经返回值/槽、不经算子缓存
- [x] **PASS**｜`git diff` 证明 `include/runtime/**`、`src/runtime/**`、`thread_pool.*` 零改动（`git diff --stat` 对这三类为空）

**未实测遗留（三条，如实登记；不计入本任务门，转 T10.4）**：
1. **混合计划中真实回退节点的逐字节对拍未构造**——现有 `[MEMCMP]` 是「整计划 CPU（backend 全 cpu）」对「全 CPU Interpreter」，不是「混合计划里某个真实回退节点」的位级对拍；
2. **异常降级计数无实测**——`gpu_exception_fallback_nodes` 在 office/keys/fp16 各档均为 0，异常支（`gpu_executor.cpp` 的 try/catch 五类归口）**仅代码审查**；
3. **DXC 不可用路径未实测**——rhi 侧只有布尔探测缓存（`fp16_env.h`、`dx12_shader.h`），不可用时 pick 走 fp32/legacy、**无专用计数器**；本机 DXC 可用（`fp16_native=1`），故该路径仅代码审查。

### T10.4 · 每算子对拍 + GPU bench（**第 1/2/3 部分已完成 2026-11-21**）

**改动意图：** 扩 T9 框架（`tests/ai/neural_network/v3/test_op_parity_common.h`）到 GPU 档：13 键 × {GPU, 回退} 全覆盖；fp32 + fp16-A/B 三档；报告表含双参考列；bench `--device rhi` 两干净窗 + 环境取证。
**涉及范围：** `tests/ai/neural_network/v3/test_gpu_parity_*.cpp`（新）、`parity.md` GPU 章（最小追加）、bench 既有 GPU 臂接线。

**第 1 部分已完成（2026-11-21）：`test_gpu_*` 构建补齐 + 三条测试缺陷处置（只改 `tests/**`；实现轮检查点 `%TEMP%/dsh-checkpoints/s-9d0c736af4/T10-t10-4-build-实现轮.md`）**

- **补齐 13 个未构建 target 的 Release 构建**（HEAD 上 13 个 target 均已定义，缺的是 exe；构建前 **17 exe → 31 exe**）+ **1 个新增孤儿 target** `test_gpu_backward_routing`（HEAD 无 target，补后 **30 → 31 target**）：`tests/ai/neural_network/` 10 个（`batch_norm_inference`、`bn_batch_crosssample`、`conv2d_benchmark`、`cpu_benchmark`、`cpu_benchmark_dx12`、`training_e2e`、`concat_layout`、`channel_slice`、`elementwise_add`、`sppf`）+ `tests/ai/` 3 个（`backward_tiling`、`data_flow`、`sppf_conflict`）。孤儿 `test_gpu_backward_routing` 判定为**有效**（依赖全在：`dag_trainer.cpp` 的反向路由、`GpuOperator::run_gpu_backward`/`gpu_enabled`/`set_compute_device`、`supports_gpu`、各算子构造签名；且 `git log -S test_gpu_backward_routing -- '*CMakeLists.txt'` **零提交** ⇒ 自 2026-09-08 起从未登记），补 target 后 **7/7 PASS**（实测顺带修正 BatchNorm 输入 `[1,3,4]` → `[1,3,2,2]`；旧形状在 `BatchNormOperator::forward` 的 3D→`[C,H,W]` 语义下被读成 C=1，与 `num_features=3` 不匹配直接失败）。**构建前 30 target / 17 exe ⇒ 现 31 target / 31 exe**（`ctest -N -R "^test_gpu_"` Total Tests: 31）。
- **三缺陷处置（只改测试参考/测试 main，未改库）**：
  1. **MaxPool2d Backward 参考口径**：CPU 参考改为与 `MAXPOOL_BACKWARD_DX/GL` 同口径的 SAME pad（`pad=pool_size/2`，越界跳过、扫描序 (py,px) 升序、严格大于）——改前 `max_diff=1.74e+00`（`cpu[0..3]=0.000000 0.045466…` vs `gpu[0..3]=0.045466 0.000000…`，整体**错位一格**）、改后 `max_diff=0.00e+00` PASS；**只改测试参考、未改 `pool_backward_{dx,gl}.h`**。
  2. **`test_gpu_backward` 退出期 `0xC0000409`**：根因=**静态析构顺序**（`compatible_gpu_manager` 的 atexit 析构 → `~dx12_command_pool` → 消息子系统占位符 `std::function` 已空 → `std::_Xbad_function_call` → terminate/fastfail）；修法=main 在创建单例**之前**先做一次带 `{}` 的 `print` 预热（强制消息占位符解析器表先构造），实测 `EXIT=-1073740791` → `EXIT=0`。**属测试侧修复、未改库**——库侧同型风险（任何裸 main 先建单例、后首次 print）登记为挂账（§10 挂账第 7 条）。
- **构建配方修复**：`tests/ai/CMakeLists.txt` 给 `test_gpu_backward_tiling` 补 DX12 `WHOLE_ARCHIVE` 链接块（缺它 Release 报 `LNK2001`：`rhi::directx12::register_backend` 未解析，与其余 `test_gpu_*` 同配方）；两个 bench（`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12`）的 `add_test` 补 `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}` 与 `TIMEOUT 1800`（相对路径数据集，缺省 cwd 会以 `NDJSON 文件不存在` 硬失败）。
- **全量结果**：`ctest --test-dir build -C Release -R "^test_gpu_" --output-on-failure` ⇒ 31 个测试、**29 Passed / 2 Failed**、Total **920.12 s**；2 例失败均为 GL 侧失败（**2026-11-21 全量 ctest 首现、根因未定性**，见 §1.2），已按 §1.2 新增两行豁免（DX12 臂全绿）。**时间批次**：`920.12 s / 509 s / 367.44 s` = **2026-11-21 12:13 批次**；`908.61 s / 494.75 s / 369.92 s` = **12:45 复核批次**——**批次相关、属环境波动，只作诊断，不作 §8 性能门证据**。

**第 2 部分已完成（2026-11-21）：13 键逐算子对拍 + 回退档 + fp16 双轨/计数 + dense 反向 64 轮（只改 `tests/**` 与 CMake 纯追加；实现轮检查点 `%TEMP%/dsh-checkpoints/s-9d0c736af4/T10-t10-4-parity-实现轮.md`）**

- **新增 4 个 ctest target**：`test_gpu_parity_ops`（13 键 × {fp32, fp16-A, fp16-B} + 每键 12 行回退档 + 双向集合断言）、`test_gpu_parity_fp16`（A/B 钉轨 + 分类集合计数断言）、`test_gpu_parity_fallback`（混合计划真实回退 / 失败回退计数 / DXC 不可用）、`test_gpu_dense_backward_dx12`（dense 反向 64 轮无漂移）；`tests/ai/neural_network/CMakeLists.txt` 纯追加 4 块（0 删除行）。命令：`cmake --build build --config Release --target test_gpu_parity_ops test_gpu_parity_fp16 test_gpu_parity_fallback test_gpu_dense_backward_dx12` + `ctest --test-dir build -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12" --output-on-failure` ⇒ **4/4 Passed、13.45 s（首跑）/ 13.71 s（修复后复跑）**（13.45 s = 实现轮批次；13.71 s = 2026-11-21 13:46 修复轮复跑批次，见 `build/t10_4_fixp_ctest_final.log`；`ctest -N -R "^test_gpu_"` 现登记 35 条 = 第 1 部分 31 + 本轮 4）。
- **实测摘要**：13 键 `probe_key_set=13 tested=12 skipped=0 na=1 union=13`（双向集合断言 PASS，`registry_vs_probe13: missing=0 extra=0 => SAME`）；表行 `PASS=43 FAIL=0 SKIP=1 N/A=1`、回退档 **12 行全 `memcmp=0`**；fp32 worst `max_abs=8.345e-7`（`dense@(4,256)`）/良态 ULP **92**；fp16-A worst **2.096e-3**、fp16-B worst **2.135e-3**（≤5e-3）；`PINNED_OK`、`fp16_native_keys={conv2d,dense}`、`fp16_unsupported_keys={conv_bn_silu}`（执行器计数 12 键）。dense 反向 64 轮：`|last-first|=0`、`span=0`、`increasing_steps=0/63`、`∇x bit_same_as_first=64/64`、前向 worst `9.53674e-7`。逐行表与判定口径见 `parity.md` §12、`gpu_backend.md` §9.1/§11.5。

**质量门（第 2 部分勾选；未勾选项 = 第 3 部分剩余工作）：**
- [x] 13 键覆盖率 100%（双向集合断言，缺一即 FAIL）⇒ 实测 **12 tested + 1 N/A，union=13**（`skipped=0`；`dfl_anchor` 编译期折叠记 N/A）
- [x] 回退档全部 `memcmp=0`；GPU 档三档逐行打印并判定 ⇒ **回退 12 行全 `memcmp=0`**；fp32/fp16-A/fp16-B 逐行打印，表行 `PASS=43 FAIL=0 SKIP=1 N/A=1`
- [x] fp16 两轨数值不恒等（钉轨断言）；`fp16_native_keys == {conv2d, dense}`、`fp16_unsupported_keys ⊇ {conv_bn_silu}` ⇒ **PINNED_OK**（`conv2d`/`dense` 均 `A_vs_B bit_equal=0`）；`fp16_native_keys={conv2d,dense}`、`fp16_unsupported_keys={conv_bn_silu}`；计数口径偏差（`fp16_native_nodes` 按键分类、不反映 native 实际使用）见 `gpu_backend.md` §11.5
- [x] 无 `DISABLED`/注释断言/容差默认参数泄漏 ⇒ `git grep -n "1e-4\|5e-3" -- src/ include/` **11 命中**，与基线同、无新增
- [x] 显存验收按三路口径落盘，含「实测 / 几何」倍率与释放后池驻留值 ⇒ **2026-11-21 第 3 部分落盘**：实测 `before 16.46 MB → frame1 49.34 MB(+32.88) → frame2 77.40 MB(+28.06) → release 77.40 MB 不回落`；池 `created=8 pending=2 free=2 bytes=46.14 MB`；几何单帧 ≈7.8 MB、两帧 ≈15.6 MB ⇒ **倍率 4.2×（单帧）/ 3.9×（两帧累计）**；`plan.memory.peak_bytes=0` 不可作口径（手册 `gpu_backend.md` §7）
- [ ] **部分达成（2026-11-21 第 3 部分）**｜两干净窗 GPU 相对 CPU 指标落盘：**V1/V2 的 GPU 相对值已落盘**（W2/W3 同窗计算，见下「第 3 部分」块）；**V3 的 GPU 相对值给不出**——bench `--device rhi` 只把 V1/V2 引擎接 RHI，V3 三臂执行体是 `v3run::Session`（bench 内无 `GpuExecSession`）、`run_v3_round` 在 `tests/ai/neural_network/bench_inference_v1v2.cpp:1411` 硬编码 `device="CPU"` ⇒ V3 臂恒 CPU。`[BENCH-ENV]` 行含 adapter/driver，但**不含电源方案字段**（电源证据改用逐窗 `powercfg /getactivescheme`，见 `build/t10_4_bench_env.txt`）⇒ 缺口转 §10 挂账（bench 补 V3 GPU 臂；`[BENCH-ENV]` 补电源方案与真实 NVIDIA 驱动版本字段）

**断言强度修复（2026-11-21 修复轮；只改 `tests/**`，修复轮检查点 `%TEMP%/dsh-checkpoints/s-9d0c736af4/T10-t10-4-parity-修复轮.md`；复跑取证 `build/tmp_logseg/_fixpr_ops.log`、`build/tmp_logseg/_fixpr_dense.log`）**：

- **①`skipped` 分区改用唯一写入口 + 纯集合代数判据 + 负向自检**：整键 SKIP 只经 `mark_key_skipped()` 写入（旧 `g_skipped_keys` 死变量消除）；覆盖断言去掉硬编码 `12`/`1`，改为 `tested ∪ skipped ∪ na == probe_key_set` + 两两互斥 + `|tested|+|skipped|+|na| == |probe_key_set|`；负向自检实测 `[COV-SELFTEST] full-set(期望PASS)=PASS missing-one(期望FAIL)=FAIL-detected overlap(期望FAIL)=FAIL-detected skip-move(期望PASS)=PASS skipped-store(期望PUSH)=PUSH => PASS`（`skipped-store=PUSH` 证明写入口通路可用；本套件无整键 SKIP 分支，`skipped=0` 为事实）。
- **②13 键清单由共享头文件绑定**：`tests/ai/neural_network/v3/t10_parity_keys.h` 为唯一真源，对拍侧 `kExpected` 与探针侧 `kKeys` 同源，运行期 `[KEYS] bind=header kExpected=13 probe_key_set=13 dup=0 missing=0 extra=0 => SAME`、`[KEYS] bind=registry registry_operator_keys=13 kExpected=13 missing=0 extra=0 => SAME`（两行均实测 SAME；任一不符硬失败）。
- **③dense 长期回归确定性设门**：`bit_same_as_first` 升级为**门**（64/64 逐字节相同），前向 64/64 全核（全覆盖核对，worst `9.53674e-07` ≤ `1e-4`），`increasing_steps` 降为**诊断项**（冗余 `mono_drift` 判据删除）。
- **复跑**：`ctest --test-dir build -C Release -R "^test_gpu_parity|^test_gpu_dense_backward_dx12" --output-on-failure` ⇒ **4/4 Passed、13.71 s**（2026-11-21 13:46 批次；第 3 部分两项的勾选状态见下）。

**第 3 部分已完成（2026-11-21）：两干净窗性能取证 + 显存三路口径（只写 `build/t10_4_bench_*` 日志与文档；未改源码/CMake/阈值、不挑窗；实现轮检查点 `%TEMP%/dsh-checkpoints/s-9d0c736af4/T10-t10-4-bench-实现轮.md`，原始记录 `build/t10_4_bench_env.txt`、`build/t10_4_bench_summary.txt`）**

- **命令（官方口径；RHI 臂仅追加 `--device rhi`）**：`bench_inference_v1v2.exe --graphs office --tiers real,latency --frames 30 --latency-frames 200 --rounds 1 --warmup 10 --round-warmup 2 --input-hw 160 --assert`；每窗 4 臂交替 `cpu_1 → rhi_1 → cpu_2 → rhi_2`。bench 以**仓库根相对路径**取资产 ⇒ 必须以 `WORKING_DIRECTORY=仓库根` 启动，否则硬失败。
- **二进制陈旧检测 + 定向重建（开窗前完成；窗内每臂前后 `build_procs=none`）**：原 exe mtime `2026-11-18 22:25:17`、SHA256 `DDBB7495FA…`（比当时库旧约 3 天）⇒ 只重建 `bench_inference_v1v2` 一个 target；重建后 mtime `2026-11-21 13:50:27`、size 3907072、SHA256 `31CD09739A…`。未改源码/CMake。
- **电源方案（§8 协议）**：`powercfg /getactivescheme` 13:47:26 = **Silent（非首选）** ⇒ 13:50 显式 `setactive 6fecc5ae (Turbo)`；自 W1b 起用 1.5 s 采样 + 回钉看门狗（回钉次数 W1b 12 / W2 1 / W3 1，逐条登记）；15:04:02 测毕恢复原 Silent（非测量窗内）。
- **作废窗（2 个；共重做 2 次）**：
  - **W1（13:52:33–14:07:24）作废：厂商软件自切电源方案**——该窗无看门狗，Turbo→Silent **自切 3 次**（13:56:46 臂端 Silent、14:00:23 臂端 Silent、14:04:01 回 Turbo），且 **14:00:27 的 cpu2 起点实测 Silent**；按 §8「若厂商软件自切 Silent，记录并作废该窗」作废（厂商常驻 ArmouryCrate×7 / GamePP×6 / RadeonSoftware 间歇切回 Silent）。
  - **W1b（14:08:03–14:29:24，重做 #1）作废：热漂移**——同一窗内两组相差 **1.8–2.1×**：latency V1 `e2e_p50 235.7 → 312.6 ms`、real V1 `6.94 → 3.28 fps`（均为 cpu_1 → cpu_2 的下降）；非构建/重负载污染（窗内 `build_procs=none`），属笔记本热饱和（温度读数仍 `Access Denied`，T12 已登记）。
  - **重做 2 次**：W1 作废 → 重做 #1（W1b，仍热漂移、作废）→ **重做 #2 = W2（干净窗 A）**；**W3（干净窗 B）** 与 W2 同协议。W2/W3 的干净判据：**300 s 冷却后开窗**（§8 只钉「静置 ≥60 s」，300 s 是加严、非挑窗）、每臂前后 `build_procs=none`、窗内电源采样 100% 落 Turbo、臂时长稳定（W2 169/155/168/156 s、W3 163/141/163/144 s）、系统负载 W2 10.5–27.9% / W3 3.2–16.9%。

- **两干净窗三臂表**（`fps / e2e_p50 ms / e2e_p95 ms`；每窗 `cpu_1`、`cpu_2` 两组独立；三臂 = V1 / V2 / V3-manual，V3-ONNX 按同口径附行）：

| 臂·档 | W2 cpu_1 | W2 cpu_2 | W3 cpu_1 | W3 cpu_2 |
|---|---|---|---|---|
| V1 real | 6.72 / 444.0 / 455.0 | 6.77 / 439.2 / 477.8 | 6.99 / 426.9 / 439.5 | 6.99 / 432.7 / 440.9 |
| V2 real | 15.63 / 184.0 / 193.7 | 15.54 / 183.9 / 200.6 | 17.93 / 157.3 / 185.7 | 17.77 / 157.6 / 188.6 |
| V3-manual real | 16.89 / 164.3 / 189.9 | 17.75 / 164.0 / 183.7 | 19.30 / 152.8 / 155.1 | 18.92 / 154.2 / 167.3 |
| V3-ONNX real | 17.57 / 163.6 / 200.5 | 17.65 / 164.5 / 195.6 | 18.93 / 151.2 / 166.3 | 17.80 / 154.4 / 197.5 |
| V1 latency | 6.71 / 148.4 / 157.4 | 6.67 / 148.9 / 159.8 | 6.89 / 145.0 / 156.1 | 6.92 / 144.9 / 154.2 |
| V2 latency | 6.83 / 144.1 / 157.1 | 6.95 / 141.9 / 156.7 | 7.12 / 138.4 / 153.9 | 7.15 / 138.5 / 148.1 |
| V3-manual latency | 6.92 / 142.7 / 155.3 | 6.98 / 142.1 / 150.8 | 7.19 / 138.7 / 141.6 | 7.15 / 139.3 / 142.6 |
| V3-ONNX latency | 6.93 / 142.3 / 155.2 | 6.90 / 142.2 / 155.5 | 7.19 / 138.9 / 141.2 | 7.16 / 139.0 / 143.3 |

| 臂·档（RHI 臂） | W2 rhi_1 | W2 rhi_2 | W3 rhi_1 | W3 rhi_2 |
|---|---|---|---|---|
| V1 real | 10.24 / 253.3 / 630.5 | 10.45 / 239.5 / 642.4 | 12.12 / 212.2 / 555.5 | 12.72 / 219.8 / 385.1 |
| V2 real | 8.41 / 308.1 / 722.9 | 10.87 / 259.7 / 366.4 | 11.53 / 264.2 / 355.4 | 10.82 / 271.7 / 371.5 |
| V3-manual real | 17.04 / 165.7 / 196.4 | 18.22 / 159.5 / 169.7 | 19.04 / 152.4 / 172.2 | 18.52 / 155.8 / 180.0 |
| V3-ONNX real | 17.20 / 166.6 / 180.2 | 18.49 / 158.4 / 166.2 | 19.20 / 151.9 / 160.5 | 18.77 / 153.2 / 163.2 |
| V1 latency | 9.35 / 92.7 / 186.4 | 9.82 / 92.4 / 154.2 | 12.18 / 75.2 / 107.9 | 12.12 / 76.7 / 116.4 |
| V2 latency | 6.27 / 148.3 / 207.2 | 5.61 / 173.7 / 206.5 | 6.26 / 159.1 / 181.1 | 6.21 / 159.1 / 186.9 |
| V3-manual latency | 6.89 / 144.1 / 153.9 | 6.87 / 143.5 / 157.8 | 7.18 / 139.1 / 141.0 | 6.71 / 139.5 / 223.6 |
| V3-ONNX latency | 6.86 / 144.2 / 155.0 | 6.86 / 143.2 / 159.7 | 7.18 / 138.8 / 141.3 | 6.85 / 145.2 / 150.5 |

- **同窗相对值**（同窗同组相除，`build/t10_4_bench_summary.txt` 的 `[BENCH-RATIO]` 区，原行抽取、未手改）：
  - CPU 臂 `V2/V1` real = **2.327、2.294**（W2）/ **2.565、2.544**（W3）；
  - CPU 臂 `V3-manual/V1` real = **2.446、2.573**（W2）/ **2.737、2.677**（W3）；`V3-manual/V1` latency `e2e_p50` = **0.971、0.967**（W2）/ **0.955、0.959**（W3）；
  - RHI/CPU：**V1 real 1.52–1.82×**（10.24/6.72=1.524、10.45/6.77=1.544、12.12/6.99=1.734、12.72/6.99=1.820）、**V1 latency e2e_p50 0.519–0.625×**（latency 档：92.7/148.4=0.625、92.4/148.9=0.621、75.2/145.0=0.519、76.7/144.9=0.529；GPU 延迟更低；**real 档 e2e 为 0.497–0.570×，勿混**）；
  - RHI/CPU：**V2 real 0.54–0.70×（即 V2 走 GPU 是负收益）**；V2 的 latency 更差——RHI 臂内 `V2/V1` 的 `e2e_p50` = **1.600、1.880**（W2）/ **2.116、2.076**（W3），即 **1.60–2.12×**；
  - V3 臂 RHI/CPU ≈ **0.94–1.01**（`latV3m fps 6.89/6.92=0.996`、`e2e 144/143=1.010`；`6.71/7.15=0.938`、`139/139=1.002`）——这正是「**V3 臂恒 CPU**」的实测印证（见下条）。
- **退出码**：**W2 CPU 臂 exit 2**（`throughput_v2_over_v1=2.327 / 2.294，需 ≥2.5` FAIL，落在既有 V2 漂移带内）；**W3 CPU 臂 exit 0**（`2.565 / 2.544` PASS、latency `e2e_p50` 比值 `0.955 / 0.956` PASS）；**四窗 RHI 臂全部 exit 2**（`throughput_v2_over_v1` RHI 臂 `0.821–1.040` + V2 latency FAIL，属既有现象，非本轮引入、本轮不改阈值）。
- **`[BENCH-ENV]` 原行（`tests/ai/neural_network/bench_inference_v1v2.cpp:375` RHI 档 / 同文件第 394 行 CPU 档）**：

```
[BENCH-ENV] backend=CPU cpu_brand="AMD Ryzen 9 9955HX 16-Core Processor" hw_threads=32 physical_cores=16 pool_core_threads=32 simd_gemm=AVX-512 avx512=1
[BENCH-ENV] backend=RHI(DX12) available=1 adapter="NVIDIA GeForce RTX 5060 Laptop GPU" driver="unknown(AMD Radeon(TM) 610M)" hw_concurrency=32 debug_layer="OFF"
```

- **口径缺口（必须与数字一起读）**：①**`[BENCH-ENV]` 不含电源方案字段**（同文件第 375 / 394 行只打 backend/adapter/driver/hw_*/simd）⇒ 电源证据只能靠逐窗 `powercfg /getactivescheme`（`build/t10_4_bench_env.txt` §一：开窗前显式切 Turbo `6fecc5ae`、收尾恢复 Silent），**不得把「窗内未自切」当默认事实**；②**`driver` 字段不可信**——本机取到 `unknown(AMD Radeon(TM) 610M)`：bench 的 DXGI 版本匹配未按名字命中即回退到**首适配器**（同文件第 355–357 行的 `first_version + "(" + first_name + ")"`），而 DX12 实际适配器是索引 1 的 RTX 5060（`[RHI] 设备选择` 行）⇒ **真实 NVIDIA UMD 版本本轮未取得**；③**bench 不输出显存**（源码无 vram / `query_vram` / `stats_summary`，grep 0 命中）⇒ 显存只能走既有探针（下条）。
- **显存三路口径（既有探针重跑：`build\tests\Release\neural_network\t10_gpu_probe.exe --child=vram`，2026-11-21 14:46:35、exit=0、3.1 s；与 2026-11-20 20:06 的 T10.0 探针日志逐行一致）**：

```
[VRAM] plan.memory.peak_bytes=0 arena_bytes=0 slots=2 （两前端不传播 shape ⇒ peak 不可用于显存口径）
[VRAM] 几何: 输入=4.7 MB 输出=3.1 MB 权重=896 B ⇒ 单帧≈7.8 MB 两帧≈15.6 MB
[VRAM] before                 total=7476346880 used=17256448 (16.46 MB) pct=0   pool: created=0 reused=0 pending=0 free=0 bytes=0
[VRAM] after-frame1           used=51736576 (49.34 MB)                          pool: created=5 pending=1 bytes=16777216
[VRAM] after-frame2           used=81162240 (77.40 MB)                          pool: created=8 pending=1 free=2 bytes=41943040
[VRAM] after-release          used=81162240 (77.40 MB) 不回落                   pool: created=8 pending=2 free=2 bytes=46137344
```

  三路口径一行：实测 `before 16.46 MB → frame1 49.34 MB(+32.88) → frame2 77.40 MB(+28.06) → release 77.40 MB 不回落`；池 `created=8 pending=2 free=2 bytes=46.14 MB`；几何单帧 ≈7.8 MB、两帧 ≈15.6 MB ⇒ **倍率 4.2×（单帧）/ 3.9×（两帧累计）**；`plan.memory.peak_bytes=0` 不可作口径。探针输入是 conv2d 1×3×640×640（探针自身口径）、**不是 office bench 单帧** ⇒ 只作显存三路落盘，不混入上面的 fps 表。
- **V3 无 GPU 臂（本 bench 给不出 V3 的 GPU 相对值）**：bench 的 `--device rhi` 只把 **V1/V2 引擎**接到 RHI（`set_device(compute_device::RHI)`）；**V3 三臂的执行体是 `v3run::Session`（CPU 解释器/内联执行），bench 内从未构造 `GpuExecSession`**（`git grep GpuExecSession -- tests/ai/neural_network/bench_inference_v1v2.cpp` ⇒ 0 命中），且 `run_v3_round` 在 `tests/ai/neural_network/bench_inference_v1v2.cpp:1411` 的 `[BENCH-ARM-STATE]` 行**硬编码 `device="CPU"`** ⇒ **V3 臂恒 CPU**；两干净窗里 V3 的 RHI/CPU ≈1.00 只是同一 CPU 路径的重复测量。**V3 GPU 口径另测确认（本轮只读）**：`tests/ai/neural_network/v3/probe/t10_3_gpu_exec.cpp` **不打印逐帧耗时**——无 `<chrono>`、无任何 elapsed/计时，全部输出为设备/计划/数值/计数行；实跑 `build\tests\Release\neural_network\t10_3_gpu_exec.exe both`（输出 `build\t10_4_benchdoc_v3probe.out`，245 行）同样**没有任何耗时字段**（该 exe mtime 2026-11-20 22:18，早于库改动且仍按「良态 ULP 诊断」裁定前的旧硬门 `ulp@5e-2 ≤256` 判定 ⇒ `fails=37`(ONNX)/`34`(JSON)、exit 2：两前端逐节点 `max_abs` 全 ≤1e-4（最差 5.0e-5），只有 `ulp@5e-2` 832–2848 超旧门 ⇒ **其数值与判定都不作证据**，本次只用「无耗时输出」这一点）。**现有替代证据 = demo GPU 臂 0.42 s/帧 vs CPU 3.08 s/帧**（单帧、**非 bench 口径**，来源见 §10「下一专项」口径注）。
- **门更新**：显存三路 **已达成**（§6 T10.4 第一条已勾选）；「两干净窗 GPU 相对 CPU 指标落盘」**部分达成**（V1/V2 GPU 相对已落盘；V3 GPU 相对缺 bench 臂）⇒ 新增挂账两条（§10 挂账第 10、11 条）。

### T10.5 · 训练 GPU（三期，不属 T10）

只登记：V3 train 的 GPU 反向、梯度缓冲、训练→保存→推理闭环；待 T10 推理收口后另立方案。

### D1 · demo 终端 UI 的 V3 引擎选项（路线 2；**D1-v2 已完成 2026-11-20**）

**改动意图（D1-v2，用户裁定方案 A：demo 侧同构、不动库头 `infer_rev.h`）：** 把 V3 从「独立 7 问向导 + 主菜单独立第 3 项」改成**与 V1/V2 同构的引擎选项**：
- `RunAppConfig` 增加 demo 自有的 `enum class DemoEngine { V1, V2, V3 }` 与 V3 专属字段（模型来源 ONNX/JSON、前端模型路径、单/多任务、帧数、线程预算、输出目录）；**设备与混合精度直接复用既有 `gpu_backend` / `mixed_precision`**，不另造开关。`infer_rev` 仍只表达 V1/V2（库头不动）：引擎为 V1/V2 时映射到 `infer_rev`，为 V3 时走 v3 链路。
- 配置菜单第 9 项改成 **V1/V2/V3 三选**，新增第 10–15 项 V3 专属项（每项带「当前值」、可回退、与既有 9 项同风格）；删除旧向导 `v3_menu()` / `v3_menu_ask_*` / `g_v3_menu_opt`，不留并行入口。
- 主菜单回到原形态（1 开始推理 / 2 配置参数 / 0 退出）；「开始推理」按引擎分发：V1/V2 → `run_inference(app_cfg)`；V3 → `v3_options_from_config` → `run_v3_demo`。
- 设备/精度真正生效：CPU → `run::Session`（原行为逐位一致）；DX12 → `run::GpuExecSession`（打印设备自证 + GPU/回退计数）；fp16 ↔ `GpuExecOptions::fp16`。V3 库侧**零改动**（只用 T10.3 已交付的公共头）。

**涉及范围：** `examples/yolov8_demo/run_yolov8.cpp`、`docs/开发手册/ai/neural_network/v3/demo.md`（本方案 D1 节）。`examples/yolov8_demo/CMakeLists.txt` **未改**（v3 executor 库已链接）。
**质量门（已验收）：**
- [x] 主菜单回到 1 开始推理 / 2 配置参数 / 0 退出；配置菜单引擎三选 V1/V2/V3 + 5 项 V3 专属项（带当前值、ESC 返回持久）
- [x] 旧向导代码删除干净（`git grep v3_menu` 无命中；无注释掉的死代码）
- [x] V1/V2 行为不退化：`--engine v1` / `--engine v2` 输出无任何 `[V3]` 行；`--v3` / `--engine v3` 仍同一条 CLI 路径
- [x] 菜单 V3 + CPU ⇒ `plan_hash=041c8bda42cf7007`、帧校验和 `0x9427604722699381522`（与 `--v3` 基线一致）
- [x] 菜单 V3 + DX12 ⇒ 设备自证（adapter/feature_level/fp16/compute_queue）+ 后端计划 `gpu_nodes=37 cpu_nodes=0 multi_nodes=5`、逐帧回退计数
- [x] 菜单 V3 + DX12 + fp16 ⇒ `fp16=1 fp16_nodes=37 fp16_native=7`，回退节点逐条给原因（#36 `detect_head`，库侧 GPU 前向失败回退，如实登记为残余）
- [x] 持久性：只改第 13 项帧数=3，ESC 返回后连跑两次均 3 帧、无需重走问答
- [x] help 与 demo.md 同步；`check_anchors.ps1` ⇒ `SCALE=36 OK=36 MISMATCH=0 NOTFOUND=0 VERDICT=PASS`

### D1-v3 · demo 回归「真 demo」：相机 + 实时显示 + 3 帧在途，测试职能迁 tests（**已完成 2026-11-21**）

**改动意图（用户 2026-11-20 23:30/23:40 人工验收 + 2026-11-21 追加裁定，共 6 条 + 3 条追加）：**

1. **删净 V3 专属配置项**：模型来源（ONNX/JSON）、前端模型路径、后处理形态（单/多任务）、帧数、线程预算、输出目录 —— 配置菜单从 15 项回到 **9 项**；`RunAppConfig` 删除对应 6 个字段；随附死代码（`v3_default_model_for` / `demo_ask_int` / `v3_resolve_demo_assets` 的显式路径分支 / `v3_demo_asset_problem` / 菜单提前校验）一并删除，**不留注释掉的死代码**。
2. **模型 = 第 3 项**：V3 一律取 `app_cfg.model_name`（`res/models/<名>` 目录名）；为空时用缺省 `yolov8n-office` 并打日志说明（与 CLI 缺省一致）。
3. **入口自动判定**：模型目录内存在 `<名>_config.json` ⇒ JSON 旧版兼容（日志说明原因）；否则 ONNX 主路径。不新增开关、不新增 CLI 参数。
4. **后处理形态从编译后的 plan 推导**：IR `tasks[]` 含 kpt 任务 / plan 含 kpt 分支节点 / 图输出 ≥2 ⇒ 多任务七步管线；否则单任务 det-only；**推导不出按单任务**，并在日志显式打印依据与结论。
5. **帧数固定 3 帧在途**：提交队列深度 3、队满丢最旧；显示循环按相机帧率继续 `imshow` 最新采集帧 + 最近一次完成的检测框（框由 letterbox meta 反算回图像坐标），ESC 退出。CPU 臂 `run::Session{max_inflight=3, policy=latest}`；GPU 臂（用户裁定）**流水线级** 3 帧在途 + **执行串行**（`GpuExecSession::run_frame`，inflight=1），日志固定打印「队列在途=3，执行串行（inflight=1），显示不阻塞」。
6. **无落盘 + 预算 = 运行期池核心线程数**：demo 不写任何结构化候选 JSON；编译预算取 `thread::get_pool().core_threads()`（`v3_demo_thread_budget`，本机 32；2026-11-21 口径变更，见 §1 G7——budget 同时是 `derive_bitmap` 的单节点列块并行上限），`plan_hash` 随预算变化（本机实测 `3438dcde6ccf0240`），可复现口径 = 同机同池配置下可复现；运行期并行度来自同一个池。
7. **相机不可用不静默**：告警后回退确定性合成输入（或 `--image`）继续跑（无实时画面），并写明「本次无相机」；相机采集循环不因推理慢而阻塞（核心验收点）。
8. **测试职能迁 tests**：新建 `tests/ai/neural_network/v3/test_v3_acceptance.cpp`（target `test_v3_acceptance`，`EXCLUDE_FROM_ALL`、**不进 ctest**、probe 风格手工跑），承接 `--entry onnx|json`、`--threads`、`--out` 结构化落盘、`--device dx12` 逐节点 CPU 参考对拍（`compare_per_node=true`）、`--multitask`（T5 合成 IR + nc=4 草种表 + 七步后处理 + 时序计数）。
9. **CLI 收窄**：保留 `--v3` / `--engine` / `--model` / `--image` / `--frames`（缺省改 3）/ `--conf` / `--help`；删除 `--entry` / `--threads` / `--out` / `--multitask`（给了明确报错并指向 tests 目标）；`v3_print_usage()` 同步重写。

**涉及范围（已落地）：** `examples/yolov8_demo/run_yolov8.cpp`（配置面 9 项、V3 相机/实时显示/3 帧在途、入口与形态推导、预算取值（2026-11-21 口径变更：固定 4 → 运行期池核心线程数）、无落盘、CLI 收窄）、`tests/ai/neural_network/v3/test_v3_acceptance.cpp`（新）、`tests/ai/neural_network/CMakeLists.txt:2854`（末尾纯追加）、`docs/开发手册/ai/neural_network/v3/demo.md`（§3/§3.1/§9/§10/§12/§13 重写）、`docs/开发手册/ai/neural_network/v3/postprocess.md`（2 条 run_yolov8 位移锚点 + 时序计数落点改 tests）、`docs/开发手册/ai/neural_network/v3/acceptance.md`（**D1-v3 的 2 条锚点**：`v3_print_session_stats` 行号随 demo 重写移到 `examples/yolov8_demo/run_yolov8.cpp:1896`；时序计数消费点改为 `tests/ai/neural_network/v3/test_v3_acceptance.cpp:824`）、本文件（G7 / §6 D1-v3 / §9.4 / §10）。

**质量门（2026-11-21 实测）：**
- [x] **配置面 9 项**：`git grep v3_model\|v3_entry\|v3_multitask\|v3_frames\|v3_thread_budget\|v3_out_dir` 在 demo 内零命中（字段与菜单项删净）
- [x] **V3 零新增配置项**：模型取第 3 项、设备第 6 项、精度第 7 项、引擎第 9 项；配置菜单无 10–15 项（实测菜单打印 1..9 + 返回）
- [x] **入口自动判定**：`yolov8n-office`（无 `_config.json`）⇒ `入口自动判定: onnx`；`yolov8n-office-old`（有）⇒ `入口自动判定: json`
- [x] **形态推导**：office ⇒ `结论=单任务 det-only 依据=IR tasks[] 无 kpt 任务、plan 无 kpt 分支节点、图输出 1 个`
- [x] **3 帧在途**：`[V3 stats] CPU 在途=3 submitted=3 completed=3`；`delivered/dropped` **不是定值**——由 latest 语义与完成序决定（同一命令实测 3 次：2 次 `delivered=3 dropped=0`、1 次 `delivered=2 dropped=1`，即 `delivered=2..3 / dropped=0..1`），**不以计数为门**；验收以「**已交付帧校验和 == 台账基线**」为准（合成输入各帧逐字节相同 ⇒ 任何已交付帧都等于帧 0 基线）。`Session::stats` 的 `max_inflight=3 delivery_policy=latest`（latest 策略不改，用户裁定）
- [x] **显示不阻塞**：真实相机实时跑出 `显示循环=540 / completed=9`（单帧 ~5.8 s）——显示由相机帧率驱动，未被推理拖住
- [x] **相机不可用回退**：双目在本机不可用 ⇒ `**本次无相机**…回退确定性合成输入…共 3 帧`，正常退出，三帧校验和同基线
- [x] **台账不变（当轮口径；后被 2026-11-21 预算口径变更取代）**：当轮 `plan_hash=041c8bda42cf7007`、合成输入帧校验和 `0x9427604722699381522`（`一致=是`）；口径变更后 demo 为 `3438dcde6ccf0240`（budget=32），校验和仍为 `0x9427604722699381522`，`041c` 由 tests `--threads 4` 继续断言
- [x] **无落盘**：demo 运行后不产生候选 JSON（仅测试目标 `--out` 写 `frame_*_candidates.json`）
- [x] **测试目标**：`test_v3_acceptance` 四臂全绿 —— `--entry onnx --threads 4`（`plan_hash` 台账 + 帧校验和台账）、`--entry json`（**tests 入口**：`plan_hash=041c8bda42cf7007`、帧校验和 printf `%016llx` = `0x850188d44681d62d`；同一 uint64 的十进制 = `9584091927318484525`）、`--multitask --frames 3`（2 输出 + 154 records + 时序 `frames_advanced=3`）、`--device dx12`（`gpu_nodes=37/37`、`max_abs=4.959e-05 ≤1e-4`、良态 ULP 2848 只诊断）与 `--device dx12 --fp16`（`fp16_nodes=37`、#36 回退并给原因、链级 max_abs 只诊断）
- [x] **JSON 帧校验和两臂归属（2026-11-21 实测，收口「0x850188d44681d62d vs 0x9584091927318484525 不同值」疑点）**：两者是**同一 uint64 的两种写法**，不是不同臂的不同值。①**demo 真权重入口**：`build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --model yolov8n-office-old --frames 1` ⇒ 当轮 `plan_hash=041c8bda42cf7007`（2026-11-21 预算口径变更后实测 `3438dcde6ccf0240`）、日志 `校验和=0x9584091927318484525`（demo 的 `{:016x}` 按十进制输出、`0x` 为历史前缀；十进制真值 `9584091927318484525`）；②**tests 入口**：`build\tests\Release\neural_network\test_v3_acceptance.exe --entry json` ⇒ `plan_hash=041c8bda42cf7007`、printf 十六进制 `0x850188d44681d62d`（= `9584091927318484525`）。两臂装载同一旧 JSON 真实权重（tests 侧非合成权重）+ 同一合成输入 ⇒ 数值一致；此前「两值不同」系进制写法差异，旧记值均未被实测推翻。
- [x] **锚点**：`demo.md` `SCALE=53 OK=53 MISMATCH=0 VERDICT=PASS`；本文件 `MISMATCH=0`；`postprocess.md` 的 2 条 run_yolov8 位移锚点已修（余 8 条属并行会话未提交改动，如实列出不动）——**后续已修（2026-12-04：yolov8-pose T8 文档同步轮回核 `postprocess.md` 全部锚点，实测 `SCALE=191 OK=191 MISMATCH=0 VERDICT=PASS`，本句所指的 8 条遗留已闭环）**
- [x] **未改库**：`git diff --name-only` 不含 `include/AI/neural_network/v3/**`、`src/AI/neural_network/v3/**`（V3 只用 T10.3 已交付公共头）


## 7. 探针清单（**已完成 + 实测结论**）

> **数据批次：本节全部数字取 2026-11-20 19:48 批**（`build/t10_probe_logs/t10_gpu_probe.log`，含 T10.0b 修复后 dense）。**19:06 首轮批为修复前数据**（`run_stdout.txt`：fp32 `samples=31 / max_abs=4.76837e-07 / ulp[>=5e-2]=66`、`worst=conv2d@(1,3,160,160)`，汇总 `OK=63 / GPU-FAIL=6(dense)`），仅作「修复前」对照，不作口径。

> **批次标签 vs 文件时间戳（必读）**：`build/t10_probe_logs/t10_gpu_probe.log` 的 mtime 实为 **2026-11-20 20:06:48**——dense 质量轮以同值复跑覆盖了 19:48 批写出的文件；该文件的 `[THRESH]`/`[SUM]` 数值与 19:48 批**逐字一致**（samples 33/30/6、`max_abs` 8.34465e-07、良态 ULP 92、朴素 6017893、fp16-B 2.35534e-3、`rows=73 OK=69 SKIP=3 N/A=1 hard_failures=0`）。本节仍按「19:48 批」标注取数批次，**不因文件时间戳改变批次口径**。

| # | 项 | 状态 | 实测结论 |
|---|---|---|---|
| 1 | 设备矩阵：dx12/vk/gl 可用性、DX12 feature level、fp16、compute queue、无 DX12 时行为 | 完成 | 注册 3 个 `[opengl, directx12, vulkan]`；`select_backend(auto)=directx12`；真机 `NVIDIA GeForce RTX 5060 Laptop GPU`、`feature_level=12_2`、`compute_queue=1`、`fp16 native(DXC)` 可用（`build_has_dxc=1`）、debug layer OFF、VRAM total 7,476,346,880 B / dedicated 8,281,653,248 B；`device_info.device_name` 仍是占位 `"DirectX 12 Device"`、`max_storage_buffer_size=0`、`dedicated_video_memory=0`（未上报）⇒ G8 需新增 API（**T10.2 后已改为真值**：真 adapter 名 + `feature_level=12_2` + `ssbo=1099511627775` + `vram=8281653248`，见 §2 与 §6 T10.2 证据） |
| 2 | 13 键 × shape × {fp32, fp16} 的 GPU vs CPU 分布 | 完成 | **19:48 批** 73 行：`OK=69 / SKIP=3(conv_bn_silu fp16) / N/A=1(dfl_anchor 编译期折叠)`、**无 `GPU-FAIL`**，`hard_failures=0`（对照 19:06 修复前批 `OK=63 / GPU-FAIL=6(dense)`）；fp32 `max_abs` 最差 **8.34e-7**（`dense@(4,256)`，修复前批 4.77e-7 是 `conv2d@(1,3,160,160)`）、良态 `max_ulp` 最差 **92**（修复前 66）、朴素 `max_ulp` 6,017,893（全来自近零）；fp16 `max_abs` 最差 **2.36e-3**（2.35534e-3，`conv2d` fp16-B）、`max_rel` 0.51(fp16-A)/0.52(fp16-B)；样本数 fp32=33 / fp16-A=30 / fp16-B=6 |
| 3 | inflight 缓存：同实例 `max_inflight=2` 两帧 | 完成 | `inputs_differ=1 buffers_distinct=1 cache_points_frame2=1`；第一帧结果在第二帧后仍可下载且 `max_abs=3.58e-7` ⇒ **算子级两帧 PASS**，但 `gpu_output_cache_` 已指向第 2 帧 ⇒ 帧数据不得取该缓存 |
| 4 | GL `gl_submitter`/`compute_shader` batch+fence 能力审计 | 完成 | 单帧 compute+fence 具备（`begin_batch` `include/rhi/compute_shader.h:245`、`end_batch_submit` `:297`、`deferred` `:316`、`wait_deferred` `:332`；8 帧槽）；**缺** `set_frame_count`（GL 未 override）、队列层无三队列/跨队列衔接、多帧在途未验 ⇒ 能力不足、暂不接 |
| 5 | 显存：office 640 输入单帧/两帧的 plan 值与池实际占用 | 完成 | `plan.memory.peak_bytes=0`（两前端不传 shape）⇒ 不可作口径；`query_vram` 实测 before 16.46 MB → frame1 49.34 MB（+32.88 MB）→ frame2 77.40 MB（+28.06 MB）→ release 77.40 MB（不回落）；池 `bytes` 16.78→41.94→46.14 MB（free 2 / pending 2）；几何单帧 ≈7.8 MB ⇒ **实测约 4×**，且释放后池驻留 |
| 6 | 数值参考与 CPU 重复位级 | 完成 | CPU 重复运行 33 档 `bit_equal=0` 的 0 条（位级回归基线成立）；探针为**算子级** GPU vs CPU（参考=CPU fp32），未涉执行器回退（T10.3 验） |

## 8. 性能验收协议

- 固定电源计划（优先 Turbo/High Performance），记录 `powercfg /getactivescheme` 窗口前后取值；若厂商软件自切 Silent，记录并作废该窗。
- **两干净窗**：无并发构建、无重负载进程（微信/停靠栏/壁纸/监控类）；每窗静置 ≥60 s 后跑；记录 CPU 频率/负载/常驻进程清单与 `[BENCH-ENV]` 行（`tests/ai/neural_network/bench_inference_v1v2.cpp:375`）。
- 指标：同窗相对值（`--device rhi` vs `--device cpu`、三臂），不只报绝对值；延迟用 e2e_p50，吞吐用 fps；fp16 单列。
- 设备自证：`--device rhi` 时两臂实测设备必须为 `RHI` 且 GPU 上下文可用，否则该窗作废（bench 内已有设备一致性判定）。
- 不达标：如实记录环境与数字，不重跑到过、不挑窗、不改阈值；由用户裁定「补干净窗 / 接受缺口 / 优化」。
- 最终质量轮必须含两干净窗；若机器无法干净，最终门标「环境受限、数据仅相对」，由用户裁定是否接受。
- **口径限制（2026-11-21 第 3 部分实测，必须与数字一起读）**：
  1. **电源方案不在 `[BENCH-ENV]` 内**——`tests/ai/neural_network/bench_inference_v1v2.cpp:375`（RHI 档）/ 同文件第 394 行（CPU 档）只打 backend/adapter/driver/hw_*/simd，没有电源字段 ⇒ 电源证据只能靠逐窗 `powercfg /getactivescheme` 记录，**不得把「窗内未自切」当默认事实**（本轮 W1 即因此作废）；
  2. **`driver` 字段不可信**——DXGI 版本匹配未按名字命中时会回退到**首适配器**（同文件第 355–357 行的 `first_version + "(" + first_name + ")"`），本机取到 `unknown(AMD Radeon(TM) 610M)`，而 DX12 实际适配器是索引 1 的 RTX 5060 ⇒ 该字段**不得作驱动版本证据**（真实 UMD 版本待 §10 挂账第 11 条补）；
  3. **V3 臂恒 CPU**——bench 只用 `v3run::Session`、无 `GpuExecSession`，`tests/ai/neural_network/bench_inference_v1v2.cpp:1411` 硬编码 `device="CPU"` ⇒ 本 bench 的 RHI/CPU 相对值**只对 V1/V2 成立**，V3 的 GPU 相对值必须另测（§10 挂账第 10 条）。

## 9. 证据摘要（2026-11-20 现状行号）

> 行号按**当前工作树**：`dense_shader.h` / `dense_operator.cpp` 含 T10.0b 未提交改动；`include/rhi/{context.h,device.h,buffer_pool.h,directx12/dx12_device.h}` 与 `include/AI/neural_network/compute/compute_context.h` 含 T10.2 未提交改动（20:09–20:59），行号与 `d9425474` 不同；其余按 `d9425474`。

### 9.1 V3 侧（无 GPU 感知）

- 执行序/节点/位图/内存计划：`include/AI/neural_network/v3/compile/exec_plan.h:37`（`PlanNode`）、`:117`（`MemoryPlan`）、`:120`（`peak_bytes`）、`:125`（`ExecPlan`）。
- 后端字段先例（不入 hash）：`include/AI/neural_network/v3/compile/exec_plan.h:50`。
- 注册表 `backends` 恒 `{"cpu"}`：`src/AI/neural_network/v3/compile/lower.cpp:66`（`make_desc`）、`:243`（`dfl_anchor`）。
- 注册表能力字段：`include/AI/neural_network/v3/registry/registry.h:95`。
- 执行器 GPU 入口分流点：`src/AI/neural_network/v3/run/executor.cpp:952`（`forward`）、`:972`（`forward_multi`）、`:1145`、`:1156`。
- 执行器现有异常捕获（语义为「帧失败」）：`src/AI/neural_network/v3/run/executor.cpp:953`。
- 解释器路径的 `forward` 调用点没有 try/catch：`src/AI/neural_network/v3/run/interpreter.cpp:66`。
- office 两前端不传 shape（槽全 dynamic）：`src/AI/neural_network/v3/compile/lower.cpp:348`（图输入 value）、`:366`（节点输出 value）。
- `plan_hash` 含 `budget=`：`src/AI/neural_network/v3/compile/exec_plan.cpp:167`；`bitmap_version` 进 `canonical_json`：`:183`。

### 9.2 AI GPU 家底与缺口

- GPU 入口基类：`include/AI/neural_network/core/operator.h:87`（`forward_device` 缺省失败）、`:105`（`forward_multi_device`）。
- GPU 快路径模板与缓存契约：`include/AI/neural_network/gpu/gpu_operator.h:63`（`run_gpu_forward` 入口失效）、`:119`（`warm_prologue_params`）、`:226`（`gpu_output_cache_`）。
- 多输入算子只有 multi 入口：`src/AI/neural_network/operators/concat_operator.cpp:532`、`src/AI/neural_network/operators/detect_head_operator.cpp:1100`。
- `conv_bn_silu` 拒绝 fp16：`src/AI/neural_network/operators/conv_bn_silu_operator.cpp:338`。
- `dense` **已有**手写 HLSL（T10.0b）：`include/AI/neural_network/gpu/shaders/dense_shader.h:409` 起共 **9** 个 `k_dense_*_hlsl`——fp32 forward 在 `:409`，反向三核在 `:443`/`:476`/`:509`，fp16-A 同四核在 `:537`/`:589`/`:636`/`:677`，native forward 在 `:711`（GLSL 仍在 `:30` 起）。调用点按后端选源：`src/AI/neural_network/operators/dense_operator.cpp:401`（forward，判后端 `:407`）、`:574`、`:625`、`:675`（反向三核，判后端 `:580`/`:631`/`:681`）。
- `attention` 同型缺口（仍传 `/*dx12=*/false` 且 hlsl 实参是 GLSL）：`src/AI/neural_network/operators/attention_operator.cpp:108`/`:162`/`:209`/`:257`（其通用 helper `:303-305` 已按 `ctx.backend()` 判后端）。
- ULP 度量定义（单调映射、跨 0/负数正确）：`tests/ai/neural_network/v3/test_op_parity_common.h:39`。

### 9.3 rhi / 后端（**T10.2 之后的当前实现**；行号 2026-11-20 21:20 全量重核）

- `select_backend` 平台优先级：`include/rhi/context.h:278`，优先级数组 `:282`（HEAD 基线 Win `{dx12, opengl}`；工作树 Win `{dx12, vulkan, opengl}`，vk 位由并行 C8 会话加入）。
- 候选链 `build_candidates`：`include/rhi/context.h:516`；`auto` 候选 `{dx12, vulkan, opengl}` + 未覆盖的已注册后端按注册顺序追加尾部：`include/rhi/context.h:523`；`preferred=directx12` 候选 `{dx12, opengl}`（不含 vk）：`include/rhi/context.h:538`。
- 工厂三入口：`create_with_fallback`（不抛、全败 `nullptr`）：`include/rhi/context.h:392`；`create_with_fallback_or_throw`（全败抛，文案含候选链/逐候选原因）：`include/rhi/context.h:406`；`select_with_report`（唯一候选链实现：excluded/未注册/create 异常/空 ctx/initialize 失败逐候选记原因后 continue，失败候选先 shutdown）：`include/rhi/context.h:421`，排除分支 `:437`，失败文案 `include/rhi/context.h:546`。
- 设备选择结构化日志：`include/rhi/context.h:565`（`log_selection`）、`include/rhi/context.h:589`（`capability_summary`）。
- 后端可用性探测（注册≠可用）：`include/rhi/context.h:303`（`probe_backend`）、`include/rhi/context.h:360`（`probe_backends`）、`include/rhi/context.h:212`（`backend_attempt`）、`include/rhi/context.h:225`（`backend_selection`）。
- C9 旧语义（**只在未提交的工作树开发态出现过**）：已注册 vk 失败曾直接 throw（`vk_no_fallback` 特判，T10.1 审计时位于工作树候选循环内）；`git log -S vk_no_fallback` **零提交**、现工作树**代码树**（`include/`、`src/`、`tests/`）零命中。HEAD（`d9425474`）本身不含该特判：`create_with_fallback` 本就逐候选 `continue`，Win 优先级 `{dx12, opengl}`（`include/rhi/context.h:278`）。
- `set_frame_count` 基类默认 false：`include/rhi/context.h:143`；仅 DX12 override：`include/rhi/directx12/dx12_context.h:626`。
- `device_info`：结构 `include/rhi/device.h:35`（既有 name/workgroup/SSBO/显存位置不变）；T10.2 尾部追加 `backend` `include/rhi/device.h:50`、`feature_level` `:53`、`feature_level_name` `:55`、fp16 三字段 `:61` / `:62` / `:63`、`compute_queue_count` `:65`。
- `supports_capability`（非纯虚，默认由 device_info 派生、未知键 false）：`include/rhi/device.h:232`；`supports_feature` 图形特性表仍是 10 项：`include/rhi/device.h:215`。
- DX12 真值实现：`include/rhi/directx12/dx12_device.h:437`（`get_device_info`）；adapter 真名 `:445`、专用显存 `:459`、feature level 显式候选 `:472`、fp16 设备层 `:493`、DXC 预检 `:496`、native 交集 `:497`、compute queue `:501`、SSBO 上限 `:512`。
- rhi 通用缓冲句柄：`include/rhi/buffer_pool.h:45`（`rhi::buffer_handle`）、`include/rhi/buffer_pool.h:64`（`acquire`）、`include/rhi/buffer_pool.h:68`（`release`）、`include/rhi/buffer_pool.h:162`（`stats_summary`，其 `bytes` 不含活跃缓冲）。
- rhi 已去 AI 依赖：`include/rhi/buffer_pool.h` 只 include `resources.h` + 标准库，`git grep -n --untracked "AI/" -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan` 零匹配。
- AI compute 排除 vk 与异常边界：`include/AI/neural_network/compute/compute_context.h:78`（`excluded={vulkan}`）、`include/AI/neural_network/compute/compute_context.h:83`（选择期 try/catch）、`include/AI/neural_network/compute/compute_context.h:105` / `:118`（失败/成功选择日志）、`include/AI/neural_network/compute/compute_context.h:192`（`buffer_pool()`）、`include/AI/neural_network/compute/compute_context.h:214`（`device_limits()`）、`include/AI/neural_network/compute/compute_context.h:232`（`query_vram`）。
- VK 9 处 `not_implemented`：`include/rhi/vulkan/vk_device.h:187` 至 `:238`；工厂返回真实上下文（`create_vk_context_instance`）：`include/rhi/vulkan/vk_backend.h:114`。
- 批处理默认走软 `gl_submitter`：`include/rhi/compute_shader.h:1752`（`frame_slot` 内的 `command_queue`）、`include/rhi/command_queue.h:609`；官方说明：`include/rhi/directx12/README.md:345`；既有 GLSL→HLSL 翻译器缺陷记录：`include/rhi/directx12/README.md:697`。
- bench GPU 臂：`tests/ai/neural_network/bench_inference_v1v2.cpp:270`（`--device`）；环境取证行：`tests/ai/neural_network/bench_inference_v1v2.cpp:375`。
- 探针构建接线：`tests/ai/neural_network/CMakeLists.txt:2834`；链接配方来源：`:2746`。
- T10.2 新增设备能力用例：`tests/rhi/test_device_caps.cpp:50`（`device_info_fields_present_and_in_range`）+ `tests/rhi/test_device_caps.cpp:102`（`supports_capability_matches_device_info`）+ `tests/rhi/test_device_caps.cpp:133`（`probe_backend_reports_availability`）+ `tests/rhi/test_device_caps.cpp:171`（`buffer_handle_shape`）。
- T10.2 新增回退矩阵用例：`tests/rhi/test_rhi_fallback_matrix.cpp:121`（`fallback_no_vk_throw`）+ `tests/rhi/test_rhi_fallback_matrix.cpp:181`（`vk_excluded`）+ `tests/rhi/test_rhi_fallback_matrix.cpp:209`（`dx12_preferred`）+ `tests/rhi/test_rhi_fallback_matrix.cpp:242`（`all_fail`）+ `tests/rhi/test_rhi_fallback_matrix.cpp:278`（`unregistered_recorded`）。
- 用例注册与无 DX12 机器的 skip 码：`tests/rhi/CMakeLists.txt:60`（`test_rhi_fallback_matrix`）、`tests/rhi/CMakeLists.txt:66`（`test_device_caps`）、`tests/rhi/CMakeLists.txt:67`（`SKIP_RETURN_CODE 77`）。

### 9.4 plan_hash 复现命令（G7 用）

```
# ① 合成图基线（4/4，应打印 [repro] plan_hash=dc1972e3b1876bbb）
build\tests\Release\neural_network\test_plan_repro.exe

# ② demo（D1-v3：预算 = 运行期池核心线程数（本机 32），无 --entry/--threads；
#    应打印 budget=32、plan_hash=3438dcde6ccf0240；041c8bda42cf7007 仅由 ②b 的 --threads 4 断言）
build\bin\Release\yolov8_demo\run_yolov8.exe --v3 --model yolov8n-office --frames 3

# ②b tests 侧的同一断言（含台账 + 帧校验和；[ACCEPT] PASS office_plan_hash / frame_checksum）
build\tests\Release\neural_network\test_v3_acceptance.exe --entry onnx --threads 4 --frames 1

# ③ parity 注册表（office ONNX/JSON 同 IR 同 plan：[plan] json_hash/onnx_hash=bb0067336ec62d80）
build\tests\Release\neural_network\test_frontend_onnx_parity.exe

# ④ 不含 onnx 规则（未融合：[json] plan_hash(nofuse)=9e329b572655bcbb）
build\tests\Release\neural_network\test_frontend_json.exe
```

## 10. 开放项（真正未决；已裁定项见「已关闭项」，未立项排期见「挂账」与「下一专项」）

1. **T10.3（V3 GPU 执行器）已完成（2026-11-20）；T10.4 第 1、2、3 部分均已完成（2026-11-21）**：T10.3 单帧 GPU 执行器已落地并过质量轮（门状态见 §6 T10.3）。**2026-11-21 更新**：①第 1 部分——其余 **21** 个 `test_gpu_*` 已全部构建（30→**31** target、17→**31** exe），**该批次** `ctest -R "^test_gpu_"` = **31 条 / 29 Passed / 2 Failed**；第 2 部分再 **+4** target（`test_gpu_parity_ops/_fp16/_fallback`、`test_gpu_dense_backward_dx12`）⇒ **现 35 条**，`ctest -C Release -R "^test_gpu_"` = **35 条 / 33 Passed / 2 Failed**，2 例 GL 侧首现/未定性失败按 §1.2 豁免 ⇒ §1 G1 改判「除 §1.2 豁免外全绿」；②第 2 部分——13 键逐算子对拍 + 回退档 + fp16 双轨/计数 + dense 反向 64 轮已落地（新增 4 target，`ctest -R "^test_gpu_parity|^test_gpu_dense_backward_dx12"` **4/4、13.45 s（首跑）/ 13.71 s（修复后复跑）**；门勾选见 §6 T10.4；T10.3 三条遗留已补成用例并实测，见 `gpu_backend.md` §11.5）；剩余 = 两干净窗 bench 与显存三路落盘（§6 T10.4 末两条未勾选）。**2026-11-21 第 3 部分落地**：显存三路已落盘（勾选）、两干净窗 W2/W3 已取（§6 T10.4「第 3 部分已完成」块）；门「两干净窗 GPU 相对 CPU 指标」标**部分达成**——V1/V2 的 GPU 相对值已落盘，V3 缺 bench 臂；口径缺口与补臂转 §10 挂账第 10/11 条、§8 口径限制。
2. **GLSL→HLSL 翻译器缺陷：已挂起（用户 2026-11-21 裁定「完全挂起、近期不碰」）**：`include/rhi/directx12/dx12_shader.h:587` 的 `[numthreads]` 就地替换缺陷**不修**；已知踩坑为既有 `test_rhi_dx12` 2 例（`(3,34)`/`(3,37)`，§1.2 豁免）、`dense` 修复前 `(3,33)` 与 `attention` 4 个调用点（`src/AI/neural_network/operators/attention_operator.cpp:108` / `:162` / `:209` / `:257`，§9.2）。T10.0b 以手写 HLSL 绕开；**连带 `test_rhi_dx12` 2 例与 `attention` 4 处维持既有豁免/缺口，只登记不处理**（`gpu_backend.md` §8.1）。
3. **GL 能力后续补齐路线**：三条缺口（`set_frame_count` 基类默认 false 仅 DX12 override、三队列/跨队列按帧在飞、多帧在途正确性）待补，补齐前 GL 不进 T10 交付面（§5 R3、`gpu_backend.md` §8.2）；补齐排期与验收口径未定。
4. **性能两干净窗的具体协议**：窗的时长/帧数/重复次数（如 3 次取中位数）与「干净」的进程黑名单清单，需在 T10.4 前定稿；§8 目前只钉了原则与必须记录的环境项。**2026-11-21 已按临时协议执行**（每窗静置 300 s ≥ §8 的 60 s 下限、4 臂交替、1.5 s 电源采样 + 回钉看门狗），数据见 §6 T10.4「第 3 部分」；协议细目（时长/重复次数/进程黑名单）仍待定稿。
5. **验收驱动版本登记方式**：机型已固定（裁定 e：本机 `NVIDIA GeForce RTX 5060 Laptop GPU` + 当前驱动，每轮 `[BENCH-ENV]` 取证，换机则旧数据作废重测）；但「驱动版本写进哪份台账、是否随对拍报告每次登记」未定。
6. **无 DX12 机器分级已裁定、运行期验证缺位**：裁定 d 定为「对拍/bench 类**硬失败**（非 0 退出）；普通单测 **skip(77)** 并打印原因」——已落地的 skip 分支见 `tests/rhi/test_device_caps.cpp`（共 **4** 处 `[SKIP]` + `return 77`：199、206、212、223 四个分支；`[SKIP]` 打印分别在 199、206、213、224 行）与探针 `tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp:1673` / `:1832`；本机为 DX12 真机，**未在无 GPU 机器上实测**，该项只缺真机验证不缺口径。**D1-v3 新增同一口径的落点**：`test_v3_acceptance --device dx12` 在 `compute_context::initialize(directx12)` 失败时打印 `[SKIP] 无可用 DX12 设备…` 并 `return 77`（tests/ai/neural_network/v3/test_v3_acceptance.cpp:1106 `run_dx12` 入口段），同样只缺真机验证。
7. **GPU 臂 3 帧在途的「每帧 GPU 槽/算子实例克隆」为后续项（D1-v3 登记）**：T10.3 只交付**单帧** GPU 执行器（`gpu_output_cache_` 每实例可变、不可当帧数据）⇒ demo 的 GPU 臂现为「**流水线级** 3 帧在途（队列 3、丢最旧）+ **执行级 inflight=1**（工作线程串行 `GpuExecSession::run_frame`）」。要让执行级也达 3 帧在途，需要每帧独立 GPU 槽（或算子实例克隆/多实例池），属 T10.3 之后的能力扩展，**超出 T10 范围**；在此之前 GPU 臂的显示不阻塞由「采集/显示在主线程、执行在 worker」保证（已实测：显示循环 540 次 / 完成 9 帧）。
8. **D1-v3 测试职能迁移已落地（登记）**：原 demo 内的测试职能（显式 `--entry onnx|json`、`--threads`、`--out` 结构化落盘、`--device dx12` 逐节点 CPU 参考对拍、T5 nc=4 合成多任务 IR + 七步后处理 + 时序计数）已整体迁到 `tests/ai/neural_network/v3/test_v3_acceptance.cpp`（target `test_v3_acceptance`，`EXCLUDE_FROM_ALL`、不进 ctest、probe 风格手工跑；CMake 见 `tests/ai/neural_network/CMakeLists.txt:2854`）。demo CLI 对这些开关改为**明确报错并指向 tests 目标**（不静默忽略）。后续新增 V3 测试口径应落在该目标，不再回填 demo。

> **已关闭项**：①验收机型/驱动固定（裁定 e，原「未定」）；②无 DX12 机器的 skip/硬失败取舍（裁定 d，原「需裁定」）；③`attention` 同型缺口单列与否 → 并入第 2 项翻译器裁定一并处理；④GL 池签名适配 vs G5 字面门（裁定 a）；⑤T10.0b「dense 补不上时 GPU 占比措辞」（T10.0b 落地后关闭）；⑥**链级 ULP / 链级 fp16 是否设门**（原开放项）→ **已裁定（用户 2026-11-20 22:50）**：容差门只卡算子级，链级 `max_abs` 仍设门（fp32 ≤1e-4）、链级 `max_ulp` 只作诊断不设门；fp16 只按算子级验收（`≤5e-3`）、链级 fp16 不承诺（实测 0.25）只记录 + 计数、混合精度策略另立任务。落点：§1 G2、§6 T10.3、`gpu_backend.md` §4.2/§10-6。

### 挂账（未立项；按用户 2026-11-21 排序）

> 本节只登记**顺序与范围**，不新增门、不排期；开工前须另立方案。

1. **yolov8-pose 原生多任务接入 + 魔改提速**（最前）：接真实 det+kpt 权重、真实 `[1,K,3,anchors]` 输出布局、真实七步后处理与时序，然后才谈提速；现状是 T5 合成 IR + nc=4 草种表（demo 缺省单任务 det-only），真实多任务权重与布局均未接入。
2. **GL 能力补齐**：`set_frame_count`、三队列/跨队列按帧在飞、多帧在途验证三条缺口（§1 G5、§5 R3、`gpu_backend.md` §8.2）；补齐前 GL 不进 T10 交付面。
3. **fp16 链级策略 + `conv_bn_silu` fp16 native 源 + DX12+fp16 下 `detect_head` 回退**：需先定「哪些层留 fp32」的混合精度策略、补 cbs 的 fp16 native 源；DX12+fp16 下 `detect_head` 回退源于库侧 ConvBnSiLU GPU 前向失败、且回退路径缺 CPU 输入（现状：fp16 臂 1 个节点 GPU 失败回退，§6 T10.3）。
4. **T10.5 训练 GPU 三期**：V3 train 的 GPU 反向、梯度缓冲、训练→保存→推理闭环（§6 T10.5）；T10 只做推理（§0 边界）。
5. **驱动版本登记方式；无 DX12 机器 skip(77) 真机验证；`compute_context` 先 GL 后 DX12 只能回退 CPU**：三件事口径已有（§10-5/§10-6、裁定 d/e）但仍缺落点与真机——驱动版本记到哪份台账未定、skip(77) 分支未在无 GPU 机器实测、`compute_context` 候选序先 GL 后 DX12 时 GL 落选只能回退 CPU。
6. **`postprocess.md` 8 条锚点**：**已在 2026-11-21 轮次更新到当前行号**（位移来自本谱系 T10.3 的 `include/AI/neural_network/v3/registry/registry.h` **+9 行**（`OperatorDesc::gpu_backends` 声明段）与 `src/AI/neural_network/CMakeLists.txt` **+4 行**（`v3/run/gpu_executor.cpp` / `v3/compile/gpu_device_plan.cpp`）；**提交不会移动行号**，故不能靠「提交后自愈」）；后续若再位移，**提交前同步**（`check_anchors.ps1 -Md "docs\开发手册\ai\neural_network\v3\postprocess.md"` 须 `MISMATCH=0 VERDICT=PASS`）。
7. **库侧静态析构顺序风险**：消息子系统的占位符静态表（`src/message/format_engine.cpp` 的静态 map）晚于单例构造时，退出期经 `~dx12_command_pool` 打日志可 `0xC0000409`（`std::_Xbad_function_call` → terminate）；本轮只在测试侧加预热顺序修复（§6 T10.4），**建议库侧修**（析构路径不打日志或改 crash-safe 输出）。
8. **零散文案**：demo 日志「`0x`+十进制」的历史格式、`--frames/--conf` 的 VT/FF 前导空白与十六进制浮点边界；均属历史格式/解析容忍度，只登记不改。
9. **GL fp16 fixture 与 GL 训练发散的定性**：`test_gpu_batch_norm_fp16` 的 `bn_inference_on_vs_cpu_gl`（`max_ratio=1.39491`、超限 500/8192、bound 8.7e-5）与 `test_gpu_cpu_benchmark` 的 GL 训练臂（loss 28.879→245.57、断言见 `tests/ai/neural_network/test_gpu_cpu_benchmark.cpp:283` / `:286`）均为 **2026-11-21 全量 ctest 首现**，**根因未定性**——是否由并行会话 GL/rhi 未提交改动或 GL 设备差异（renderer=`AMD Radeon(TM) 610M`）导致，需 Release 历史日志/回退验证；定性前两例按 §1 G5 豁免、不计门（§1.2）。
10. **bench 补 V3 GPU 臂**（`run_v3_round` 接 `GpuExecSession`）：现状 bench 的 V3 三臂执行体是 `v3run::Session`（CPU 解释器/内联执行）、`tests/ai/neural_network/bench_inference_v1v2.cpp:1411` 硬编码 `device="CPU"` ⇒ 本 bench 给不出 V3 的 GPU 相对值（V1/V2 已落盘，见 §6 T10.4「第 3 部分」）；补臂需另立方案，不得在本 bench 里改阈值/改口径。
11. **`[BENCH-ENV]` 补电源方案与真实 NVIDIA 驱动版本字段**：现 `tests/ai/neural_network/bench_inference_v1v2.cpp:375`（RHI 档）/ 同文件第 394 行（CPU 档）无电源字段（电源证据只能另记 `powercfg /getactivescheme`），且 `driver` 回退到 DXGI **首适配器**（本机 `unknown(AMD Radeon(TM) 610M)`、实际适配器为索引 1 的 RTX 5060）⇒ 需按适配器 LUID/索引取真实 UMD 版本，并把电源方案打印进 `[BENCH-ENV]`（口径依据 §8 口径限制、§10-5）。

**明确挂起（用户 2026-11-21 裁定，写死）**：`GLSL→HLSL` 翻译器缺陷（`include/rhi/directx12/dx12_shader.h:587`）**完全挂起、近期不碰**——**连带 `test_rhi_dx12` 2 例（`(3,34)`/`(3,37)`）与 `attention` 4 处（`src/AI/neural_network/operators/attention_operator.cpp:108` / `:162` / `:209` / `:257`）维持既有豁免/缺口，只登记不处理**（§1.2、§10-2、`gpu_backend.md` §8.1）；修好即解除豁免，但不是近期目标。

### 下一专项：执行器性能（未立项，T10 之后另开会话）

**已实测负结果（2026-11-21；`build/qa_perf_budget32/` 汇总 + demo GPU 臂观测，同机同池）**：

| 量 | 实测 | 判读 |
|---|---|---|
| demo 编译预算 `budget` 4 → 32 | 单帧 **3158 → 3055.5 ms**（≈**1.03×**，tests 同目标同输入差值法） | **实质无提速** |
| 线程扫描 8 / 16 / 32（tests 同目标同输入） | **全平** | 并行度不是瓶颈 |
| CPU 单帧 3.08 s | ≈**2.8 GFLOPS**（R9 9955HX fp32 140 GFLOPS 口径 ≈**2%**） | CPU 远未打满 |
| DX12 单帧 0.42 s | ≈**21 GFLOPS**（同口径 ≈**0.2%**） | GPU 远未打满 |

> **口径**：GFLOPS = yolov8n 单帧 ≈**8.7 GFLOP** ÷ 单帧秒数。CPU 3.08 s 取 `build/qa_perf_budget32/summary.md` 的 demo 单帧中位数 **3082.22 ms**；DX12 0.42 s 取 demo GPU 臂（`V3GpuPipe`）观测值（D1-v3 ui-camera 质量轮记「实测 GPU ~0.42 s/帧」），**不是 bench 口径**——同目录 bench 臂为 **4.47 s/帧且含 111 次逐节点对拍开销**，不可与纯 GPU 延迟混用（`summary.md` 已注明该 0.42 s 读数不在其日志范围内，故单列来源）。**来源补注**：`140 GFLOPS` = **用户提供的 R9 9955HX fp32 理论值，仓内无源码出处**；`0.42 s/帧`（DX12）= **demo GPU 臂观测（质量轮临时检查点，非 bench 口径）**。

**结论**：瓶颈**不在** bitmap 列块上限（`derive_bitmap()` 的 `blocks = min(ceil(cost/kGrain), budget)` 使 budget 同时是单节点列块并行上限）⇒ 须先做 **per-node 剖析**（CPU wall time + DX12 timestamp）再定优化面；在此之前不得把「加大 budget」当性能手段。

**拟议范围（仅登记方向，未立项）**：编译期调试层、执行期算子融合、内存池化、隐式 GEMM、GPU 命令批与去同步、fp16 补齐、调度粒度、回归门。

- [s-6be2ea3dcb] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-6be2ea3dcb（本次 17 个文件，载体共 17 个）
- [s-6be2ea3dcb] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-6be2ea3dcb（本次 20 个文件，载体共 20 个）
- [s-6be2ea3dcb] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-6be2ea3dcb（本次 22 个文件，载体共 22 个）
- [s-6be2ea3dcb] T10-d1-v3-acceptance-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-6be2ea3dcb\T10-d1-v3-acceptance-质量轮.md
- [s-6be2ea3dcb] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-6be2ea3dcb（本次 24 个文件，载体共 24 个）
- [s-6be2ea3dcb] T10-d1-v3-clarify-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-6be2ea3dcb\T10-d1-v3-clarify-质量轮.md
- [s-6be2ea3dcb] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-6be2ea3dcb（本次 25 个文件，载体共 25 个）
- [s-9d0c736af4] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-6be2ea3dcb（本次 19 个文件，载体共 44 个）
