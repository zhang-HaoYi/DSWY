# CPU 混合精度 + 流水重叠 · 接续提示词 R2（2026-10-21 第二会话收束）

> 用法：把本文全文粘贴给下一个会话/子代理。下一会话看不到上一会话对话，本文 + 方案书 + rebaseline + 12 份检查点即全部上下文。
> 取代关系：取代第一份接续 `2026-10-21-cpu-mixed-precision-handoff.md`（其 §2-§5 已全部执行完毕，本文承接）；基础文档仍为方案书 `2026-10-20-cpu-mixed-precision-pipeline-overlap.md` 与 P0 基线 `2026-10-20-cpu-hotpath-rebaseline.md`（两份均已被本会话更正过，见 §2.3）。

## 1. 身份与总目标

你是 My_lib 仓库（`E:\文档\work_space\C++\My_lib`，C++20 训练推理库）的实现者。任务 = CPU 混合精度扩展 + CPU 反向/流水优化（长任务路线 1：每刀「实现轮 → 质量轮 →（未通过时）修复轮 → 修复审查轮」，全刀完成后**最终质量轮**全量验收）。

- **已交付（本会话，未提交，均四轮闭环）**：
  - **P2-D** CPU 反向 half 缓存（切片 S3 前半）——质量轮 FAIL→修复→修复审查 PASS。
  - **P2-E** GEMM half 操作数入口（切片 S3 后半）——质量轮 PASS-with-notes（F-1 假阳性）→修复→修复审查 PASS；**含 AVX512-FP16 假阳性全链更正（重大事实，见 §2.3）**。
  - **P3-A** 批预取双缓冲（切片 S4 前半）——质量轮 PASS-with-notes→N-1/N-3 微修→修复审查 PASS。
- **待做（顺序执行）**：**P3-B 批内 TAA 前半流水**（切片 S4 后半——**实现轮被用户叫停零产出，等于从头做**，§3.1 有完整派工书）→ **最终质量轮**（§3.2）→ **收尾**（§3.3，等用户明确指令）。
- **已除名（沿袭不翻案）**：P1-C、P2-B/P2-C/P3-C。

**首件动作（写任何代码之前）**：

1. `git status` 快照 + `git log -1` 记 HEAD；`git stash list`——工作树混有多刀未提交改动 + 并发 ECS 代理改动（见 §5），**不得整树 add、不得回滚他人 hunk、不碰 `stash@{0}`**。
2. 读四份文档：方案书（§0 硬约束 / §6.2 P3-B / §7 配置面 / §9 验收）、rebaseline、第一份 handoff（背景）、本文全部。
3. 按 §4 索引读检查点（本任务 12 份）。
4. 构建：**沿用 `cmake-build-p2d/`（勿新建，用户已裁定）**；`build/` 目录 ACL 拒沙箱写入；构建冲突等待 cmake 完成（不轮询不放弃）。

## 2. 已完成状态摘要

### 2.1 三刀交付（全部未 git add/commit）

| 刀 | 生产改动 | 测试 | 质量门 |
|---|---|---|---|
| **P2-D** | `conv2d_operator.cpp/.h`：ON 轨（门控 `cache_half_`=`fp16_storage()`）`cached_col_` 打包 half 字后**真释放** fp32（`cached_col_ = {};`，`clear()` 只置 size 不还容量是质量轮抓的主犯）；backward 从 words unpack；**`cached_input_` 不 half 化**（fp32 是 im2col/GPU 重传源）；**dy round-trip 已删**（grad_output 瞬态，恒 fp32）。`fp16.h`：F16C `_MM_F_ROUND_TO_NEAREST_INT` 兜底宏（VS2026 /arch:AVX2 下 C2065，=0x00 RNE） | `test_conv2d_half_cache` 4/4（F16C≡标量位级、dW 包络 **2⁻¹¹·Σ\|grad\|+1e-4 紧容差禁放宽**、OFF 确定性、奇 col=81；fixture 含 `CPUDispatch::init()`——P2-E 修复轮补，ON 轨才有 native 执行证据） | FAIL(F-1 clear 不释放+文档失实；F-2 batch4 归因) → 修复 → 闭环 PASS |
| **P2-E** | `gemm.h/.cpp`：`gemm_f16`/`gemm_mt_f16`（C=α·A·B_h+β·C，A/C 恒 fp32、B_h=half 行主序、ldb 以 half 计）、分派 `native_available`=env `MYLIB_GEMM_F16`≠0 ∧ 钩子未强制 ∧ `has_avx512()`、回退=解包+既有路由、测试钩子 `gemm_f16_set_force_fallback`；`conv2d_operator.cpp` backward **dW 接线**（`f16_route=unpack_cache&&native_available`；**dX 不接**，无收益） | `test_gemm_f16` 5/5（γ_K=K·u/(1-K·u)、u=2⁻²⁴ 双精度金标紧包络、native vs 回退 vs unpack **三方位级一致 max_diff=0**、边界 1×1×1/全奇/奇 ldb、嵌套降级不死锁） | PASS-with-notes → F-1 七处更正+fixture+标签 → 闭环 PASS |
| **P3-A** | `dag_trainer.cpp` **4 hunk 全带 `// P3-A` 标记**（stack_batch_core 匿名单源、BatchPrefetcher PIMPL 双缓冲、is_detect 分支 wait_take/同步兜底/submit(bi+1)、env 解析）；`dag_trainer.h`：BatchPrefetcher + `batch_prefetch_allowed()`；env `MYLIB_BATCH_PREFETCH` **精确匹配 `{"0","off","OFF"}`** 才关（N-1 修复后）；新观测键 `batch_prefetch` 嵌套于 `batch_cpu_misc`（C7 纯增量） | `test_batch_prefetch` 6/6（位级 memcmp、e2e 同 seed 开/关两跑 losses/lr/final_loss 逐位一致 `24.881001`、边界、坏批回退、env 门控含 `"on"`→true） | PASS-with-notes → N-1/N-3 微修 → 闭环 PASS（K-1..K-4 化妆注记登记） |

**回归全量（每轮复跑口径，10 套件）**：test_batch_prefetch 6/6 · test_dag_trainer 11/11 · test_yolov8_batch_train 1/1 · test_operators 51/51 · test_conv2d_half_cache 4/4 · test_gemm_f16 5/5 · test_gemm 22/22 · test_gemm_mt 6/6 · test_fp16_convert 8/8 · cpu_fp16_probe 1/1。

**性能锚点（如实，不宣称分段下降）**：P2-D 收益=内存面（前向→backward 驻留省 2E_col；backward 瞬态峰值仍高 2E_col，四文档已如实入册）；P2-E 收益=消掉 P2-D 瞬态 col_fp32+fp32 colT（4E_col+4E_col→2E_col half colT）且 native 与 unpack+fp32 **位级一致零风险**；两刀生产 GPU 全命中时 CPU 反向可能零执行，收益在回退/混合场景。P3-A 性能臂未跑（无 GPU）。P0 锚：A 轨 Σ=4152ms、step 中位 3.7s、`cpu_taa_loss`≤2.7%Σ、`opt_step`≤0.2%Σ。

### 2.2 各轮检查点（12 份，`%TEMP%\dsh-checkpoints\`，质量轮靠它索引）

| 刀 | 实现轮 | 质量轮 | 修复轮 | 修复审查轮 |
|---|---|---|---|---|
| P2-D | T1-p2d-half-cache-实现轮（**末尾含 append-only 更正附注**） | T1-…-质量轮 | T1-…-修复轮 | T1-…-修复审查轮 |
| P2-E | T2-p2e-avx512fp16-gemm-实现轮（同含更正附注） | T2-…-质量轮 | T2-…-修复轮 | T2-…-修复审查轮 |
| P3-A | T3-p3a-batch-prefetch-实现轮 | T3-…-质量轮 | T3-p3a-batch-prefetch-修复轮 | T3-…-修复审查轮 |

⚠️ **同目录 `*-ecs-*` 与 `BASELINE/HANDOFF-ecs-r5.md` 属并发另一条 engine ECS 任务线，与本任务无关，勿混用勿索引。**

### 2.3 重大事实更正：本机**无** AVX512-FP16（第一份 handoff 的「生效=1」是假，不得再引用）

- **根因**：P0 探针 `cpu_fp16_probe.cpp` 读错位——AVX512_FP16 在 leaf7 **EDX**.23，探针曾读 `bit(r7.ebx,23)`（那是 OSPKE）。已修复（现读 EDX.23）并重跑：**`avx512_fp16=0`，1/1 PASS**。
- **双阻断实证**：①CPUID.7.0 EDX=0x00000110 ⇒ EDX.23=0；②VFMADD231PH 执行 0xC000001D #UD；③MSVC 14.44/14.51 双 toolset zmmintrin.h **无 `_mm512_madd_ph` 声明**（C3861；仅有的 `_mm512_fmadd_ph` 累加器 fp16 违反 C3/C4）。
- **工程结论零影响且更强**：P2-E native 判据只用 AVX512F 级 `has_avx512()`（未查 FP16）；实现恰为方案 §5.5「不支持 ⇒ F16C/vcvtph2ps 流式转换 + fp32 FMA」**唯一合法分支**。
- **更正链已闭环（7 处 + 1 尾点，全部完成并经修复审查核实）**：probe 源码、gemm.h、gemm.cpp 注释、gemm.md §5.6（含根因块）、rebaseline §6（append 不改数）、方案书三处（直接改）、第一份 handoff 两处（append）、`fp16.md:255`（父会话直接改）。
- **挂账口径**：原生 `_mm512_madd_ph` 吞吐路线挂账，未来**硬件+工具链双具备**时在 `gemm_f16_native_available` 同分派点挂回（契约不动，判据位必须用 EDX.23）。

## 3. 剩余任务（按序执行）

### 3.1 T-next-1 · P3-B · 批内 TAA 前半流水（从头做）

**被停实现轮零产出已核实**（dag_trainer 无 P3-B 标记、无 T4 检查点、无新测试），工作树处于三刀闭环态。

- **目标**：批内 `cpu_taa_loss` 段的**无状态前半**（pred 切片 copy、isfinite 清洗、×1/nb 缩放类逐元素段）与主线程 compute/assign 重叠；**assign 与 compute 保持串行**（C6 红线）。方案 §6.2：主线程 s=0 compute；池：s=1..nb-1 的 pred 切片 copy + isfinite 预清洗（无状态）；assign 仍主线程串行消费已清洗切片。
- **坐标（2026-10-21 实读，行号可能漂移）**：`src/.../training/dag_trainer.cpp`——`:2133` 批分支 `seg_loss("cpu_taa_loss")`；`:2136-2141` C6 架构注释（两遍真实 assign：pass1 compute 真实 assign 写槽+累加 Σ，pass2 键匹配消费槽；`assign_invoke_count`/R2a 探针在盯）；`:2149-2171` pass1 逐样本 `loss_fn_->compute(*pred_ptr, target)`（`:2161`）；`:2172-2260` pass2 gradient（`:2203` isfinite 清洗；grad_all 指针直写）；`:2263` loss scaling 缩放点①；`:2313-2332` 单样本分支；`:2941` evaluate_loss compute（**不动**）。
- **设计裁决点（实读后逐条写进检查点）**：
  ① 先**测量**无状态段在本键占比再动手（方法自选要有数）；
  ② 并行安全红线：compute/assign/Σ 累加**绝不并行**（C6+C2，CQGLW 状态机跨样本串行推进）；归约序敏感段不并行（C1 位级）；并行产物按 index 槽位交接、主线程按样本序消费；
  ③ 与 P3-A 批间预取层次区分互不扰动；池嵌套降级 `in_pool_task()`（gemm_mt/P3-A 同款）；
  ④ 零新增 TrainConfig 键（C1b）；env 故障回退键同款**精确匹配**风格（如 `MYLIB_TAA_PIPELINE=0|off|OFF`）；
  ⑤ **收益预期管理**：P0 锚 `cpu_taa_loss` 仅 92.66ms（A 轨 1.8%Σ）——开/关两臂同构建实测键差值如实记录；若占比过小（键下降<10% 或绝对值<10ms/步）交付证据化「低收益」结论，**不夸大**；实现照做（用户已授权）；
  ⑥ 并行段任务失败 ⇒ 同步逐样本兜底（错误字面量不变，参考 P3-A 模式）。
- **门**：OFF 轨 FNV/hex 零变化 + e2e 同 seed 开/关逐位；assigner 探针全套（实读 `test_assigner_multigt_dose` 15 例、`test_cqglw_taa_targeted` 54 例、`assign_invoke_count` 差分）全绿；回归 10 套件全绿；C7 键口径不挪位。
- **只准改**：dag_trainer.cpp（`// P3-B` 标记，不碰 P1-A/P1-B/P2-D/P3-A 标记区）、dag_trainer.h（最小）、新测试+CMake 尾部登记、dag_trainer.md 补节。**不动** yolov8_loss/assigner 本体（必须动先论证）。
- **派工改进（本会话两次实证的教训，务必照做）**：给实现子代理的提示中**先由你实读钉死 loss 环当前行号锚点**（上表给的是 22:26 快照）+ 逐条列出裁决点，明令「禁止全库盲搜不存在的字段，符号不存在以实读为准调整设计并写检查点」——两个被停子代理（P2-D 首次、P3-B 本次）都死在盲搜上。

### 3.2 T-next-2 · 最终质量轮（全量验收，路线 1 收口）

- 全量编译 + 10 套件 + 全部 13 份检查点（12+T4）索引核对；
- 跨刀对比：P2-D/P2-E/P3-A/P3-B 相互 hunk 无回退（尤其 conv2d_operator.cpp 含 P2-D+P2-E 两刀、dag_trainer.cpp 将含 P1-A/P1-B+P3-A+P3-B、tests CMakeLists 含三刀登记块）；
- **口径一致性核对**：AVX512-FP16=0/双阻断叙述在 probe/方案书/rebaseline/handoff/gemm/fp16 全文档无残留矛盾；
- OFF 轨位级总账（C1）：四刀全部对 OFF 轨零行为变化的证据链汇总；
- 性能声明如实性（无 GPU 性能臂的三刀不得有分段下降宣称）。

### 3.3 T-next-3 · 收尾（**等用户明确「收尾」指令**，不得自动开始）

1. 修 P2-A 质量门残留 P2：env `MYLIB_GEMM_MT=0` 无测试、padded lda/ldc 臂、`t_in_pool_task` catch 内 print 抛异常缝隙（登记即可类，用户点头才动）。
2. 更新 CHANGELOG.md / README.md / CONTEXT.md；核对 docs/开发手册对应分支。
3. **删除一切临时文档**（skill `longtask-workflow` 收尾步骤已新增，2026-10-21 用户裁定）：`.dsh-acl-out/`、`.dsh_probes/`、`docs/.dsh_write_probe.txt`、`tests/ai/neural_network/.probe.txt`、`cmake-build-p2d/`（构建目录，用户明示任务后整理）、`cmake-build-*/`、过程日志、`p2e_probe_madd_ph.cpp`（gitignored 构建目录内）等本任务非交付物——**先列清单核对归属再删，不碰用户并行改动**（engine/ecs 面、并发任务的检查点）。
4. **提交纪律**：只 stage 本任务路径逐文件核对归属（§5）；`tests/ai/neural_network/CMakeLists.txt` 注意 N-2（21 行 LF→CRLF 纯行尾翻转混入 diff，按 hunk 切分）；`stash@{0}` 不碰；不整树 add。

## 4. 硬约束速查（红线）

| # | 约束 |
|---|---|
| C1 | `autocast=0` 位级一致；分支隔离；P3-B 并行段须位级中性 |
| C1b | CPU 精度/流水开关 = 既有 autocast / 内部启发式，零新增 TrainConfig 键；env 键仅故障回退面（精确匹配集） |
| C2 | loss/TAA/ciou/dfl 保持 CPU fp32 |
| C3 | 主权重/optimizer 状态 fp32（dW/dB 累加器 fp32——madd/fma 语义） |
| C6 | CQGLW 状态机：每样本每步恰 1 次 assign，样本序不可乱；compute/assign 绝不并行 |
| C7 | 分段计时键不挪位；新键纯增量（`batch_prefetch` 已嵌套 `batch_cpu_misc` 扣除口径，P3-B 新键同规则） |
| C8 | 性能 A/B 同 exe 同构建 |
| C9 | 性能实验 batch=8 起步（batch=20 DX12 DEVICE_REMOVED） |

## 5. 工作区归属切分（提交时逐文件核对；HEAD=`9b84c5aa` 恢复点之后的全部未提交改动）

| 归属 | 路径 |
|---|---|
| P0/P1-A/P1-B/P2-A（**上上会话已交付未提交，早于本会话基线**） | dag_trainer.cpp 的 P1-A/P1-B hunk、tensor.h、tensor_router.*、gemm_mt 主体、thread_pool.*、test_gpu_c2f、test_gemm_mt、test_tensor_add_inplace、gpu_path_telemetry、cpu_fp16_probe 登记块、rebaseline md、方案书、fp16.md §7 等 |
| **P2-D（本会话）** | `conv2d_operator.cpp/.h` 的 P2-D 段（pack/释放/门控/守卫）、`fp16.h`（F16C 兜底宏）、`test_conv2d_half_cache.cpp`（新）、fp16.md §3.7/3.8/§8、conv2d_operator.md §5.4/5.5 |
| **P2-E（本会话）** | `gemm.h`（+287 行 f16 内核/声明）、`gemm.cpp`（+218 分派/mt/env/钩子）、conv2d_operator.cpp 的 dW 接线 hunk、`test_gemm_f16.cpp`（新）、gemm.md §4.7/§5.6、conv2d_operator.md §5.6、**假阳性更正链**：cpu_fp16_probe.cpp、rebaseline §6（append）、方案书三处、第一份 handoff 两处、fp16.md:255（父会话改） |
| **P3-A（本会话）** | `dag_trainer.cpp`（4 hunk 全 `// P3-A`，可整文件归属）、`dag_trainer.h`（+28）、`test_batch_prefetch.cpp`（新）、tests CMakeLists 的 P3-A 块、dag_trainer.md §11 |
| **P3-B（待做）** | dag_trainer.cpp loss 环 `// P3-B` hunk、新测试、dag_trainer.md 补节 |
| **非本任务（勿动）** | `src/engine/ecs/`、`tests/engine/`、`include/engine/ecs/`、`src/engine/CMakeLists.txt`、`tests/engine/CMakeLists.txt`、`tests/engine/test_ecs.cpp`（**并发 ECS 代理**，检查点目录 `*-ecs-*` 同属）；`.dsh-acl-out/` 等探针残留（收尾时按 §3.3 清理）；`dag_trainer.cpp.full_backup`（9/9 历史遗留）；`stash@{0}` |

`conv2d_operator.cpp` 同时含 P2-D+P2-E 两刀 hunk；`tests/ai/neural_network/CMakeLists.txt` 含三刀登记块 + N-2 行尾翻转——均按 hunk 切分或经用户确认后整文件。

## 6. 关键坐标速查（行号以实读为准）

| 用途 | 坐标 |
|---|---|
| P3-B loss 环（两遍 assign） | `dag_trainer.cpp:2133-2261`（快照 22:26）、单样本 `:2313-2332`、scaling① `:2263` |
| P3-A 预取 | `dag_trainer.cpp` stack_batch_core/env 解析（`// P3-A` 4 hunk）；`batch_prefetch_allowed` 精确匹配 `:243-247` |
| gemm_f16 | `core/gemm.h`（f16 内核+声明）、`gemm.cpp`（`gemm_f16_native_available` 分派、env `MYLIB_GEMM_F16`、钩子） |
| conv2d half 缓存 + dW 接线 | `conv2d_operator.cpp`（`p2d_half_storage` 门控、col pack+`={}` 真释放 `:251/:1119`、dW `f16_route`） |
| fp16 单源 | `core/fp16.h`（标量 RNE/packed/F16C/fast + 兜底宏） |
| CPUID 探针（已修 EDX.23） | `tests/ai/neural_network/cpu_fp16_probe.cpp`（`:115` 附近） |
| 既有 env 回退先例 | `MYLIB_GEMM_MT`（gemm.cpp:185，首字符+缓存）、`MYLIB_BATCH_PREFETCH`（精确匹配）、RHI_*（context_host.cpp:64-72） |
| 池嵌套降级 | `runtime/thread_pool.hpp` `in_pool_task()` |
| 方案 / 基线 | `docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` / `…-cpu-hotpath-rebaseline.md` |

## 7. 已知挂账

- **GPU 性能臂（C9）三刀均未跑**（本机无 GPU 显示环境）；`test_gpu_c2f` 需 GPU 未跑；P3-A/P2-D/P2-E 分段键性能对比待真机。
- **e2e 0xC0000005**（线程池×日志析构）：间歇；本会话多轮未复现，继续挂账。
- **预存编译失败（与本任务无关）**：`test_conv2d_op`（protected 访问器 C2679/C2248）、`test_batch4_operator_targeted`（LNK2001 dx12 无补链）——HEAD 从未构建成功。
- **P2-A 残留 P2**：`MYLIB_GEMM_MT=0` 无测试、padded ld 臂、t_in_pool_task 极端异常缝隙。
- **P2-E 登记**：mt 块数断言硬编码 micro=8（非 AVX-512 不可移植）、probe exe 不在盘（.cpp 在、证据可复现）、madd_ph 吞吐挂账（硬件+工具链双具备后挂回）。
- **P3-A 登记**：N-2 tests CMake 21 行 LF→CRLF 翻转（提交切分注意）、K-1「MYLIB_GEMM_MT 同款」措辞、K-2 解析集为 RHI 子集、K-4（test_batch_prefetch 未跟踪无 diff 基线）、覆盖面=is_detect 堆叠段（惰性 loader 需重裁）、大 batch memcpy 带宽竞争未实测。
- **P2-D 沿袭**：GPU 生产链路运行时验证缺（无 GPU）；backward 瞬态峰值仍高 2E_col（四文档如实入册）。
- **环境**：`build/` 目录 ACL 拒沙箱写入（用 `cmake-build-p2d/`）；**本会话末段 pwsh 沙箱后端故障**（`--temp is not an existing directory: …\Temp\dsh-XXXX` 拒启动）——处置：对**只读命令**用一次 `danger-full-access` 提权重试（已验证可用），若复发可考虑跑 `diagnose-windows-sandbox-acl` 或向用户报告。

## 8. 施工纪律（沿用 + 本会话实证）

1. 每轮「实现者子代理 → 质量轮子代理 →（必要时）修复轮 → 修复审查轮」；每步只发一个工具块；**父会话不采信实现者自述，只信质量轮结论**。
2. **每轮结束前必写检查点**（`%TEMP%\dsh-checkpoints\<任务号>-<ASCII任务名>-<轮次>.md`，模板四字段交接摘要；append-only 更正前轮，不覆写）。
3. **派工防盲搜**：先父会话 grep 钉死锚点行号 + 逐条列设计裁决点写进派工书 + 明令禁止全库搜不存在字段（两个被停子代理均死于盲搜；P2-D/P2-E/P3-A 的成功派工均按此模式）。
4. 不 git add/commit（除非用户明确下令）。
5. 容差：紧容差起步、逐超限归因、禁止第二次放宽（dW 包络 2⁻¹¹·Σ\|grad\|+1e-4、γ_K 双精度金标是既有两档基准）。
6. 误停/卡死子代理：直接重发新子代理并给精确锚点（用户裁定），不唤醒不留恋；检查点缺失则由新子代理审计半成品续做。
7. 全部通过后**停下询问用户**再收尾（README→上下文→里程碑→**删临时文档**→提交→收尾）。

---

## 【最终质量轮更正附注（2026-10-22）】

> 本附注为最终全量质量轮（2026-10-22）对上文的**追加更正**（append-only，原文按历史存档保留，读数以本附注为准）。

**① M-1 更正 · 预存编译失败面（§1/§7 口径）**：上文 §1/§7 记「`test_conv2d_op` + `test_batch4_operator_targeted` 两个」为**历轮局部构建口径**；最终全量构建（HEAD `9b84c5aa` 后首次）预存真实失败面 = **65 个目标**，按根因分组：A≈39 rhi `register_backend` 缺 dx12 补链（与 test_batch4 同符号同根因）、B GLEW 4、C error C20（含 `test_conv2d_op` 及 conv 兼容层/MockLoss/debug 歧义/CV RGB_Camera）、D main/SDL_main 5、E ansi_optimizer 3、F TypeRegistry/`ensure_built_in_registered` 1（HEAD r4 断层）、G LNK1181 mylib_thread 2——**全部预存/环境/并发，本任务引入=0**（符号级+文件级双证，18 核心 exe 全建成）。

**② N-2 更正 · `MYLIB_GEMM_F16` 口径分层**：上文「缺省 0」为简写；实现以 `gemm.cpp` 首字符判关、**未设=启用**为准。R2 §2「env≠0 才 native」公式以实读 `gemm.cpp` 为准（最终质量轮实跑 OFF=0 判据成立）。

**③ 检查点/构建目录索引口径更正**：前 12 份检查点被外部临时目录清理删除，最终轮索引改用 R2 §2/§7 汇总 + 工作树 diff 复审替代（已在最终质量轮判定注明）；`cmake-build-p2d/` 已不存在，本会话改用既有 `build/`。

**④ 方案书状态行同步**：`2026-10-20-cpu-mixed-precision-pipeline-overlap.md` :7 实施状态行已同步更新为最终态（P3-B 已四轮闭环、全量验收 PASS、任务完成待提交）——本附注与该直接改配套。

**最终验收（如实）**：ctest 18/18 全绿（15+ 任务套件含 FNV/hex 双金标）；全量构建预存失败面 65 目标分组定性全为预存/环境/并发、本任务引入=0；OFF 轨四刀位级证据链完整。e2e 位级锚：P3-A `24.881001`、P3-B sample `24.881001` / two_pass `24.821482`（ON==OFF）。全部四轮闭环**未提交**。
