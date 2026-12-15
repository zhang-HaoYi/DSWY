# v3-executor-perf-profiling

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-21T12:05:26.262Z
> 会话：s-1b1f63cca7（session-d7f43ba4-0961-4253-8ab3-f2f55b29fac5）
> 路线裁定：T1 与 T2 可并行（接口契约由方案固化：T2 按 T1 抽象头的约定签名编码，T1 若签名调整须先通知）；T3 独立，与 T1/T2 并行；T4 独立于 T1–T3（改共享算子），可并行但位级验证须单独跑；T5 依赖 T1/T2/T4 全部落地，作为最终质量轮的执行体。今晚窗口内优先 T1/T2/T3，T4 视剩余时间排入或移交接续会话。A 段（共享模块）一旦开始须全部跑完，最终质量轮全量覆盖。

---

## 0. 目标与范围

V3 执行器性能专项。先建「编译期零开销的性能调试层」（rhi 侧 debug 时间戳总体抽象 + DX12 实现；v3 侧逐算子 CPU 墙钟 / 节点内实际并发度 / 池投递数与任务时长分布 / 帧级与传输级分段），再用 profile 取证定位瓶颈，按证据依次推进「去同步与命令批」「conv 算子内并行十六列对齐」「内存池化 / 隐式 GEMM / 执行期融合」。目标机 CPU 侧现状 3.08 s/帧（office@640，≈2.8 GFLOPS），参照系 i5-14 20 线程 640 边 ≈80 ms（≈108 GFLOPS）；DX12 侧无可信基线，须先测。门分两类：硬门（位级不变、runtime/禁区零改动、证据质量、不比自身基线更慢）与方向门（阶段目标带，只报数不判 FAIL）。时序基线因机器无干净窗转为同进程交错 A/B 比值，可挂账；数值基线不挂账、必须同源重录。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 编译期开关零开销：profile 关闭时整段被 #if 剔除，不留分支、不留计数器、不留字符串** | **口径已裁定（2026-11-21 22:00，见 §4.1 裁定 A）**：允许 `V3PROF_*` 宏式插桩替代逐点 `#if`，但关闭态必须**无残留标识符、无真实计算**（`false`/`(void)0` 展开后若留下变量名或仍执行 `steady_clock::now()` 即 FAIL） | 关闭态构建后对目标 obj/exe 做 strings 检索，profile 专属 schema 串与字段名 0 命中；**且** `__prof`/`prof_frame_ms`/`next_profile_frame_seq_` 在 executor.obj / gpu_executor.obj 内 0 命中，并做灵敏度对照（同 obj 内能查到 `V3R1003` 等既有串）证明检索有效 |
| **C2 profile 开关前后数值位级相同：同输入 on/off 输出逐字节相等** |  | 新增长期用例，两态输出 memcmp==0 且 max_abs==0，作为硬门进 ctest |
| **C3 退出期输出不得使用 message 模块（历史 0xC0000409 / 0xC00005 退出竞态）** |  | 退出路径只走直接 I/O（fwrite/std::fputs 到 stderr 或显式文件句柄）；grep 证明退出路径无 print/MES 调用 |
| **C4 runtime 模块零改动（thread_pool.* 语义与 init 口径不动）** |  | git diff --stat -- include/runtime src/runtime 输出为空 |
| **C5 v1/v2 生产路径仅允许用户裁定的 conv_col_slice 十六列对齐一处改动** |  | git diff 的 AI 算子改动白名单化并逐行说明；其余 operator/inference 文件零改动 |
| **C6 rhi 不得新增 AI 依赖** |  | grep 新增/修改的 rhi 文件，无 AI/ 头引用 |
| **C7 不改顶层 CMakeLists 与 cmake/ 目录** |  | git diff --stat -- CMakeLists.txt cmake/ 输出为空 |
| **C8 不改 v3/run/processors、v3/train、v3/loss、v3/data** |  | git diff --stat 对这些路径输出为空 |
| **C9 库头 include/AI/neural_network/inference/infer_rev.h 不动** |  | git diff -- 该文件输出为空 |
| **C10 bench 既有阈值与断言行一行不动，只允许新增 V3 GPU 臂** |  | git diff 对 bench 的删除行数为 0（纯追加）；既有断言字符串 git grep 计数与基线一致 |
| **C11 时序基线可挂账（无干净窗），数值基线不挂账** |  | 时序结论一律以同进程交错 A/B 比值给出并标注窗口质量；数值台账（13 键、回退位级、plan_hash、良态 ULP）变更必须在检查点登记旧值→新值 |
| **C12 方向门不判 FAIL：阶段目标带只报数并标注带内/带外** |  | 质量轮报告格式固定为『硬门 PASS/FAIL + 方向门实测值与带位判定』，方向门带外不阻断后续阶段 |
| **C13 子代理深度恒 1：父会话只派一层，子代理不得再派** |  | 每次派发的 prompt 显式禁止再派；list_agents 的深度不超过 2 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| CPU 单帧耗时（office@640，demo/bench 同目标） | 3.08 s（≈2.8 GFLOPS；build/qa_perf_budget32 中位数 3082.22 ms） | 方向门带：阶段1 1.5–1.0 s｜阶段2 0.6–0.4 s｜阶段3 0.2–0.1 s；方向 0.08 s（参照 i5-14 20线程 640≈80 ms≈108 GFLOPS） |
| DX12 单帧耗时（office@640） | 无可信基线（0.42 s/帧仅质量轮自述、仓内无源；bench 臂 4.47 s/帧含 111 次对拍开销，不可用） | 先测新基线；方向门：不慢于同阶段 CPU，越快越好 |
| CPU 占用（32 线程机，V3 CPU 臂） | 峰值呈深 V 与高峰交替，约 11% | 调试层先给出逐节点并发度与投递分布；优化后目标由 profile 定，不预设数字 |
| DX12 侧 CPU 占用与显存 | GPU 臂 CPU 约 6%（融合算子回退下 <10%）；显存几乎不增长 | 调试层量化；去同步后 CPU 等待下降，显存由内存池化任务处理 |
| profile 开关前后数值一致性 | 该设施尚不存在 | 硬门：同输入 on/off 输出 memcmp==0 |

## 3. 明确不做

- 不 adopt T10 方案（只读参考），本专项另立方案
- 不做 T10.5 训练 GPU（v3 train 的反向、梯度缓冲、训练闭环）
- 不改 v1/v2 的数值口径与断言基线（唯一例外是用户裁定的 conv_col_slice 十六列对齐）
- 不做 GPU 三队列/跨队列按帧在飞、多帧在途执行级并行（T10 挂账第 7 条）
- 本阶段不补 conv_bn_silu 的 fp16 native 源、不动链级混合精度策略
- 本阶段不做显式 GEMM 重构与缓存分块（属阶段 2，待 profile 证据）
- 本阶段不做执行期算子融合（属阶段 3，待 profile 证据）
- 不改 runtime 线程池实现，也不改 AI 侧对池的使用语义（只加观测）
- 不因性能目标放宽任何位级门或容差门

## 4. 关键决策

- 调试层开关放 cpp（入口处声明变量、rhi 与 v3 内部 #if 展开），不经 CMake option——用户裁定，避免触碰顶层 CMake 禁区
- rhi 侧做 debug 总体抽象 + 后端挂载，DX12 下挂 query heap/timestamp，GL/VK 留实现位——用户裁定，符合 rhi 设计哲学
- 退出期输出绕开 message 模块，走直接 I/O——用户裁定，规避 0xC0000409 / 0xC00005 退出竞态
- 门分两类：硬门（位级不变、禁区零改动、证据质量、不比自身基线更慢）+ 方向门（阶段目标带，只报数不判 FAIL）——用户裁定『门不是硬性，是方向，不能差太多也不能定太死』
- 无干净窗 ⇒ 时序结论一律用同进程交错 A/B 比值，绝对秒数仅参考并标注窗口质量；时序基线可挂账
- 数值基线不挂账：共享算子改动后 13 键/回退位级/plan_hash/良态 ULP 必须同源重录并登记旧值→新值（几秒钟即可，不需要干净窗）
- conv 算子内并行按用户裁定改共享算子（方案 A），不在 v3 侧另造一份
- bench 是性能正式口径，demo 是交付演示程序、不放测试——用户裁定（纠正父会话先前提议）
- 怀疑对象是 AI 侧对 runtime 池的使用方式，不怀疑 runtime 本身；runtime 零改动，只加观测
- 任务路线全为 1（共享 rhi 与 AI 算子层，T5 为最终质量轮）

### 4.1 实施期追认裁定（2026-11-21 22:00，父会话）

质量轮提出四条口径问题，逐条裁定如下；后续以本节为准。

| # | 问题 | 裁定 | 理由 |
|---|---|---|---|
| **A** | 宏式插桩（`V3PROF_*`）是否满足 C1（方案字面写「git grep 证明调用点全部包在 #if 内」） | **接受宏式插桩**，但关闭态须**无残留标识符、无真实计算** | 宏保住调用点可读性，否则 executor.cpp 被 `#if` 切碎。质量轮实测三处漏残留（`prof_frame_ms` 真算一次 `now()`、`++next_profile_frame_seq_`、lambda 捕获的 `__prof`）⇒ 已列为必修并由修复轮修复 |
| **B** | on/off 跨构建位级门未自动化（同一 exe 无法跑两种编译态） | **接受手工指纹比对**，不要求 CI 脚本 | 宏控制类型是否存在，单 exe 双态是结构性不可能。以 `fnv1a64=116892407060c9e3` 为指纹，ON/OFF 两侧逐字符相等即过 |
| **C** | `peak_concurrency` 按 (帧,节点) 计数，答不了「池有没有被用满」 | **T5 归因口径降级为「该节点内块是否全部并发」**；不补池级并发字段（本阶段） | `peak=8` 只说明本节点 8 块并发，可能仅占 32 线程池的 8 个。补池级字段需另立任务；T5 不得宣称「池未被用满」 |
| **D** | GPU 时间轴（T1 消费）是否列为本阶段交付 | **降级为可选、默认关闭、不作为交付** | `attach_rhi_timeline()` 全仓 0 调用者，JSON `timeline` 恒 `[]`，链路从未被编译过；且实测占 ~197 MB 显存、0.108 ms/mark。T5 的 GPU 侧证据只靠 `frame_ms` 与 `downloads` 计数，拿不到「GPU 在算还是在等」的细粒度 |


### 4.2 第 7 棒追认裁定（2026-12-10，新增相：调试层开启态性能专项）

用户原话与逐条裁定见下方；本节优先于 §6 中与本相冲突的任何旧表述。

| # | 问题 | 裁定 | 理由 |
|---|---|---|---|
| **E** | 「v3 调试层」指什么 | **就是 `MYLIB_V3_PROFILE` 这一处主开关**（`include/mylib/debug_profile.h:44-50`），它派生 `MYLIB_DEBUG_PROFILE`（`:64`）→ rhi 的 `RHI_DEBUG_ENABLE`（`include/rhi/debug/rhi_debug_config.h:70-72`）。用户原话：「v3自己有一个调试层，这个调试层开启后会连带rhi调试层一起开」 | 该开关是纯预处理头（零依赖、零类型、零函数），**不在 rhi、不在 runtime** ⇒ 优化调试层自身开销不必撞 C4/C7 |
| **F** | 调试层与 `_DEBUG` 的绑定 | **解开强绑**：调试层可手动定义打开，不要求必须用 Debug 构型。用户原话：「调试层可手动定义打开，不必强绑debug」 | 构建强制 `--config Release`（不带会失败），而现缺省 `_DEBUG ? 1 : 0` ⇒ Release 下取证开态拿不到。`debug_profile.h:44` 的 `#ifndef` 兜底使手动打开技术上可行，须做成可编辑的显式旋钮 |
| **G** | 验收口径 | **先出热点清单与优化前后实测数字，阈值由用户看完再定** | 与既有「门是方向不是硬性」一致；整网数值阈值本就挂账（3.81e-5 豁免未解），再加一个性能硬门会变成新欠账 |
| **H** | 禁区收放 | **按 STANDARDS §8「功能复用与反哺」允许对库缺陷反哺，但对外 API 一行不动**：内部优化、外部无感。用户原话：「按照 编写规则 允许对库缺陷进行反哺，但需要保证调用api不动，即，内部优化，外部无感」 | `STANDARDS.md:269-271` 明文授权反哺；C4/C5/C6/C7 的禁区语义收窄为「不改对外契约与生产行为」，而非「不许动文件」 |
| **I** | CPU 侧测试预算 | **不做整网 A/B，只做单算子微基准** | 前车之鉴：`old/t7_cpu_ab` 12 run（每个 173–304 s）仍「无结论」（6 对比值中位 1.042、区间 [0.829,1.182] 横跨 1.0，窗口 CPU 占用 26%–77%）。用户原话：「cpu测试耗时较长且干扰大」⇒ 放弃整网 A/B，改秒级可重复的算子微基准。**本相不得宣称任何整网 CPU 收益** |
| **J** | rhi 共享路径上的 10 处无条件日志 | **允许改为门控**（关闭态零执行、开启态输出不变） | 测绘实证：`include/rhi/directx12/dx12_shader.h:292-311` 的 4 个 `has_*_shader()` 内部无条件 `print(MES::_log,...)`（每次建管线都跑，且 `_log` 恒落盘，见 `src/message/print.cpp:805`）+ `include/rhi/compute_shader.h` 6 处不在 `enable_debug_log` 门控内 ⇒ 不改则「调试层关闭态零开销」（C1）事实上不成立 |
| **K** | `compare_per_node` | **保持缺省 true，只在取证时显式关掉** | `include/AI/neural_network/v3/run/gpu_executor.h:64` 缺省 true ⇒ 每 GPU 帧多跑一遍纯 CPU 参考 + 逐元素 `measure()`（`gpu_executor.cpp:99-126`），是现有 GPU 读数最大污染源；翻缺省会连带重录全部 GPU 台账并丢掉逐节点对拍保护 |
| **L** | GPU 时间线开关来源 | **允许 `perf_timeline.h` 也认中立头开关** | `include/rhi/debug/perf_timeline.h:49-55` 只认 `MYLIB_PERF_PROFILE`，而全仓无该宏定义点 ⇒ timeline 是死代码；DX12 实现本身完整（`src/rhi_dx12/dx12_backend_register.cpp:70-76`）。改开关来源不新增 AI 依赖（中立头零依赖），不碰 CMake |
| **M** | `test_op_parity_operators` 的 `pose_head` 缺口 | **补 `pose_head` builder（13 键扩到 14 键）**，恢复 19/19 全绿 | 用户并行改动 `src/AI/neural_network/v3/compile/lower.cpp`（199 行未提交，工作区 `pose_head` 6 处、HEAD 0 处）已把 `pose_head` 推进内置注册表，对拍框架须跟上 |
| **N** | 本相任务形状 | **六任务全跑 + 最终质量轮** | 见 §6 T10–T15 与最终轮 |

## 5. 风险

- 改 conv_col_slice 会影响 v1/v2/v3 全部数值，若位级对拍未同源重录会留下『数值变了但没门在看着』的窗口
- profile 层若插桩过重会扭曲被测量对象（观测者效应），尤其逐算子 steady_clock 与原子计数在 640 高并发块路径上
- 退出期直接 I/O 仍需避免与静态析构顺序冲突；写文件句柄须在静态对象销毁前关闭，否则可能复现 0xC0000409
- DX12 timestamp query 需要命令列表在录制态支持 EndQuery；v3 GPU 路径当前每节点 submit_and_wait，时间戳可能只能在节点边界打点，粒度受限于现有提交模型
- bench 接 GpuExecSession 后，compare_per_node 缺省为 true 会把 CPU 全图再跑一遍（116 次比较），若不显式关掉会重蹈 4.47 s/帧 的口径污染
- 无干净窗 ⇒ 绝对秒数不可跨时间比较，任何『比昨天快了多少』的说法都需要 A/B 比值支撑
- rhi debug 层现状无编译单元、无调用者（整层 header-only 且未参与编译），新增抽象若依赖它的既有设施（resource_tracker/profiler）可能连带激活死代码
- 时间预算紧（23:30 闭环），T4 可能排不进今晚，需在移交时明确未完成项的上下文

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · rhi debug 时间戳总体抽象 + DX12 实现

**路线：** 路线 1
**改动意图：** 在 include/rhi/debug/ 增设性能时间戳总体抽象（可用性查询 / 开始标记 / 结束标记 / 批量取回结果 / 复位），按 rhi 既有 debug 哲学做成『独立抽象 + 后端挂载』而非 DX12 补丁：抽象头零后端依赖（照 fp16_env.h 的惰性钩子形态，避免把 windows.h/d3d12.h 拖进普通 TU），DX12 在 src/rhi_dx12/ 或 header-only 挂 QUERY_TYPE_TIMESTAMP（query heap + EndQuery + ResolveQueryData + GetTimestampFrequency），批量取回不在节点内阻塞。GL/VK 留实现位、当前报不可用。同时给 fence_wait 埋点补一个编译期关闭通道（现状无条件埋点、无零开销关闭）。
**涉及范围：** include/rhi/debug/（新增抽象头）、include/rhi/types.h（如需关闭通道）、src/rhi_dx12/ 或 include/rhi/directx12/、src/rhi/CMakeLists.txt（仅当新增 cpp）

**质量门：**

- [ ] 抽象头被 ≥1 个 TU 正常包含且不引入 d3d12.h/windows.h（用编译探针验证）
- [ ] DX12 下能取到频率并完成 begin/end/取回一轮，数值单调且非零；无 DX12 设备时接口报不可用而不崩
- [ ] GL/VK 句柄调用返回不可用、不抛、不误报可用
- [ ] 关闭态（编译期宏未定义）下新增接口整个消失，strings 检索 0 命中
- [ ] 既有 test_device_caps / test_rhi_fallback_matrix 不回归（同批次前后一致）

### T2 · v3 性能调试层（编译期开关 + 退出期直接 I/O）

**路线：** 路线 1
**改动意图：** 在 v3 执行器侧加性能调试层，形态按用户裁定：main.cpp 一类入口处声明调试层变量、rhi 与 v3 内部随即展开，否则 #if 整段剥离。采集四类证据：①逐算子 CPU 墙钟（含内联执行与池任务两条路径分别计时）；②节点内实际并发度（同时活跃池任务峰值，用于分辨『池没被用满』与『算子本身串行』）；③池投递数与任务时长分布（count / 均值 / p50 / p90）；④帧级与传输级分段（submit→drive→帧完成、上传/下载字节与次数、GPU 同步等待）。输出走固定 schema（JSON + CSV 双写，字段名与顺序冻结）并落显式文件；退出期绕开 message 模块，用直接 I/O。GPU 侧时间轴消费 T1 的抽象。
**涉及范围：** src/AI/neural_network/v3/run/executor.cpp、include/AI/neural_network/v3/run/executor.h、src/AI/neural_network/v3/run/gpu_executor.cpp、include/AI/neural_network/v3/run/gpu_executor.h、新增 v3/run 下的调试层头/源、src/AI/neural_network/CMakeLists.txt（v3_executor 源列表纯追加）、tests/ai/neural_network/v3/ 新用例

**质量门：**

- [ ] 同一输入跑 profile on：逐算子行数 == plan 节点数，且每行 node/op_key/backend 与 plan 一致
- [ ] 并发度字段能区分零并发（纯串行算子）与非零并发（块内核），实测至少有 1 个节点声称并发>1、至少 1 个为 1
- [ ] CSV 与 JSON 两份输出的同名字段数值一致（交叉校验）
- [ ] profile off 时该层零开销：输出串与字段名 strings 0 命中、无新增分支（反汇编或源码 #if 覆盖复核）
- [ ] on/off 同输入输出 memcmp==0（硬门，进 ctest）
- [ ] 退出期不调用 message：grep 退出路径无 print/MES；实际跑一次进程正常退出码 0

### T3 · bench 补 V3 GPU 臂

**路线：** 路线 1
**改动意图：** 让 bench 的 V3 两臂（V3-manual / V3-ONNX）能按 --device 走 GpuExecSession，从 bench 侧给出 V3 的 GPU 相对值（T10 挂账第 10 条）。做法：给 run_v3_round 增加执行体重载（Session 版保持原样），在 run_v3_tiers 内按 device 分支构造 GpuExecSession + upload_weights，臂名区分 GPU/CPU，[BENCH-ARM-STATE] 与 RoundMetrics::device 如实填写。只纯追加，既有断言与阈值一行不动。
**涉及范围：** tests/ai/neural_network/bench_inference_v1v2.cpp、tests/ai/neural_network/CMakeLists.txt（如需链接调整）

**质量门：**

- [ ] --device rhi 时 V3 两臂实际走 GpuExecSession（打印可用性/设备行，gpu 计数>0），不再出现 device="CPU" 的硬编码
- [ ] --device cpu 时 V3 两臂行为与改动前一致（同进程同配置读数在噪声内）
- [ ] 既有 V1/V2 断言、阈值、臂顺序、输出行格式零改动（git diff 删除行仅限 run_v3_round 签名与硬编码字段）
- [ ] 无 DX12 设备时按既有约定硬失败或 skip，不静默退化为 CPU 臂

### T4 · conv 算子内并行十六列对齐

**路线：** 路线 1
**改动意图：** 修 conv_col_slice 的块界口径：块首列 j0 = oh0*Wout 时（Wout=40/20/10/5）永远不是 16 的倍数，导致同一列在算子内并行与整段 gemm 里落到不同微核路径（FMA vs 标量），产生 1~3 ULP 非确定差异——这正是 2026-11-15 关闭算子内并行的原因。v3 块内核已用『tile（16 列）+ 尾部单列』的正确口径（executor.cpp 的 tail/ntiles/units 计算），照此改造共享算子侧切分：块界落在 16 列边界或尾部余数内部。改的是共享算子，v1/v2/v3/解释器同源同改，彼此仍可要求 memcmp==0；数值台账需同源重录并登记旧值→新值。
**涉及范围：** src/AI/neural_network/operators/conv2d_operator.cpp（conv_col_slice / conv_col_block / 块界计算与注释）

#### T4 实施依据（2026-11-21 父会话已只读核出，接续会话可直接执行，无需重新调研）

**病根（`src/AI/neural_network/operators/conv2d_operator.cpp:142-144`）：**
```cpp
void conv_col_slice(const ConvColBlockCtx& c, int n, int oh0, int oh1) {
    const int j0 = oh0 * c.Wout;                        // ← 块首列，Wout=40/20/10/5 时永远非 16 倍数
    const int ncols = (oh1 - oh0) * c.Wout;
```
块按「行单元（oh 段）」切；`j0 = oh0*Wout` 使块首列不对齐 16 列边界 ⇒ 同一列在算子内并行与整段 gemm 中落到不同微核路径（整 16 列走 FMA、尾列走标量）⇒ 1~3 ULP 非确定差异 ⇒ 2026-11-15 关闭 `inline_intraop`。

**正确口径已有现成参照（`src/AI/neural_network/v3/run/executor.cpp:856-872`，v3 块内核，已实测 `memcmp=0`）：**
```cpp
const int tail   = out_spatial % 16;
const int nvec   = out_spatial - tail;
const int ntiles = nvec / 16;
const int units  = ntiles + tail;                       // 单元 = 1 个 16 列 tile，或尾部 1 列
const int start  = (u0 <  ntiles) ? u0 * 16 : nvec + (u0 - ntiles);
const int end    = (u1 <= ntiles) ? u1 * 16 : nvec + (u1 - ntiles);
j0 = start; ncols = end - start;
```
**改法 = 把「行单元（oh 段）」换成「列单元（16 列 tile + 尾部单列）」，块界落在 16 的倍数或尾部区内部。** 不是新发明，是把 v3 侧已验证过的切法搬到共享算子侧。

**并行入口已就位，不用动**（`conv2d_operator.cpp:361-390`）：`sched.blocks >= 2` 时构造 `ConvColBlockCtx` 并 `core::run_intraop_decided(sched, /*block_hint=*/0, &conv_col_block, &ctx)`。只需改：
- `conv_col_block`（`:197-213`）里 `u0/u1 → oh0/oh1` 的映射改为 `u0/u1 → j0/ncols`；
- `conv_col_slice`（`:142`）的 `j0/ncols` 改为直接接收列区间；
- `ConvColBlockCtx`（`:126-139`）的 `units` 语义注释（现为「行单元总数 = N*Hout」）。

**重要约束**：`N > 1`（多批量）时单元布局需重新推导——v3 块内核只处理单样本（`n == 1`），共享算子侧要支持 N>1，建议按「样本内列单元」展开（`units = N * (ntiles + tail)`），逐样本独立切，块间仍无跨块归约。

**质量门：**

- [ ] 算子内并行开（inline_intraop=true）时与关闭态输出 memcmp==0，且多次运行稳定（不再非确定）
- [ ] 块界全部落在 16 的倍数或尾部余数区内部（打印或断言块界清单可证）
- [ ] 13 键对拍、回退档位级、plan_hash 台账、良态 ULP 台账同源重录，检查点登记旧值→新值
- [ ] E2E：office@640 单帧在 profile 下由该改动带来的收益可量化（方向门，只报数）
- [ ] v1/v2 既有测试不回归（同批次前后对比）

### T5 · profile 取证与阶段门评估

**路线：** 路线 1
**改动意图：** 用 T1/T2 的设施跑真实取证：office@640 单帧，CPU 臂与 DX12 臂各多次；输出逐算子耗时表、并发度分布、池投递分布、分段占比。以同进程交错 A/B 比值应对无干净窗，窗口质量由调试层自标注（编译进程在跑、CPU 占用、电源方案）。据此判定阶段 1 方向门带位，并列出下一批候选优化面（去同步/命令批、内存池化、隐式 GEMM、执行期融合）的预期收益与证据强度。
**涉及范围：** build/ 日志、docs/开发手册/ai/neural_network/v3/（executor.md / gpu_backend.md 追加）

**质量门：**

- [ ] 产出逐算子耗时表（≥37 节点）与分段占比，能指出前三名热点节点及其耗时占比
- [ ] 给出并发度分布直方图与『深 V』归因结论（池未用满 vs 算子串行）
- [ ] 给出 CPU 与 DX12 两侧的单帧 p50（同进程交错，标注窗口质量）
- [ ] 给出阶段 1 方向门带位判定与下一批候选优化面的排序依据

#### T5 取证前置条件（2026-11-21 父会话核对，接续会话必读）

1. **开开关的唯一途径**：编辑 `include/AI/neural_network/v3/run/profile_switch.h:18` 把 `#define MYLIB_V3_PROFILE 0` 改成 `1`。**没有 CMake option**（C7 禁区），也没有 `-D` 用法。用完必须改回 `0` 并重建。
2. **构建命令必须带 `--config Release`**：本仓库用 VS 多配置生成器（`CMAKE_GENERATOR=Visual Studio 18 2026`），不带会失败。定向 target：`mylib_ai_neural_network_v3_executor`、`bench_inference_v1v2`、`test_v3_profile_layer`。
3. **layer 实例已就位**：`tests/ai/neural_network/bench_inference_v1v2.cpp` 命名空间作用域已有 `MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile)`（关闭态展开为空）。新增其它入口（如 demo）需照此加两行。
4. **产物与判读**：退出期写出 `v3_profile.json` / `v3_profile.csv`（13 字段）/ `v3_profile_frames.csv`（6 字段）。控制台行 `[v3-profile][row]`（逐算子）、`[v3-profile][frame]`（帧级）、`[v3-profile][gate] diff=0 fnv1a64=…`（位级硬门）。
5. **⚠ `peak_concurrency` 口径限制（裁定 C）**：该字段按 (帧,节点) 计数，`peak=8` 只说明「本节点 8 块并发」，**不能回答「池有没有被用满」**——8 块并发可能只占 32 线程池的 8 个。T5 结论只能写成「该节点内块是否全部并发」，**不得宣称「池未被用满」**；要答前半句须另补池级并发字段。
6. **⚠ `timeline` 恒为空（裁定 D）**：GPU 时间轴降级为可选、默认关闭、不作为交付。`attach_rhi_timeline()` 全仓 0 调用者，JSON 的 `timeline` 恒 `[]`。即使同时定义 `MYLIB_PERF_PROFILE` 与 `MYLIB_V3_PROFILE`，也需手工接线才能产出数据。T5 的 GPU 侧证据只靠 `frame_ms` 与 `downloads` 计数。
7. **⚠ 已知观察者效应**：`begin_node_pool` 在 `drive_locked` 的锁内做 `make_unique` + 3 个 `std::string` 拷贝 + `unordered_map` 插入。640 高并发块路径下的真实开销**未量化**；T5 若要绝对秒数，需先做 on/off 耗时比。
8. **⚠ GPU 时间轴成本**（若将来启用）：实测池容量 128 套占 ~98 MB 显存、256 套占 ~197 MB；每 mark 的 submit+signal+wait ≈ 0.108 ms。
9. **无干净窗**：时序结论一律用同进程交错 A/B 比值，绝对秒数仅参考并标注窗口质量（C11）。

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

### 6.1 新增相：调试层开启态性能专项（T10–T15，2026-12-10 用户裁定）

> 依据 §4.2 裁定 E–N。目标：**在 v3 调试层开启态下（rhi 调试层随之开启）定位性能热点并优化，含 CPU 部分**。验收按裁定 G：先出热点清单与优化前后实测数字，阈值由用户看完再定；本相不预设性能门带。
>
> 起点事实（p1 只读测绘已实证，接续者可直接执行，无需重新调研）：
> - 调试层 = `MYLIB_V3_PROFILE`（`include/mylib/debug_profile.h:44-50`，缺省 `_DEBUG?1:0`）→ 派生 `MYLIB_DEBUG_PROFILE`（`:64`）→ `RHI_DEBUG_ENABLE`（`include/rhi/debug/rhi_debug_config.h:70-72`）。**该开关落在纯预处理中立头，不在 rhi、不在 runtime ⇒ 优化调试层自身开销不必撞 C4/C7**。
> - 现状可测粒度：CPU 侧到**算子级**（`v3_profile.csv` 13 字段，逐节点 `wall_ms`/`peak_concurrency`/`dispatched_tasks`/传输字节）；GPU 侧只到**帧级**（`frame_ms`+`downloads`），`timeline` 恒 `[]`（`docs/开发手册/ai/neural_network/v3/executor.md:265`）。
> - timeline 死因：`include/rhi/debug/perf_timeline.h:49-55` 的 `MYLIB_PERF_TIMELINE` 只认 `MYLIB_PERF_PROFILE`，而**全仓无该宏定义点**；DX12 实现完整（`src/rhi_dx12/dx12_backend_register.cpp:70-76`），缺开关与 v3 侧 sink 适配（`attach_rhi_timeline()` 全仓 0 调用者）。

#### T10 · 开态可测性（手动开关 + timeline 接通）

> **实施结果（2026-12-10，实现轮已完成，待质量轮）：** 三件事均已落地。
> - `include/mylib/debug_profile.h` 新增 `MYLIB_DEBUG_PROFILE_FORCE` 三态旋钮（未定义=沿用 `_DEBUG?1:0` / `1`=强制开 / `0`=强制关），外部 `MYLIB_V3_PROFILE` 仍优先级最高，`MYLIB_DEBUG_PROFILE` 仍严格派生，FORCE 有 0/1 `#error`。
> - `include/rhi/debug/perf_timeline.h` 的 `MYLIB_PERF_TIMELINE` 加第三来源（中立头 `MYLIB_DEBUG_PROFILE`），经 `../../mylib/debug_profile.h` 包含，**零 AI 依赖**。
> - `profile_layer.cpp` 去锁：热路径两条 mark 函数**零锁**（`atomic<const timeline_sink*>` acquire 读 + release 双缓冲发布），冷路径用 `g_tl_publish_mutex`，账本 `g_tl_marks` 用 `g_tl_marks_mutex` 且追加频率从每节点降到每帧（O(节点数)→O(帧数)）；`attach_rhi_timeline()` 改为 `timeline_begin_frame()` 首次帧起点惰性挂接。
> - **三态实测（Release）**：未定义 0/0、FORCE=1 时 1/1（产出 `rows=74/frames=2`）、FORCE=0 时 Debug 也 0/0、FORCE=2 触发 `#error C1189`。零开销未破（`__prof`/`prof_frame_ms`/`next_profile_frame_seq_`/`timeline_sink`/`perf_timeline` 全 0 命中，对照 `V3R1003` 8/4 命中；关闭态 obj 尺寸逐字节不变）；C2 `diff=0`、指纹 `fnv1a64=116892407060c9e3`；必保 4 值两态全部逐字不变。
> - **暴露的新堵点**：生产路径 timeline 仍空，根因是 `set_active_device` 只有 UI/CV 宿主调 ⇒ 转 **T16** 处理。

**路线：** 路线 1（共享 `debug_profile.h` 与 `profile_layer.*`，后续任务全部依赖本任务）
**改动意图：** 让「调试层开启态」在 `--config Release` 下可构建、可复现，且不靠临时手改后忘记回退。三件事：
1. **解开 `_DEBUG` 强绑**（裁定 F）：给 `include/mylib/debug_profile.h` 加一个**显式旋钮**（形如 `MYLIB_DEBUG_PROFILE_FORCE` 的三态：未定义=沿用 `_DEBUG` 缺省 / 1=强制开 / 0=强制关），保持 `#ifndef MYLIB_V3_PROFILE` 的外部覆盖优先级不变、保持 `MYLIB_DEBUG_PROFILE` 严格派生（不新增 ODR 风险）。
2. **timeline 开关来源**（裁定 L）：`include/rhi/debug/perf_timeline.h:49-55` 改为「`MYLIB_PERF_PROFILE` 为真 **或** 中立头的 `MYLIB_DEBUG_PROFILE` 为真」即定义 `MYLIB_PERF_TIMELINE`。不新增 AI 依赖、不碰 CMake。
3. **v3 侧 sink 适配**：在 `src/AI/neural_network/v3/run/profile_layer.cpp` 里实现真正的 `attach_rhi_timeline()`（当前落 `return false` 兜底，`:644`），把 DX12 的 `install_perf_timeline` 后端挂进 `timeline_sink`；`timeline_begin/end_mark` 的全局 `g_tl_mutex`（`:567`/`:573`）必须改为 per-layer 或去锁（这是本任务自分摊的开销，不得留到 T14）。
**涉及范围：** `include/mylib/debug_profile.h`、`include/rhi/debug/perf_timeline.h`、`src/AI/neural_network/v3/run/profile_layer.cpp`、`include/AI/neural_network/v3/run/profile_layer.h`（若需改 sink 形态）、`tests/ai/neural_network/v3/test_v3_profile_layer.cpp`

**质量门：**
- [ ] Release 构型下用旋钮强制开：`v3_profile.json`/`.csv` 正常产出，逐算子行数 == plan 节点数；强制关：obj/exe strings 对 profile schema 串 0 命中（C1 灵敏度对照照旧要有）
- [ ] 关闭态零开销未被破坏：`__prof`/`prof_frame_ms`/`next_profile_frame_seq_` 在 executor.obj/gpu_executor.obj 内 0 命中
- [ ] 旋钮三态（未定义/1/0）各有实测，且「未定义」时 Release=关、Debug=开的行为与改前逐字一致
- [ ] timeline 挂接成功时 JSON `timeline` 非空、mark 条数 >0、数值单调非零；无 DX12 设备时 `timeline_available()==false` 且不崩
- [ ] `MYLIB_PERF_TIMELINE` 变真后 rhi 侧无新增 AI 头引用（C6）
- [ ] on/off 同输入输出 memcmp==0（C2 红门，进 ctest）

#### T11 · CPU 侧单算子微基准热点（裁定 I：不做整网 A/B）

**路线：** 路线 1
**改动意图：** 放弃整网 A/B（前车之鉴：`old/t7_cpu_ab` 12 run 仍「无结论」，6 对中位 1.042、区间 [0.829,1.182]，窗口 CPU 占用 26%–77%），改为**秒级可重复的单算子微基准**：对 office 图里占比最高的算子（BN / conv / c2f / sppf / detect_head 等）各建 `bench_<name>` 或复用既有 bench 的 `--tiers` 分臂，在「调试层开 / 关」两态下各取 p50，给出逐算子开销比与占比排序。
**关键口径：** 微基准只回答「该算子本身多快 + 调试层给它加了多少」，**不得外推为整网收益**；整网 CPU 读数一律标「不属于本相结论」。
**涉及范围：** `tests/ai/neural_network/` 下新增/扩展 bench（`bench_*.cpp` 按 STANDARDS §4.2 命名）、`docs/开发手册/ai/neural_network/v3/executor.md`

**质量门：**
- [ ] 至少 5 个热点算子的基线 p50（调试层关态）与占 office 图 CPU 时间的比例，可复现（同一 exe 连跑 3 次散度 ≤5%）
- [ ] 同一算子在开态下的 p50，给出开态/关态比值
- [ ] 明确写出「本相不宣称整网 CPU 收益」，并给 `old/t7_cpu_ab` 无结论的原因引用
- [ ] 微基准不改变任何生产算子行为：既有算子测试全绿

#### T12 · GPU 侧时间线热点（依赖 T10）

**路线：** 路线 1
**改动意图：** 用 T10 接通的 timeline 拿「GPU 在算还是在等」：逐节点 mark 覆盖 `submit→wait` 分段，量化 GPU 逐节点同步/下载的固定开销（`docs/开发手册/ai/neural_network/v3/gpu_backend.md:423` 第 8 行「未用时间轴证实」，证据强度中）。取证时按裁定 K 显式关掉 `compare_per_node`（缺省保持 true），并在报告里注明该读数是在 `compare_per_node=false` 下的。
**涉及范围：** `src/AI/neural_network/v3/run/gpu_executor.cpp`（mark 粒度若不足才动）、`docs/开发手册/ai/neural_network/v3/gpu_backend.md`、`docs/开发手册/ai/neural_network/v3/executor.md`

**质量门：**
- [ ] 给出「每节点 GPU 执行时长 vs 同步等待时长」分段表，能指出前三名同步开销节点
- [ ] `compare_per_node=true/false` 两态各一份读数，明确差值来自对拍开销而非 GPU 计算
- [ ] 不得把 148.544 / 188.420 / 195.688 相减或重算 0.085×（既有禁令）
- [ ] 下载字节口径与 `old/t6_fusion_arm` 的 48,384,000 恒定值对齐或给出差异原因

#### T13 · 调试层自开销削减（裁决于 p1 面 3 实证清单）

**路线：** 路线 1
**改动意图：** 按测绘出的具体开销点逐个削减，目标是让开态读数尽量接近真实计算（减小观察者效应）：
- `src/AI/neural_network/v3/run/profile_layer.cpp:676-682` 每节点一次 `make_unique` + 3 个 `std::string` 拷贝 + `durs.assign` → 改池化/`string_view`/线程本地缓冲
- `:659-666` `registry_add` 每节点持 `impl->mu` 做 `unordered_map` 插入 → 改无锁或分片
- `:834`/`:855` 每执行单元 2 次 `steady_clock::now()` + `:836-861` 2–3 次 relaxed 原子 RMW（含 CAS 循环 `:79-95`）→ 降为单次取时 + 线程本地累加后合并
- `:751` 每节点一次 `std::sort` → 改 partial sort / 直方图近似分位
- `:473-475`/`:664` `samples.push_back` 无上限、退出期故意不释放 → 加上限或分段落盘（防长跑内存线性增长改变口径）
- `:520` `flush_impl` 全程持 `impl_->mu` 做 `stable_sort` + 三文件写出 → 改为快照后离锁写
**硬约束：** 输出 schema（13 字段顺序与语义）、CSV/JSON 同值、退出期只走 C 标准 I/O 且不调 message（C3）**全部不变**——内部优化、外部无感（裁定 H）。
**涉及范围：** `src/AI/neural_network/v3/run/profile_layer.cpp`、`include/AI/neural_network/v3/run/profile_layer.h`、`src/AI/neural_network/v3/run/executor.cpp`（若需改调用点粒度）

**质量门：**
- [ ] 优化前后 CSV/JSON 的 schema、字段顺序、同值关系逐字不变（对同一输入比对两份产物）
- [ ] 开销削减量化：给出「每节点 begin/end + 每执行单元 task_scope」的微基准前后 ns 数
- [ ] 长跑内存不再线性增长（给出 N 帧后的 `samples` 规模或 RSS 曲线）
- [ ] 退出期不调 message（grep 退出路径无 print/MES）+ 进程正常退出码 0 + 无 0xC0000409
- [ ] 位级门不变：on/off 同输入 memcmp==0

#### T14 · rhi 共享路径上 10 处无条件日志门控（裁定 J）

**路线：** 路线 1
**改动意图：** 把这 10 处改为受 `RHI_TRACE` / `RHI_DEBUG_ENABLE` 门控——**关闭态零执行，开启态输出内容与行数不变**：
- `include/rhi/directx12/dx12_shader.h:292-311` 的 4 个 `has_*_shader()` 内部 `print(MES::_log,...)`（`_log` 恒落盘，`src/message/print.cpp:805`）
- `include/rhi/compute_shader.h:452`/`:460`/`:469`/`:542`/`:1262`/`:1265` 6 处不在 `enable_debug_log` 门控内的无条件 print
**为什么必须做：** 不改则「调试层关闭态零开销」（C1）事实上不成立，且它们会污染 T11/T12 的读数。
**红线：** 不得改变对外行为；调用点签名与返回语义一行不动；不引入 AI 依赖到 rhi（C6）。
**涉及范围：** `include/rhi/directx12/dx12_shader.h`、`include/rhi/compute_shader.h`、必要时 `include/rhi/debug/rhi_debug_config.h`

**质量门：**
- [ ] 关闭态（`RHI_DEBUG_ENABLE=0`）下这 10 处零执行：obj strings 对相关格式串 0 命中
- [ ] 开启态下输出行与内容与改前逐字一致（同场景 console 捕获比对）
- [ ] 建管线路径的 `_log` 落盘行数由改前的 N 降为 0（关闭态），给前后日志行数
- [ ] 既有 rhi 测试不回归（`test_rhi_debug_layer` / `test_device_caps` / `test_rhi_fallback_matrix`）
- [ ] `print()` 之外的既有 `RHI_TRACE` 语义未变（抽查 3 处）

#### T15 · `test_op_parity_operators` 补 `pose_head` builder（裁定 M）

**路线：** 路线 1（但与 T13/T14 读集不相交，可与 T14 并发）
**改动意图：** `tests/ai/neural_network/v3/test_op_parity_operators.cpp` 的 13 键对拍框架补 `pose_head` 的 builder，让 `registry_operator_coverage` 从 13/14 恢复到 14/14，该 target 回到 exit 0，全回归恢复 19/19 全绿。依据：用户并行 `lower.cpp`（199 行未提交）已 `make_desc("pose_head", ...)`（工作区 :370，HEAD 0 处），对拍框架须跟上。
**红线：** 不修改 `lower.cpp`/`registry.cpp`/`registry.h`（用户并行区）；只动测试文件；builder 的判据与既有 13 键同构。
**涉及范围：** `tests/ai/neural_network/v3/test_op_parity_operators.cpp`

**质量门：**
- [ ] `test_op_parity_operators` exit 0，`registry_operator_keys=14`、`missing_builders=0`
- [ ] 新增 `pose_head` 档与其他 13 键走同一对拍逻辑、同一容差、同一报告格式
- [ ] 不因新增键放宽任何既有档的判据（git diff 对既有断言行删除数 == 0）
- [ ] 全回归 19/19 全绿

#### T16 · 设备发布时机（T12 的前置，2026-12-10 用户裁定新增）

**路线：** 路线 1（T12 依赖本任务）
**问题（T10 质量轮前的实现轮实测报告，父会话已确认）：** DX12 的 perf_timeline 后端是**惰性 resolver**，走 `rhi::get_active_device()`；而全仓只有 UI/CV 宿主路径调 `set_active_device`（`src/rhi_dx12/dx12_backend_register.cpp:29` 注释明写「由宿主/引擎在上下文就绪后设置」）。v3 纯 compute 路径与 bench 都不设它 ⇒ 即使 T10 已接通开关与 sink，**生产调用链上 `attach_rhi_timeline()` 仍返回 false，timeline 恒空**。T10 的实现只在测试桩路径（手动 `set_active_device`）下验证过后端完好：`backend=dx12 / available=1`、3 帧 × 4 mark = 12 条、量级 0.009–0.8 ms。
**改动意图：** 让 `compute_context` 在初始化成功出口发布设备（调 `set_active_device` 或等价发布），使 v3 纯 compute 路径与 bench 能拿到设备。**改动方向仍为 AI → rhi（合规，不违反 C6）。**
**为什么不能留在 T10 顺手改：** 它触碰 rhi 既有契约（谁在什么时机发布 active device），是跨模块语义决定，不是调试层内部实现细节。
**涉及范围：** `src/AI/neural_network/**/compute_context.cpp`（初始化成功出口）、必要时 `include/AI/neural_network/**/compute_context.h`、`src/AI/neural_network/v3/run/profile_layer.cpp`（惰性挂接时机若需配合）
**红线：** 不改 rhi 的 resolver 契约本身（不改 `dx12_backend_register.cpp` 的既有语义）；不新增 AI 依赖到 rhi；`set_active_device` 的调用不得改变既有 UI/CV 宿主路径行为；不得引入设备生命周期竞态（设备析构后指针悬垂）。

**质量门：**
- [ ] bench（`FORCE=1`）实跑后 JSON `timeline` **非空**、mark 条数 >0、数值单调非零
- [ ] demo / acceptance 路径同样能产出 timeline（若其宿主未自行发布）
- [ ] 无设备时仍 `available=0`、`backend=none`、不崩不抛、不伪造
- [ ] 设备生命周期安全：shutdown 后不再持有悬垂指针（给用例或 RAII 证据）
- [ ] 既有 UI/CV 宿主路径行为不变（`set_active_device` 重复发布幂等）
- [ ] 必保 4 值逐字不变

#### 最终质量轮（覆盖 T10–T16）

**路线：** 路线 1 的最终关口
**改动意图：** 全量重建 + 全回归 + 热点清单与优化前后数字汇总，按裁定 G 交用户定阈值。
**质量门：**
- [ ] 19 target 全红转绿（含 T15 修复后的 `test_op_parity_operators`）
- [ ] bench 两档 `5952f002b21f1ab6`/`1d023c569bc19417` 与 `bb0067336ec62d80`/`00d2fec441a14819` 逐字不变
- [ ] 必保 4 值不变：`dc1972e3b1876bbb` / `9e329b572655bcbb` / `bb0067336ec62d80` / `5952f002b21f1ab6`
- [ ] 热点清单（CPU 微基准 + GPU 时间线）与每项优化前后实测数字成表，标注窗口质量
- [ ] 禁区复核：C4（runtime 零改动，用户 periodic_timer 除外）/ C6（rhi 无 AI 依赖）/ C7（顶层 CMake + cmake/ 零改动）/ C9（`infer_rev.h` 不动）/ C10（bench 删除行 0）
- [ ] 手册同步：`executor.md` / `gpu_backend.md` / 新页（若新建 bench 页）

### 6.2 并发与构建排队口径（2026-12-10 用户裁定）

用户裁定：「修复轮与 T11/T15 并发，构建串行排队」。

| 规则 | 内容 |
|---|---|
| **允许并发** | 满足 `routes.md` 判据 1–3（读写集不相交、互不构成前提、检查点任务号/名不冲突）的任务可同轮并发派发 |
| **构建必须串行** | 任一派发方在动手构建前**必须** `Get-Process msbuild,cl,link,cmake` 确认无活跃构建；检测到则**等其结束后**再启动，不得并发启动第二个构建 |
| **产物争用已声明** | 本相全部任务共用 `build/` 与 `build/tests/Release/neural_network/`，属显式声明的争用关系（`routes.md` 判据 4） |
| **当前可并发的组合** | T10 修复轮（改 `profile_layer.*`/`debug_profile.h`）× T11（新增 `bench_*` 与文档）× T15（只改 `test_op_parity_operators.cpp`）——读写集互不相交 |
| **不可并发** | T12 与 T16（T12 依赖 T16 的设备发布）；T14 与 T10 修复轮（都改 rhi debug 相关头） |

#### T17 · 给 pose 图建台账（2026-12-10 用户裁定新增）

**路线：** 路线 1
**问题（D11）：** `pose_head` 的 `plan_hash=6ef1dc12892def80` / `bitmap=1dc98176f56633de` **不在任何既有台账覆盖范围**。必须保持不变的那 4 个值只绑 det-only office 图（`test_pose_e2e.cpp` 的 `make_full_registry` 红线：不得加融合规则）。用户并行推进的 pose 链路一旦计划漂移，现有断言**捕获不到**。
**改动意图：** 给 pose 图（office 37 + `pose_head` = 38 节点，无融合规则）加一组常驻台账锚点：`plan_hash` / `bitmap` / `rule_set_version` / `nodes==38` / 帧校验和，写进 `tests/ai/neural_network/v3/test_pose_e2e.cpp` 的 e2e/native 用例侧（**不是** ledger 侧，ledger 已绑两类注册表）。
**红线：** `make_full_registry`（`test_pose_e2e.cpp:135-142`）**仍不得加融合规则**（否则 38→24 打破 `:463/:1069` 的 `nodes==38`）；新增台账必须是「当前无融合注册表」口径。
**涉及范围：** `tests/ai/neural_network/v3/test_pose_e2e.cpp`、`docs/开发手册/ai/neural_network/v3/acceptance.md`
**质量门：**
- [ ] pose 图台账 5 个值实跑采集并常驻断言（不是纯打印）
- [ ] `make_full_registry` 零融合规则（`git diff` 该段为空）
- [ ] `nodes==38` 与 `nodes_bound==38` 仍成立
- [ ] 必保 4 值逐字不变

### 6.3 收尾 git 策略（2026-12-10 用户裁定）

用户裁定：「收尾时只暂存谱系路径（不含用户并行改动）」。

| 规则 | 内容 |
|---|---|
| **暂存范围** | 仅本谱系产出的路径，逐个 `git add`；**绝不** `git add -A` / `git add .` |
| **必须纳入跟踪**（当前未入库，D12） | `include/AI/neural_network/v3/run/profile_layer.h`、`src/AI/neural_network/v3/run/profile_layer.cpp`、`tests/ai/neural_network/v3/test_net_fusion_common.h`、`tests/ai/neural_network/v3/test_gpu_net_fusion_parity.cpp`、`tests/ai/neural_network/v3/test_pose_e2e.cpp`（T17 完成后一并） |
| **绝不暂存** | 用户并行区：`src/AI/neural_network/v3/compile/lower.cpp`（199 行未提交）、`src/runtime`（periodic_timer）、`rhi`/`vulkan`、`examples` 数据集标注、顶层 `CMakeLists.txt` + `cmake/`（Vulkan 接线） |
| **理由** | 这些文件长期无基线，导致 T9「逐字搬移」、T10「公开 API 一行未动」这类红线**无法用 diff 复核**（两轮质量轮双双重提） |

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

### 7.1 第 7 棒（s-6e661c47ed）追认与归属裁定

| # | 事项 | 裁定 | 依据 |
|---|---|---|---|
| D1 | C10「bench 删除行数必须为 0」字面不成立 | **按归属解读接受**：`bench_inference_v1v2.cpp` numstat 539/7，7 条删除**全属 T3 的 `device_tag` 重构**（源 mtime 12-02 早于 T9，含 fusion 字样 0 条）⇒ 纯追加约束在实质上满足 | T9 质量轮独立取证 |
| D2 | `aaf06e9a7a6677b5` 与 `5952f002b21f1ab6` 的「矛盾」（R1 遗留风险 1） | **判为不矛盾，文档面已消解**：`aaf06e9a7a6677b5` 在手册全文 **0 命中**；bench 仅在 `MYLIB_V3_FUSION=1` 才注册融合规则（`bench_inference_v1v2.cpp:1317-1321` + `:1339` 显式赋值）⇒ 两档属不同注册表 | T8 质量轮实测 |
| D3 | `test_op_parity_operators` 的 `pose_head` 缺口 | **属用户并行改动，非本谱系回归**：`git show HEAD:lower.cpp` 的 `pose_head`=0 行 vs 工作区=19 行；该 target 对 `ensure_builtin_fusion_rules` 调用数=0；`lower.cpp`/该测试 mtime 均早于 T9 | T9 质量轮 + 父会话独立验证 |
| D4 | T8 遗留的 `compile.md:197` 三页矛盾 + `compute_context.md` 旧错述 | **已闭环**：实现→质量（未通过，2 处必改）→修复→修复审查（闭环，零新问题） | 修复审查轮回读 `compute_context.h:74-155` 逐条比对 |
| D5 | `src/AI/neural_network/v3/compile/compile.cpp:800-801` 注释仍写「缺省 false」 | **T9 漏改的源码侧陈旧注释**，与 `compile.h:69` 的 `enable_fusion = true` 不一致。**挂账**，随 T15 一并处理（避免与 T10 争抢构建） | T8 修复审查轮发现 |
| D6 | `executor.md:265` / `gpu_backend.md:401` 的「`set_timeline_sink()` 0 调用者」不准确 | **挂账到 T10 之后的文档轮**：实际 `profile_layer.cpp:639` 有 1 处内部调用 `set_timeline_sink(&g_rhi_adapter)`，真正 0 外部调用者的只有 `attach_rhi_timeline` | T8 质量轮 + 修复审查轮 |
| D7 | `intraop_scheduler.md:108` 与 `:103-104` 重复；`cbs_shader.md:51/:95` 的「13 个 uint」与 HLSL cbuffer 16 槽不符 | **后者属源码头注释本身的既有不精确**（`cbs_shader.h:93-110` 实为 16 槽 = 13 有效 + 占位/对齐），文档忠实转写。**挂账**，不在本轮白名单 | T8 质量轮 |
| D8 | `include/AI/neural_network/v3/compile/compile.h:60` 注释里出现 `**` 加粗标记 | **违反 `STANDARDS.md` §3.2**（.h/.cpp 注释禁止 `**`），由 T9 引入。**挂账**，随 D5 同批修 | 父会话回读确认（`:60` 原文「// T9 前置 D：规则化融合开关，**缺省 true**（T9 翻转，原缺省 false）。」） |
| D9 | `tests/ai/neural_network/v3/test_op_parity_operators.cpp` 有 11 行新增注释含 `**`/反引号（约 L820-831、L856、L905-906） | **非 T15 引入**，属并行 T9/T6 的 `inline_intraop` 线。按 §3.2 提交前应清理。**挂账** | T15 质量轮逐行归属判定 |
| D10 | `pose_head_shape_fn` 与 `forward_multi` 的 anchors 口径分歧 | **定时炸弹，登记待裁**：`shape_fn` 用 `ceil(H/stride)` 推 anchors（8/4/2 输入 ⇒ `1+1+1=3`），`forward_multi` 视输入为已降采样特征图用 `h*w`（⇒ 84）。当前 v3 IR 不携带 `Value::shape`（`validate.cpp:422-425` 传空 shape）故不触发；**一旦前端开始声明形状即撞 `shape_mismatch`** | T15 质量轮读 `lower.cpp:177-294` + `pose_head_operator.cpp:216-269/326-349` 比对得出 |
| D11 | `pose_head` 的 `plan_hash=6ef1dc12892def80` / `bitmap=1dc98176f56633de` **不在任何既有台账覆盖范围** | 必保 4 值只绑 det-only office 图；pose 图无台账锚点 ⇒ 计划漂移无法被现有断言捕获。**登记待裁**（是否给 pose 图建台账） | T15 实现轮与质量轮双重提出 |
| D12 | `profile_layer.h/.cpp`、`test_net_fusion_common.h`、`test_gpu_net_fusion_parity.cpp`、`test_pose_e2e.cpp` **均未纳入 git 跟踪** | 「公开 API 一行未动」「逐字搬移」这类红线**无基线 diff 可复核**，只能靠阅读与行为佐证。**待用户裁定提交策略** | T9 与 T10 质量轮双轮提出 |

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-1b1f63cca7] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-1b1f63cca7（本次 9 个文件，载体共 9 个）
- [s-3f5c030cf8] 第 2 棒：T2 ON 门 + T4 全轮 → 同一载体（本次固化 7 个，载体共 16 个；`s-3f5c030cf8__` 前缀）
  - T2-on-gate-实现轮 / T2-on-gate-qa-质量轮 → T2 ON 侧硬门补验 + 质量轮（PASS）
  - T4-baseline-实现轮 → T4 改前四类数值台账旧值（纯取证，零代码改动）
  - T4-conv-col-align-实现轮 / -qa-质量轮 / -fix-修复轮 / -fix-review-修复审查轮 → T4 全轮闭环

### 8.1 第 2 棒（s-3f5c030cf8）闭环状态与移交点

**已闭环**：T1、T2（含本轮补上的 ON 侧硬门）、T3、T4（实现→质量→修复→修复审查）。

**T4 最终口径（已定，勿再争）**：
- 位级门：`inline_intraop` 开/关两态 **memcmp==0** 且三次连跑逐字相同；`对拍 54 次 / parallel_calls=32 / peak_blocks=16 / 最大绝对差=0.000 / 非逐位一致档数=0`。
- plan_hash **必须逐字不变**（用户裁定）：`dc1972e3b1876bbb`（plan_repro）/ `bb0067336ec62d80`+`00d2fec441a14819`+nodes=37（office budget=4）/ `5952f002b21f1ab6`+`1d023c569bc19417`（office 缺省 budget=2）。
- 改动面 = 恰 4 文件：`src/AI/neural_network/operators/conv2d_operator.cpp`（主体）、`include/AI/neural_network/core/intraop_scheduler.h`（仅 1 行注释）、`tests/ai/neural_network/test_intra_op_parallel.cpp`（纯追加 16/0：新增 441/25/81 三个 tail≠0 形状）、`docs/开发手册/ai/neural_network/operators/conv2d_operator.md`（1 行表述）。
- 连带改动已按质量轮裁定「必要但可更小」**收敛完毕**：删 `ntiles/nvec/units_per_sample` 三字段，块体由 `c.out_spatial` 现算；收敛前后位级等价（`D0F75D01…` 三者相同）。
- **口径更正**：`total_units` 由行单元改列单元后**并非单向放松**——144 组合中 83 更松 / 49 更紧，方向依形状而变（实现轮曾误述为「更松」）。

**移交下一棒的三件事**：
1. **T5 profile 取证与阶段门评估**（方案 §6 T5 + 9 条取证前置条件，是本阶段最终质量轮）。
2. **开发手册同步**：`docs/开发手册/ai/neural_network/v3/{executor.md,gpu_backend.md,parity.md}`。
3. **两项待用户裁定**（不得由子代理擅自处理）：`inline_intraop` 缺省是否翻成 `true`（会改 v1/v2/v3 全部默认执行路径）；`include/AI/neural_network/v3/run/executor.h:90-95` 的「1~3 ULP」描述是否更新。

**移交时的已知遗留风险**：
- `T2` 帧号跨臂撞车：`executor.cpp` 的 `next_seq_` 仍是实例级从 1 起，同进程内 CPU 臂与 GPU 臂都开 profile 会撞车（当前 bench 只启用其中一臂）。
- 尾部单列块派发开销未量化：441 在 blocks=16 时尾段仅 2~3 列、81 末块仅 1 列（位级已证，性能未测）。
- 新形状并行性靠 `parallel_calls` 累计值证明，无常驻逐档断言（建议收紧为 `parallel_calls==32`）。
- 探针日志 `old/t4_fix_logs/t4probe_raw.txt`(217 行)、`old/t4_colblk_dbg.log`(248 行) 仍在磁盘，属收尾待清理项（源码侧零残留已证）。
- 方向门 0.961（office `--tiers intraop`，intraop 1 vs 32）在 ±1% 噪声下与 1.0 不可区分，不得作为性能结论引用；且检查点原报的窗口质量数字（CPU 11.8%/3%/26%）无日志出处，**不可复核**。
- 构建目录曾因并发构建被删缺 `mylib_ai_neural_network.lib`（LNK1104/LNK1181）⇒ 后续任何一轮都必须串行构建：先查 msbuild/cl/link/cmake 进程。
- [s-3f5c030cf8] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-1b1f63cca7（本次 7 个文件，载体共 16 个）
- [s-988d25d5b8] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-1b1f63cca7（本次 44 个文件，载体共 53 个）
- [s-d462e6afa9] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-1b1f63cca7（本次 1 个文件，载体共 54 个）
- [s-ec9b8e60d1] 第 5 棒：T7-fusion-evidence 全轮（实现/质量 12 PASS/修复/修复审查 PASS）→ 同一载体（4 个文件）。
  - 结论：阻塞 1（GPU 整网对拍 max_abs=4.76837e-05 + argmax 8400 位置一致）与阻塞 2（fold_cache 世代钩子 + 用例 (d) 重折 memcmp=0）已补齐；阻塞 3（CPU 收益）挂账「无结论」（6 对，中位 1.042，区间 [0.829,1.182]，口径降级=相邻进程对非同进程双臂）。enable_fusion 保持 false，融合缺省未开。
  - GPU 整网对拍新值（budget=4 口径）：plan_hash=87772fbffb433b0b / bitmap=35fc1a0fc5b372a8 / rule_set=aaf06e9a7a6677b5 / nodes=23 / fusions=7。
  - compute_context 新增 generation_（shutdown 末尾与 initialize 成功出口各 +1），fold_cache 键世代最先混入——属新增 API 面，接续者注意。
- [s-ec9b8e60d1] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-1b1f63cca7（本次 4 个文件，载体共 58 个）
- [s-f77ebcc957] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-1b1f63cca7（本次 4 个文件，载体共 62 个）
- [s-6e661c47ed] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-1b1f63cca7（本次 10 个文件，载体共 72 个）
