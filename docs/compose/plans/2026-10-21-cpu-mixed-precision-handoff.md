# CPU 混合精度 + 流水重叠 · 接续提示词（2026-10-20 会话收束）

> 用法：把本文全文粘贴给下一个会话/子代理。下一会话看不到上一会话对话，本文 + 方案书 + rebaseline 即全部上下文。
> 取代关系：首份方案书 `2026-10-20-cpu-mixed-precision-pipeline-overlap.md`；P0 基线 `2026-10-20-cpu-hotpath-rebaseline.md`。

## 1. 身份与总目标

你是 My_lib 仓库（`E:\文档\work_space\C++\My_lib`，C++20 训练推理库）的实现者。任务 = CPU 混合精度扩展 + CPU 反向/流水优化：

- **已交付（本会话，未提交）**：P0 重测归因 → P1-A 旧通道收口 → P1-B merge in-place → P2-A GEMM 行块并行。四轮均「实现者→质量门」通过。
- **待做（顺序执行，用户已授权）**：切片 S3 = **P2-D**（CPU 反向 half 缓存，门控=autocast）+ **P2-E**（AVX512-FP16 GEMM）；切片 S4 = **P3-A**（批预取）+ **P3-B**（TAA 前半流水）。
- **已除名**：P1-C（回退台账 0）、P2-B/P2-C/P3-C（opt_step/taa 占比过低，方案 §8 表已改）。

**首件动作（写任何代码之前）**：

1. `git status` 快照 + `git log -1` 记 HEAD；`git stash list`——工作树混有多刀未提交改动（见 §5 归属表），**不得整树 add、不得回滚他人 hunk**。
2. 读三份文档：方案书（§0 硬约束 / §5 P2-D/E / §6 P3 / §7 配置面=仅 autocast）；rebaseline（P0 基线）；本文 §2–§6。
3. 构建冲突时等待 cmake 完成（不轮询不放弃）。

## 2. 已完成状态摘要

### 2.1 性能锚点演进

| 阶段 | A 轨 Σ_all | A 轨 step 中位 | bwd_old_channel | 关键证据 |
|---|---|---|---|---|
| P0 基线（HEAD 864997e7） | 5155 ms | 5.25 s | **871 ms**（16.9%Σ） | rebaseline md |
| P1-A 后 M2 | **4152 ms**（−19.4% vs 锚） | **3.7 s** | **0** | final loss 三臂与改前逐位同 30.6378/29.7169/30.3190 |
| P1-B / P2-A | 不宣称分段下降（结构刀 / CPU 路径） | — | 保持 0 | 见各刀交付 |

**P0 关键发现（不得重新假设）**：

- `bwd_cpu_compute` **键零执行**（R4/R7 GPU multi 全命中）——P5「49%Σ」失效。
- 旧通道根因双客源：G2 提前 sync（464ms）+ G1 deps==0 源算子（186ms）；P1-A 两刀已消。
- 回退台账全 0；本机 AVX512-FP16 生效=1；`opt_step`≤0.2%Σ、`cpu_taa_loss`≤2.7%Σ。
  > 【2026-10-21 更正注 · T2 P2-E 修复轮】本行「AVX512-FP16 生效=1」为假——P0 探针
  > `cpu_fp16_probe.cpp` 原读 leaf7 EBX.23（=OSPKE），正确位 EDX.23 实测=0，且
  > VFMADD231PH 执行 #UD ⇒ 本机硬件**无** AVX512-FP16（探针源已修，重跑=0）。原文保留
  > 作接续快照存档，读数以本更正注为准；详见 rebaseline §6 更正注。

### 2.2 各刀交付（全部未 git add/commit）

| 刀 | 生产改动 | 测试 | 质量门 |
|---|---|---|---|
| P0 | 零（探针+文档） | cpu_fp16_probe 1/1 | PASS-with-fixes（3×P2 已修） |
| P1-A | dag_trainer.cpp：gpu_core `==1→<=1` + empty continue；sync 迁 `!gpu_multi_done` 内 | test_gpu_c2f 28/28（fan-out **64→96**）、dag_trainer 11/11、e2e 6/6 | PASS-with-fixes（3×P2 已修） |
| P1-B | tensor.h add_inplace 守卫收紧；tensor_router `get_cpu_mut`；dag_trainer 2 合并点原地 | test_tensor_add_inplace 4/4 | PASS-with-notes（2×P2 已修） |
| P2-A | gemm_mt；thread_pool `in_pool_task()`；conv2d backward dW/dX 接入 | test_gemm_mt 6/6（阈值用例已改 M=16,N=64,K=64 区分性）、gemm 22/22 | PASS（6×P2 中 2 项已修，余登记） |

### 2.3 用户裁定（不得推翻）

1. **CPU 混合精度开关 = 既有 `TrainConfig::autocast`**，不新增 `cpu_fp16_*` / `cpu_mt_*` 平行配置键。
2. 顺序执行；开发手册更新压进每轮质量门。
3. 本会话收束：总结 + 接续提示词（本文）。

## 3. 剩余任务（下一会话按此重建任务面板）

### T-next-1 · P2-D · CPU 反向 half 缓存（切片 S3 前半）

- 方案 §5.4：`sync_cpu_backward_cache` 下载后可选转 half 存；`Conv2dOperator::backward` 的 `cached_input_`/`cached_col_`/`dy` 首刀；dW/BN/optimizer 不动（C3/C4）。
- **门控=autocast**（C1b）；`autocast=0` 位级保旧。
- 转换：`core/fp16.h` 单源优先；F16C 须与 RNE 位级对拍，不一致则弃 F16C。
- 门：OFF 全绿；ON 轨 CPU 反向 vs fp32 参考 half-eps 包络（紧容差逐超限归因）。
- 注意：生产 GPU 全命中时 CPU 反向缓存路径可能零执行——收益在回退/混合场景；如实声明。

### T-next-2 · P2-E · AVX512-FP16 GEMM（切片 S3 后半）

- 探针已证 AVX512-FP16=1；方案 §5.5 `_mm512_madd_ph` 路线。
  > 【2026-10-21 更正注 · T2 P2-E 修复轮】上句「探针已证 AVX512-FP16=1」为假（探针
  > EBX/EDX 位误读，实测 EDX.23=0 + #UD）——P2-E 实际按方案 §5.5「不支持」分支实现：
  > F16C/vcvtph2ps 流式转换 + fp32 AVX-512 FMA（本机唯一合法分支）；`_mm512_madd_ph`
  > 原生路线另被 MSVC 工具链阻断（无 intrinsic，C3861）。挂回需硬件+工具链双具备。
  > 原文保留作快照存档，详见 T2-p2e 检查点与 rebaseline §6 更正注。
- **门控=autocast**（half 操作数路径仅 ON 轨）；OFF 轨保持现有 AVX-512 fp32 内核逐位。
- 可基于 gemm_mt 架构加 half 入口；与 P2-A 位级对拍体系同款（half 路径 vs fp32 参考进容差，不追求与 fp32 位级）。
- 手册 gemm.md 补节。

### T-next-3 · P3-A · 批预取双缓冲（切片 S4）

- 方案 §6.1：工作线程预取/堆叠批 N+1；**样本序确定性**（按 index 预取）；与 stack_batch_inputs 对接。
- 门：同 seed 输入张量位级；dataset 读线程安全实读。

### T-next-4 · P3-B · 批内 TAA 前半流水（切片 S4）

- 方案 §6.2：pred 切片 copy + isfinite 清洗可并行；**assign 串行**（C6：每样本每步恰 1 次 assign、样本序）。
- 门：assigner 探针全套；cpu_taa_loss 期望下降（P0 锚 ≤2.7%Σ，收益有限——若 P2-D/E 后该键仍低，评估是否降级）。

### T-next-5 · 收尾（等用户明确「任务完成收尾」指令）

- 修 P2-A 质量门残留 P2：env `MYLIB_GEMM_MT=0` 无测试；padded lda/ldc 臂；`t_in_pool_task` catch 内 print 抛异常残留缝隙（登记即可）。
- 更新 CHANGELOG.md / README.md / CONTEXT.md；检查 docs/开发手册对应分支。
- **提交纪律**：工作树混有多刀——只 stage 本任务路径；逐文件核对归属（ADR 2026-10-07）；不碰 stash@{0}（若仍在）。

## 4. 硬约束速查（红线）

| # | 约束 |
|---|---|
| C1 | `autocast=0` 位级一致；分支隔离 |
| C1b | CPU 精度开关 = 既有 autocast，零新增精度键 |
| C2 | loss/TAA/ciou/dfl 保持 CPU fp32 |
| C3 | 主权重/optimizer 状态 fp32 |
| C6 | CQGLW 状态机：每样本每步恰 1 次 assign，样本序不可乱 |
| C7 | 分段计时键不挪位；新键纯增量 |
| C8 | 性能 A/B 同 exe 同构建 |
| C9 | 性能实验 batch=8 起步（batch=20 DX12 DEVICE_REMOVED） |

## 5. 工作区归属切分（提交时逐文件核对）

| 归属 | 路径 |
|---|---|
| P0 | `tests/.../cpu_fp16_probe.cpp`、CMake 登记、rebaseline md、方案书、fp16.md §7 |
| P1-A | `dag_trainer.cpp`（G1/G2 hunk + 计时分桶）、`gpu_path_telemetry.h/.md`、`test_gpu_c2f.cpp`（fan-out 96）、dag_trainer.md §5.3/§9 |
| P1-B | `tensor.h`（add_inplace）、`tensor_router.h/.cpp`（get_cpu_mut）、`dag_trainer.cpp`（2×P1-B 标记）、`test_tensor_add_inplace.cpp`、tensor.md、tensor_router.md |
| P2-A | `gemm.h/.cpp`、`thread_pool.hpp/.cpp`、`conv2d_operator.cpp`（backward 两处）、`test_gemm_mt.cpp`、gemm.md、test_operators ensure_built_in_registered、detect_head/operators dx12 补链 |
| **非本任务（勿动）** | parser 文档重组、`old/parser/`、`async_inference_engine.h` 注释、letterbox.md 等——用户并行，确认后再谈 |

`dag_trainer.cpp` **同时含 P1-A 与 P1-B hunk**（注释已标 `P1-A`/`P1-B`）——整文件一起 stage 或按 hunk 切分。

## 6. 关键坐标速查（行号以实读为准，可能漂移）

| 用途 | 坐标 |
|---|---|
| TrainConfig autocast | `include/.../training/dag_trainer.h:62-66` |
| gpu_core G1 条件 | `dag_trainer.cpp` 反向循环 `deps_g.size() <= 1`（P1-A 后） |
| G2 sync 新落点 | `dag_trainer.cpp` `if (!gpu_multi_done)` 内 `backward_multi` 前 `bwd_cpu_sync_cache` |
| P1-B 合并点 | dag_trainer 旧通道 deps==1 + bwd_cpu_merge（P1-B 标记） |
| gemm_mt | `core/gemm.h` / `gemm.cpp`；回退 env `MYLIB_GEMM_MT` |
| in_pool_task | `runtime/thread_pool.hpp` 导出 |
| conv2d backward 接入 | `conv2d_operator.cpp` dW/dX 两处 gemm_mt |
| fp16 单源 | `core/fp16.h` |
| CPUID 探针 | `tests/.../cpu_fp16_probe.cpp` |
| P0 基线 md | `docs/compose/plans/2026-10-20-cpu-hotpath-rebaseline.md` |

## 7. 已知挂账

- e2e 退出 0xC0000005（线程池×日志析构）：间歇；旧包 10-19 2/2 复现、新包 1/1 干净——继续挂账。
- P2-A 残留 P2：env 路径无测、padded ld 臂缺、t_in_pool_task 极端异常残留（防御性）。
- G1 使无 `backward_gpu_tensor` 的源算子每步多 1 attempt+1 fallback 台账（可解释）；测试断言 fallback 全零的图含此类源算子会红。
- 工作区并行改动需用户确认来源后方可提交。

## 8. 施工纪律（沿用）

1. 每轮「实现者子代理 → 质量门子代理 →（必要时）修复轮」；每步只发一个工具块。
2. 不 git add/commit（除非用户明确下令）。
3. 容差：紧容差起步、逐超限归因、禁止第二次放宽。
4. 误取消子代理时：`actor send` 唤醒继续，勿重开浪费上下文。
5. 会话卡死/工具 abort：唤醒子代理而非重做已完成工作。
