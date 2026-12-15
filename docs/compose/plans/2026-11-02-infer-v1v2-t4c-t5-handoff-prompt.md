# 接续提示词 · My_lib 推理 V2：T4c 负载滑窗调度 + T5 DX12（T0a/T0b/T4a/T4b 已收口）

生成时间：2026-11-02T23:5x（Asia/Shanghai）
交接原因：今日作业按用户指令闭环（T4b 质量轮完成后收口），T4c / T5 / 最终质量轮顺延到下一会话。
本提示词中所有状态均为 2026-11-02 实测（非推测）。

## 0. 身份与第一动作

你是接续会话的父代理，执行 longtask-workflow。工作区：`E:\文档\work_space\C++\My_lib`。

1. 用 read 依次读三份流程文件（否则 longrun 会被拦）：
   - `C:\Users\QQ302\.dsh\skills\longtask-workflow\SKILL.md`
   - `C:\Users\QQ302\.dsh\skills\longtask-workflow\references\routes.md`
   - `C:\Users\QQ302\.dsh\skills\longtask-workflow\references\checkpoints.md`
2. `longrun {"action":"adopt","file":"docs/compose/plans/2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md"}` —— **不要重新 plan**，重复 plan 会生成第二份文件，方案与偏差台账、检查点索引就分叉了。
3. 读该方案全文（约 290 行）。重点：§1 的 C1–C12、§6 的 T4b/T5、§9 修订记录里的 **R7–R12**（2026-11-02 用户新下的裁定，直接决定性能判读口径，必须按它判，不要按旧质量门判）。
4. 读今日检查点 —— **注意：`%TEMP%\dsh-checkpoints\` 会在会话交接时被系统清理，不要依赖它**。持久归档在：
   `docs/compose/plans/2026-11-02-checkpoints/`（含 `README.md` 索引与阅读顺序，17 份检查点，与 `%TEMP%` 同名文件逐字节相同）：
   - T4a：`T4a-v2-core-p1-实现轮` / `T4a-v2-core-p2-实现轮` / `T4a-v2-core-perf-real-修复轮` / `T4a-v2-core-race-fix-修复轮` / `T4a-v2-core-quality-质量轮` / `T4a-v2-core-race-review-修复审查轮`
   - T4b：`T4b-intraop-kernels-实现轮` / `T4b-intraop-quality-质量轮` / `T4b-intraop-doc-fix-修复轮` / `T4b-intraop-doc-review-修复审查轮`

## 1. 当前阶段（实测）

| 项 | 状态 |
|---|---|
| HEAD | `94797481` docs(intraop): 行号与性能表口径订正，@160 退步标注为待 T4c 的已知限制 |
| T1/T2/T3（ONNX 段） | 已收口（上上一会话） |
| T0a 官方 onnx 直读回退 + 修三隐患 | 已收口 `8ed44e81`，质量轮通过 |
| T0b 资产缺失统一 SKIP_RETURN_CODE + MYLIB_REQUIRE_ASSETS | 已收口 `aa37e587`，质量轮通过 |
| T4a V1 定锚 + V2 引擎 + 异步在途层 + 基准 | 已收口 `138923de`（27 路径 +5918/-74）；质量轮首判未通过（竞态 UB + 文档漂移）→ 修复轮（每帧 router 互斥）→ 修复审查轮**闭环** |
| T4b 算子内多线程内核 | 已收口 `911b6717`（14 路径 +1839/-98）+ 文档 `94797481`（4 路径 +55/-19）；质量轮代码零缺陷、仅文档不通过 → 修复轮 → 修复审查轮**闭环** |
| **T4c 负载滑窗调度（今日新增）** | **未开始 ← 下一轮** |
| T5 DX12 并发提交 | 未开始 |
| T6 GL | 用户裁定挂起，不实现、不验收、不进最终质量轮 |
| 最终质量轮 | 未开始 |

串行段：**T4c → T5 → 最终质量轮**。A 段一旦开始必须整段跑完。

## 2. 工作区实体状态（`git status --porcelain` 实测）

用户并行改动（**红线**：任何提交都不得扫入，任何子代理不得写）：
```
 M include/rhi/buffer_pool.h
 M include/rhi/opengl/gl_buffer_pool.h
 M include/rhi/opengl/gl_context.h
 M include/rhi/opengl/gl_device.h
 M include/rhi/opengl/gl_multi_gpu.h
 M include/rhi/opengl/gl_vram_monitor.h
 M tests/rhi/CMakeLists.txt
 M docs/compose/plans/2026-10-27-t9-handoff-prompt.md
?? tests/rhi/test_gl_buffer_pool_overflow.cpp
?? docs/开发手册/rhi/            （整目录未跟踪）
?? docs/compose/plans/{2026-10-27-cpu-bf16-accel,2026-10-27-cpu-bf16-handoff-prompt,
   2026-10-31-cqglw-taa-v2-rev-draft,2026-10-31-cqglw-taa-v2-rev-handoff-prompt,
   2026-11-01-infer-v1v2-parallel-and-onnx-protocol,2026-11-02-infer-v1v2-onnx-handoff-prompt,
   2026-11-02-infer-v1v2-t4c-t5-handoff-prompt}.md
```
`docs/compose/plans/**` 按惯例**一律不提交**。

## 3. 用户已拍板的关键裁决（不要推翻）

旧约束 C1–C12 见方案 §1。今日新增（R7–R12，方案 §9）：

- **R7**：T4a 的 CPU 档 2.5× 按 2.27×（当时是合成小图）准许，但要求补真实 yolov8n 实测；2.5× 正式验收后移到最终质量轮（T4b/T5 之后、DX12 主战场），断言不放宽、只推迟判定期。
- **R8**：真实模型主力路径用 **T3 识别器**（`tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` → `load_ultralytics_onnx` → 库内融合形态 → `engine->load`）；`yolov8n-office-old/` 的 onnx+config 配对产物**降为对照/回归档**。
- **R9**：CPU 推理侧绝对性能慢是既定事实（@640 约 2637ms/帧、@320 651ms、@160 167ms），**CPU 内部计算优化另行排期，不在本期**；性能主战场 DX12 属 T5，不属 T4a/T4b；T4b 的验收收窄为「CPU 加速比断言读数正确」。用户后续澄清：**R9 的「CPU 提速」指内部计算优化，与算子内多线程（T4b/T4c）无关**。
- **R10**：**T5 必须检测并打印 DX 调试层是否开启**（`D3D12GetDebugInterface` 取 `ID3D12Debug`/`ID3D12Debug1` + 设备 `QueryInterface(ID3D12InfoQueue)`），调试层会多出 2–3 倍性能开销；基准 `[BENCH-ENV]` 行必须含该字段。
- **R11**：**性能比较必须是「同状态下的两臂」**——V1 基线也可能是在调试层开启下采的，调试层按 dispatch 计开销而 V1 是逐算子 `submit_and_wait`，比值同样会失真。同一进程同一状态测两臂、逐臂打印状态并断言一致；状态为 ON 时**两臂数字同时作废**，须关闭调试层重采 V1 基线。
- **R12**：T4a 修复轮后测到的 2.151×/2.173× 按**环境问题归置**（A/B 三组证明锁与轮次交替无可测开销；同晚 V1 读数漂 69%）。**今后一切性能读数必须带采样日期与机器负载说明，禁止跨窗口比较。** 2.5× 正式验收在安静窗口重测。

其它关键裁决（前几轮，见方案 §8/§9）：V1 = 现有串行推理行为零变化（三处强制同步位置不动）；rev 只经引擎初始化参数（不进 config、不做 CMake 宏、缺省 V1）；V2 = 单引擎 + 单套算子 + 单份只读权重；3 帧在途由 `AsyncParallelEngine` 承接（缺省 3、可配、保序、满队列丢最旧并计 dropped）；解码留在调用线程；GL 本期不做并行；T6 挂起；测试分级（实现轮只跑定向单测，全量留最终质量轮）；C7 改为「与基线红名单比对、不得新增红」。

## 4. 工具 / 权限现状（重要）

- DSH 把 **pwsh 子进程限制在 Low 完整性级别**（用户明言无权干预）：子代理 pwsh 可读工作区、可写 `%TEMP%`，工作区写入可能被 no-write-up 拒绝；**但 ctest 在 pwsh 里能正常跑**（只写 `build/Testing/Temporary`）。
- **父会话 pwsh 是 Medium 完整性级别**，可写 `build/` 与 `.git/`：**git 提交一律由父会话做**（用户裁定「git 提交在父会话做最小提权即可」）。
- **构建类命令（cmake/msbuild）必须走 `build` 工具**，它把命令作为审批弹窗回传给用户并带编译写权限。用 pwsh 跑 cmake 是**错工具**。
- **遇权限拒绝的处理口径（用户 2026-11-02 明确）**：先审视你用的工具是否正确——工具错就换正确工具（cmake → `build` 工具）；工具正确才用**最窄够用**的 `sandbox_permissions` 重试同一命令。不得改 ACL / 降完整性级别 / 换构建目录 / icacls / 取所有权。
- **父会话连续第 3 次写操作前必须 `longrun {"action":"note"}`**，它弹审批并重置写入预算；被拒则改为派子代理。
- **子代理深度恒为 1**，禁止再派 subagent。
- 每个子代理提示词都要写明：不预置 `sandbox_permissions`、被拒先换工具再最小提权、深度恒为 1、禁止 `git add/commit`（提交留父会话）。

## 5. 立刻要做的事：T4c（负载/规模感知的算子内并行宽度决策）

### 背景（今日实测）
- T4b 在 `AI/neural_network` 里用**静态经验阈值**决定是否把算子切块并行：
  - `conv2d_operator.cpp:116` `kConvColMinColsPerBlock = 256`（列）
  - `pooling_operator.cpp:650` `kPoolMinElemsPerBlock = 2048`（元素）
  - `concat_operator.cpp:55` `kConcatMinElemsPerBlock = 16384`（元素）
- 并行宽度上限只来自 `DAGNode::num_subtasks`（`dag_builder` 按算子类型声明，`BuildOptions::declare_intraop_subtasks` 缺省 false）。
- **`AI/neural_network` 内不存在任何负载/滑窗感知的并行宽度决策**（质量轮已全仓 grep 穷举）：
  - `RuntimeScheduler::set_bitmap()`（`runtime_scheduler.h:107`）**全仓零调用方** ⇒ `runtime_scheduler.cpp:195` 的 `decide_subtask_count(eff)` 分支永不执行；
  - `DAGNode::set_subtasks_by_bitmap()`（`dag_node.cpp:22`）**全仓零调用方**；
  - 推理链（V1 `InferenceEngine` / V2 `ParallelInferenceEngine`）**根本不经过 RuntimeScheduler**；
  - 活的实现只在**旧模块** `AI::network::core::bitmap_manager`（`src/ai_network/core/bitmap_manager.cpp:62`，`pending_intra_avg()` 5 次采样窗口，`include/AI/network/core/bitmap_manager.h:68`），消费方是旧 `yolov8_network.h`。
- T4b 后果：**@160 单帧延迟净退步 2.7~5.9%**（1.059/1.027/1.044，p50 base→wide），@320 省 1.0~1.1%、@640 省 5.0%、合成对照省 43.5%。原因：小块每块工作量过小，块派发/收割临界路径开销盖过节省。

### 用户对 T4c 的明确定位（2026-11-02）
> 「**绝不复用，但可以借鉴构造**，即管理为线程池的上一层薄逻辑封装，只做性能滑窗 + 榨干 runtime 线程池能提供的所有线程性能（旧方案为算子内/外共用一个池子（底层逻辑：不为单一模块魔改整个库的基层），线程高负载时根据滑窗信息减少并行值，在空闲时激进恢复并行度）。新模块可以基于这个并更加智能点。」

拆成硬性要求：
1. **新写 `AI/neural_network` 原生模块**，不复用 `AI::network::core::bitmap_manager` 的实现，不引用它；旧模块保持不动（可能是待退役路径）。
2. **薄封装在 runtime 线程池之上**：只做「性能滑窗 + 榨干线程池并行度」，**不改库基层**（不改 `thread_pool` 的既有语义）。
3. **算子内（intra-op）与算子间（inter-op）共用同一个 runtime 池**，不新增第二个池。
4. **负载感知滑窗**：高负载时按**窗口均值**削减并行度（稳），**空闲时用瞬时值激进恢复**（快）。
5. **比旧方案更智能**：除池占用外，还应纳入**算子规模**（MAC 数 / 输出元素数）、**在途帧数**、**当前帧内就绪节点数**等信息；对 @160 这类小块应自动判定不值得切并行（这是修复 2.7~5.9% 退步的关键）。
6. 决策结果**取代** T4b 的三处静态阈值（或与之协同：由决策器统一给出宽度，阈值退化为内部细节）。
7. 不得破坏 C1：V1 路径 `inference_engine.cpp` 保持零改动、`num_subtasks` 缺省 0、V1 输出/提交次数/读回次数/解码位置不变。
8. 不得破坏 T4a 的每帧 `router_m` 互斥与锁序（`op_guards_[i] → router_m`），不得引入池内嵌套提交+等待。
9. 不引入第三方依赖；不做「为单模块魔改库基层」。

### T4c 的验收（建议）
- **先做「检测」**：决策器能对每个算子判定「并行是否值得」，给出可观测依据（规模/负载/决策结果/预计收益），并记录到统计。
- @160 单帧延迟**不再退步**（同进程交替成对测，比值 ≤1.0 或与 1.0 无统计差异）。
- @320/@640/合成档的既有收益**不回退**（0.989/0.990/0.950/0.565 作为对照基线）。
- 一致性：算子内并行结果与单线程**逐位一致**（沿用 T4b 的 memcmp 口径，118 次对拍）。
- 高负载削减 / 空闲恢复两条路径都要有可造场景的单元测试。
- 只跑定向单测；基准同进程交替成对测、带日期与机器负载。

### 需要用户裁定的开放点
- 640 原生分辨率是否要正式采样（单臂单档约 26 分钟）——今日未定。

## 6. T5 的已知要求（T4c 之后）

方案 §6 T5 + R10 + R11，要点：
- `compute_shader` 的 dispatcher 从单槽 `deferred_pending_` 扩为按帧多槽（每帧独立 recorder 与批状态）；推理 V2 路径改为**每帧一次 `begin_batch → end_batch_submit`**。
- `dx12_command_pool` 的 allocator 池加锁；每队列 fence 支持多值在飞与按帧等待（解除「同一时刻至多一次 DIRECT fence CPU 等待」对 V2 的限制，V1/训练路径保持原状）；帧数从硬编码 2 改为可配 ≥ `max_inflight`。
- `buffer_pool` 回收改用**按在途帧 epoch** 而非全局 `submit_seq`。
- DetectHead 三输入改用 `get_as_cpu_multi` 合并读回。
- **DX 调试层探测与打印（R10）+ 同状态两臂要求（R11）**。
- **`parallel_inference_engine.md §8` 的「RHI 下帧内 inter-op 关闭」与代码 `use_interop`（`parallel_inference_engine.cpp:570-572` 只判 `enable_interop/pool_ready/in_pool`）不一致——T5 一并收口**（要么在 RHI 下真的关闭并计数，要么改文档）。
- 顺带做一次**文档行号清扫**（4 处，纯行号零语义）：`concat_operator.md:211` 的 `:228-266`（实止 `:263`）、`conv2d_operator.md:292` 的 `:332-377`（实止 `:376`）、`conv2d_operator.md:292` 的 `:83-205`（实止 `:207`）、四篇沿用的 `intraop_parallel.cpp:116-127`（实为 116-126）。

## 7. 今日已实测确认的事实（可直接引用，省重复调研）

### 架构（T4a 落地）
- `IInferenceEngine`（`include/AI/neural_network/inference/i_inference_engine.h`）：V1/V2 共同契约 + `supports_concurrent_predict()`（缺省 false）+ `requires_dedicated_driver_thread()`（缺省 false）。
- `InferenceEngine`（V1）挂基类，**`inference_engine.cpp` 零改动**：逐算子 `submit_and_wait` `:293`（串行 for）/ `:322`、`:363`；逐次 `get_as_cpu` `:373`、`:391`；调用线程解码 `:552`、`:600`。
- `InferRev{V1,V2}` + `create_inference_engine(InferRev = V1)`；V2 → `ParallelInferenceEngine`；未知 rev → `nullptr` + 错误日志（不静默退化）。全仓无 rev 配置键、无 `MYLIB_AI_INFER_REV`。
- `AsyncParallelEngine`：`max_inflight` 缺省 3、可配；保序交付；满队列丢最旧 + `dropped`；引擎声明 `requires_dedicated_driver_thread()==true` 时用专用帧线程，否则走池任务；池只 `submit_lightweight`、**绝不二次 init**。
- `ParallelInferenceEngine`（V2）：单引擎/单套算子/单份权重；每帧独立 `FrameState`（含独立 `TensorRouter` + `FrameState::router_m` 互斥 `:150`，锁序 `op_guards_[i] → router_m`，与 `frame->m` 不嵌套）；帧内 inter-op 走全局池（驱动线程自己跑一块 + 其余 fire-and-forget，池任务内只提交不等待）；每算子守卫覆盖 forward+交接；GPU 输出以 `shared_ptr<rhi::buffer>` 句柄交接；**RHI 下帧级串行并显式计 `serial_frames`**。
- `num_subtasks`：`BuildOptions::declare_intraop_subtasks` 缺省 false（V1/训练零变化）；T4a 由 `dag_builder.cpp:103-121` 按算子类型声明、`:589-607` 写入。
- intra-op 提示是**线程局部**（`core::intraop_subtasks()` / `intraop_subtask_scope`，`gemm.cpp:159` 起）；**子线程必须重新置位**，否则并行度静默丢失。
- `gemm_mt` 按 **M 行块**切分、块间无归约 ⇒ 与单线程**逐位一致**；`gemm.cpp:229` 是唯一路由点（`t_intraop_subtasks>1` 才走 mt）。

### T4b 落地
- `include/AI/neural_network/core/intraop_parallel.h` + `src/.../core/intraop_parallel.cpp`：公共块执行器 `run_intraop_blocks(blocks, block_hint, kind, fn, ctx)`；调用线程跑块 0（work-sharing）；投池块入口重新置位提示；**`in_pool_task` 检测 → 内联退化**（不提交+等待，计 `fallback_in_pool`）。
- conv2d：块=连续行单元，块内只写自己的列区间；**块数≥2 时块体 `block_hint=0`**（块内 gemm 走单线程）⇒ 与 `gemm_mt` **二选一**，无超额订阅；块数=1 时整段走原路径把提示留给 `gemm_mt`。
- pooling：按输出行切分，first-max/argmax/sum-count 与单线程逐字相同；concat：按输出行 memcpy，零归约。

### 性能基线（CPU = AMD Ryzen 9 9955HX 16C/32T、AVX-512、池 32 线程）
- V2 加速比（真实 yolov8n，在途 3，200 帧×3 轮中位数，2026-11-02 21:34 采样，机器负载低）：office@160 **2.883×**（逐轮 2.882/2.881/2.885）；official@160（T3 识别器主档）**2.878×**；合成@96 2.353×；@640 少帧诊断 2.486×。
- 单帧延迟（在途 1）：@160 e2e p50 比 **1.042（V2 慢 4.2%）**，`--intraop 1` 复测 1.001 ⇒ 全部来自 intra-op 池开销。
- CPU 绝对性能：@640 约 2637ms/帧、@320 651ms、@160 167ms（随像素近线性）。**CPU 提速另行排期（R9）。**
- T4b intraop 成对（60~100 帧、同进程交替）：@160 1.059/1.027/1.044（退步）、@320 0.989/0.990、@640 0.950（6 帧验证档）、合成 0.565。

### 环境现象（只记录、不当回归）
- `test_inference` 直跑/ctest 常在**退出期** `0xC0000005`（线程池×日志析构竞态，`docs/compose/plans/2026-10-14-fp16-p4-r3-handoff-prompt.md:52` 已登记，改动前二进制同样复现）。判红绿以 `[ PASSED ]` 用例计数为准。
- 逐个/批量运行大量**新编译未签名 exe** 会触发杀软启发式批量扫描（ctest 一次拉起 7 个 exe 时出现过）；不是安全事件。
- 性能读数漂移极大（同晚 V1 在 4.12–6.95 fps 间漂 69%）；基准必须**同进程交替**、带日期与负载、**禁止跨窗口比较**（R12）。
- `git ls-files` 偶发 `fatal: unable to read tree <sha>`，是仓库既有悬垂对象，与近期提交无关。

## 8. 测试与环境命令

- 构建目录 `build/`（VS 18 2026 生成器，`MYLIB_BUILD_TESTS=ON`）。构建走 **`build` 工具**：`cmake --build build --config Release --target <目标>`。
- ctest 精确锚定（**禁止宽过滤器**，宽带会卷入 40 个目标含 GPU 三后端对拍与久不返回的陈旧探针）：
  `ctest --test-dir build -C Release -R "^(test_intra_op_parallel|test_parallel_inference|test_async_parallel|test_inference|test_async_inference|bench_inference_v1v2_smoke|bench_inference_v1v2_real_smoke)$" --output-on-failure`
- 禁止：全量 ctest（留最终质量轮）、GPU/DX12/GL 三后端对拍（`test_yolov8`、`test_yolov8_memory`、`test_yolov8_wgeo_monitor_probe`）、`run_yolov8.exe`（交互式菜单+相机+GUI，属探针）。
- 资产：`tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx`（12.8MB，未入库，**T3 识别器主档**）、`examples/yolov8_demo/res/models/yolov8n-office-old/`（配对产物，对照档）、`examples/yolov8_demo/res/models/yolov8n-office/`（官方直出无 config）。缺资产走 `tests/ai/neural_network/asset_skip.h` 语义（返回 77 → ctest 记 Skipped；`MYLIB_REQUIRE_ASSETS` 置位 → 1 → Failed）。资产**禁止改名/删除/提交**，须临时改名时同一命令内 try/finally 恢复并复算 SHA256。
- 构建目录与用户并行构建共享：`LNK1104` / `[resource busy or locked]` 先重试一次。

## 9. 每轮怎么做

- 每任务派一个子代理做实现轮（深度恒 1）。提示词自包含：任务、涉及文件、验收标准、检查点名、读写边界、工具口径、测试范围与禁区。
- 实现轮结束前子代理必须 `longrun {"action":"checkpoint", ...}` 写检查点，round 取 `实现轮/质量轮/修复轮/修复审查轮`，每轮独立文件、不得覆盖。建议 ASCII 任务名：`T4c=intraop-sched`、`T5=v2-dx12`。
- 质量轮另派**只读**子代理（不改代码），拿检查点索引本轮全部改动，输出通过/未通过 + 具体问题（file:line + 命令 + 实测输出）。**父会话只信质量轮结论**，实现者报的数字要质量轮独立复算。
- 未通过 → 修复轮（只处理质量轮所指问题）→ 修复审查轮。
- 父会话负责：git 提交（只暂存显式路径，禁止整库 add；提交前 `git status --porcelain` 核对、提交后 `git show --stat --oneline HEAD` 复核、提交后确认用户并行改动仍在）、方案修订（`docs/compose/plans/**` 只能父会话改）、以及 Low IL 子代理做不了的写工作区操作。
- 全部通过后做最终质量轮（全量 Release ALL_BUILD + 104 个 ctest 目标 + 用例计数 + 基准两臂 + 手册全量核对），然后**停下来问用户**，不得自动收尾。

## 10. 必须盯住的坑

1. **性能读数**：禁止跨窗口比较；必须同进程交替、带日期与负载；不达 2.5× 时调调度错位策略，**不许调断言**。DX12 下还要遵守 R10/R11（调试层状态 + 两臂同状态）。
2. **T4c 的核心是「不该并行时别并行」**：静态阈值是根因；决策器要能对小块判定「不值得」，否则 @160 的 2.7~5.9% 退步修不掉。
3. **算子内多线程的一致性**：必须固定累加顺序（T4b 已做到 memcmp 逐位一致），否则 ≤1e-5 会被打破；子线程要重新置位线程局部提示。
4. **死锁面**：池任务内不得「提交+等待」；算子守卫（`op_guards_`）与 `router_m` 的锁序固定为 `op_guards_[i] → router_m`；块体不得取守卫/`router_m`。
5. **超额订阅**：conv2d 与 `gemm_mt` 必须二选一（`block_hint=0` 已解决），T4c 改动决策器时**不要破坏这条**。
6. **V1 零改动**是硬约束：`inference_engine.cpp` 必须保持零 diff。
7. **提交范围**：只暂存本任务显式路径；`include/rhi/**`、`tests/rhi/**`、`docs/开发手册/rhi/**`、`docs/compose/plans/**` 是禁区。

## 11. 待用户裁定 / 仍开放

- 640 原生分辨率是否要正式采样（单臂单档约 26 分钟）。
- C1 的「提交次数 / 读回次数遥测断言」仍**无任何用例**（不改 `inference_engine.cpp` 就没有插桩点）——最终质量轮前需要决定：接受结构性证明，还是允许为遥测在 V1 加只读计数器。
- 基线红名单（3 个红：`test_yolov8` #6 three_backend_compare、`test_yolov8_memory`、`test_yolov8_wgeo_monitor_probe`，exe 时间戳均 2026-10-22，早于本期全部提交）+ 环境性红（中文路径 CWD 下 `test_onnx_standard_export` 约 2 个用例写临时文件失败）——留最终质量轮与实测一并定性。
- 出框判据偏弱（非拦路）：目前只证「非 NaN / 非退化」。

## 12. 本次父会话产生的记录

- 方案文件已追加修订记录 **R7–R12**（未入库，按惯例），并订正 R9 的记数偏差（2.886→2.883、1.061→1.042、2.490→2.486）。
- 检查点（`%TEMP%\dsh-checkpoints\`）：T0a/T0b 各 `-done-实现轮` 与 `T0a-T0b-quality-质量轮`；T4a 六份；T4b 四份。
- 今日提交：`8ed44e81`(T0a) → `aa37e587`(T0b) → `138923de`(T4a) → `911b6717`(T4b) → `94797481`(T4b 文档)。
- 今日文档：新增 `inference/{async_parallel_engine,infer_rev,parallel_inference_engine}.md`、`core/intraop_parallel.md`；更新 `inference/{inference_engine,async_inference_engine}.md`、`operators/{conv2d,pooling,concat}_operator.md`、`core/gemm.md`、`runtime/{dag_builder,dag_node}.md`、`README.md`。README 计数：core 12/4/12、合计 105/67/102（物理核对通过）。
