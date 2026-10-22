# CPU 热路径重测归因 · Phase 0 Rebaseline（改前唯一基线）

> 方案：`docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §3 Phase 0
> 产物性质：**只读测量 + 探针**——生产 `src/`、`include/` 零改动；本文件是 Phase 1–3
> 的唯一改前基线，后续任何分段键变化一律对齐本表。
> 生成：2026-10-20（真机 DX12）。

---

## 1. HEAD / 构建 / 环境

| 项 | 值 |
|---|---|
| HEAD | `864997e732ecad7a9d5e250bb30df1ecc91a14a7`（2026-10-20 12:40 +0800，chore(restore-point): engine r4 runtime接线动工前快照） |
| 载体 | `tests/ai/neural_network/test_fp16_perf_ab.cpp`（已入库，1415 行）+ CMake 登记 `CMakeLists.txt:1804-1821` |
| 构建时间 | 2026-10-20 15:34–15:35（Release；`cpu_fp16_probe.exe` 15:34:38 / `test_fp16_perf_ab.exe` 15:35:07） |
| 运行时间 | 2026-10-20 ~15:38–15:52（报告生成时间戳 15:52:05），EXIT=0，用例 PASS |
| GPU | NVIDIA GeForce RTX 5060 Laptop GPU（DX12，device=RHI）；nvidia-smi 不可得 ⇒ 利用率 N/A |
| CPU | AMD Ryzen 9 9955HX 16-Core Processor，hw_threads=32（CPUID 探针实读，见 §6） |
| 协议 | apple 数据 train 子采样 200、YOLOV8N_JSON + operator_fusion=false、seed=42、DX12、epochs=1（强制）、**batch=8**、暖机批 1..5 剔除、计时窗=**批 6..25**（win=5:20）、**reps=2**、臂序逐 rep 交错 O1,A1,B1,O2,A2,B2、臂间 DAGTrainer 析构 + compute_context shutdown→re-initialize |
| 臂语义 | OFF=autocast=0；A=autocast=1+`rhi::fp16_legacy_fp32=true`（路线 A `_fp16`）；B=autocast=1+legacy=false+native_avail=1（路线 B `_fp16_native`）。**三臂全跑成**（任务要求的 OFF+ON(B) 已含，A 臂额外取得） |
| 干扰声明 | 跑前本机有用户并行构建（已按约束等待其完成后才启动构建/跑批）；**跑中出现并行负载尖峰**（OFF rep2 出现 28.3s 批、B rep1 后半 16~23.2s 批、A rep1 一个 12.6s 批）⇒ 绝对值含干扰，三臂同进程同构建互比仍互相公平；与 3.9→4.2 s/step 跨 exe 取证隔离 |
| 原始产物 | `build/tests/Release/neural_network/p6_perf_ab_dx12.md`（权威原始数，不入 git）；过程日志 `%TEMP%\p0_rebaseline_ab.log` |

## 2. 四键真值（ms/步，跨 rep 中位；**Phase 1–3 核心观测面**）

| 四键 | OFF | A（路线A） | B（native） | 占 Σ（OFF/A/B） |
|---|---|---|---|---|
| **bwd_cpu_compute** | **键未出现（0 次执行）** | 键未出现 | 键未出现 | 0 / 0 / 0 |
| **bwd_old_channel** | **957.08** | **870.96** | **1311.56** | 12.6% / 16.9% / 20.5% |
| **cpu_taa_loss** | **113.84** | **92.66** | **172.96** | 1.5% / 1.8% / 2.7% |
| **opt_step** | **12.36** | **8.82** | **14.92** | 0.2% / 0.2% / 0.2% |
| 四键合计 | 1083.28 | 972.44 | 1499.44 | **14.3% / 18.9% / 23.4%** |

**bwd_cpu_compute「键未出现」的定根（只读实读，非伪造 0）**：
该键埋点 `dag_trainer.cpp:1666` 受 `if (!gpu_multi_done)`（`:1663`）护——仅当 **GPU 多输出
反向未完成落 CPU `backward_multi`** 时才构造计时器。本次 6 跑（3 臂 × 2 rep）`segment_ms`
nkeys=18 恒定且**无此键** ⇒ 该分支零执行：HEAD 上 R4 多输出接线 + R7 detect_head GPU 反向
使 **GPU 多输出常驻路径 100% 命中**（旁证：`bwd_gpu_multi` 键有值 193.9/113.3/166.0 ms/步，
回退台账全 0，见 §5）。同理 `bwd_cpu_merge`（`:1684`，同分支内）、`bwd_cpu_multi_*` 动态桶
（`:1674`）、`t4_dh_*`（detect_head CPU 反向内部键）**均零出现**。

## 3. 全分段表（18 键 + Σ，ms/步，跨 rep 中位）

> **Δ 列图例（原报告口径）**：变化列为**降幅%**，**正 = 目标臂更小（更快）**，负 = 目标臂更大（更慢）。例：`bwd_old_channel` 行 A 列 `9.0%` = A 比 OFF 快 9%；B 列 `-37.0%` = B 比 OFF **慢** 37%。

| 分段键 | OFF | A | B | ΔA/OFF | ΔB/OFF | ΔB/A |
|---|---|---|---|---|---|---|
| close_drain | 2349.88 | 1709.56 | 1762.72 | 27.2% | 25.0% | -3.1% |
| fwd_overhead | 1807.90 | 854.12 | 1116.74 | 52.8% | 38.2% | -30.7% |
| bwd_old_channel | 957.08 | 870.96 | 1311.56 | 9.0% | -37.0% | -50.6% |
| compute_batch | 1244.76 | 785.76 | 851.20 | 36.9% | 31.6% | -8.3% |
| bwd_gpu_core | 598.00 | 358.22 | 485.54 | 40.1% | 18.8% | -35.5% |
| bwd_drain | 113.92 | 141.62 | 210.46 | -24.3% | -84.7% | -48.6% |
| bwd_gpu_multi | 193.90 | 113.32 | 165.98 | 41.6% | 14.4% | -46.5% |
| cpu_taa_loss | 113.84 | 92.66 | 172.96 | 18.6% | -51.9% | -86.7% |
| prologue_upload | 39.42 | 89.24 | 138.62 | -126.4% | -251.6% | -55.3% |
| batch_cpu_misc | 79.62 | 42.20 | 67.06 | 47.0% | 15.8% | -58.9% |
| bwd_grad_fetch | 22.20 | 21.16 | 28.24 | 4.7% | -27.2% | -33.5% |
| bwd_cpu_path | 19.64 | 18.28 | 23.12 | 6.9% | -17.7% | -26.5% |
| terminal_dl | 13.20 | 16.32 | 22.74 | -23.6% | -72.3% | -39.3% |
| bwd_overhead | 19.54 | 19.14 | 19.22 | 2.0% | 1.6% | -0.4% |
| grad_epilogue | 14.64 | 13.30 | 16.08 | 9.2% | -9.8% | -20.9% |
| opt_step | 12.36 | 8.82 | 14.92 | 28.6% | -20.7% | -69.2% |
| epoch_misc | 0.54 | 0.50 | 0.44 | 7.4% | 18.5% | 12.0% |
| bwd_prologue | 0 | 0 | 0.02 | N/A | N/A | N/A |
| **Σ_all（覆盖合计）** | **7600.44** | **5155.18** | **6407.62** | 32.2% | 15.7% | -24.3% |

口径校验：残差/步 = 全轮均值×1000 − Σ_all = OFF 0.034 / A 0.039 / B 0.024 ms（≈0 ⇒ 覆盖≈100%）。

### 步耗时主指标（计时窗批 6..25，跨 rep 合并中位）

- OFF = **6.85 s** → A = **5.25 s**（−23.4%）→ B = **5.15 s**（−24.8% vs OFF，−1.9% vs A）
- 窗内均值 OFF/A/B = 7.7125 / 5.1775 / 6.775 s（均值被尖峰抬升 ⇒ 中位为主指标）
- 分臂 step 中位：OFF rep1 6.4 / rep2 7.75；A rep1 4.35 / rep2 5.3；B rep1 4.4 / rep2 5.4
  —— B rep1 **窗内中位**干净（4.4，后半尖峰不影响中位）但其 Σ/均值被污染；OFF rep2 全窗抬升。

### 三项分列（对照 P5 预期管理，非本阶段判据）

| 项 | OFF | A | B |
|---|---|---|---|
| 显存峰值 | 4330.18 MB | 2313.28 MB（−46.6%） | 2313.80 MB（−46.6%） |
| 批内 IO/步 | 552.209 MB | 281.901 MB（−49.0%） | 281.901 MB（−49.0%） |
| step 中位 | 6.85 s | 5.25 s（−23.4%） | 5.15 s（−24.8%） |

## 4. 与 P5 数字对照（漂移说明）

P5 有两个版本引用面：**原版**（2026-10-15，`da5b1d6e` 前，数字经 P5 交接 §2.3 转引，原始
md 已被覆盖）与**盘上重跑版**（2026-10-17，`build/tests/Release/neural_network/p5_perf_ab_dx12.md`，
HEAD `da5b1d6e`，win=5:6 reps=1 臂）。本表三列对照：

| 项 | P5 原版（10-15，交接转引） | P5 盘上版（10-17，OFF/ON） | **Phase 0（10-20，HEAD，OFF/A/B）** |
|---|---|---|---|
| bwd_cpu_compute | 5210 → **5415** | 6.82 → 7.0 | **键未出现（0 执行）** |
| bwd_old_channel | 835 → **1179** | 592 → 650 | **957 / 871 / 1312** |
| cpu_taa_loss | （交接未列） | 73.8 → 74.7 | **113.8 / 92.7 / 173.0** |
| opt_step | （交接未列） | 7.27 → 5.45 | **12.4 / 8.8 / 14.9** |
| Σ_all/步 | 10687 → 10994 | 5452 → 5326 | **7600 / 5155 / 6408** |
| step 中位 | 9.85 → 9.75 s | 5.2 → 5.25 s | **6.85 / 5.25 / 5.15 s** |
| 键集合 | 24 键（含 t4_dh_*、bwd_cpu_multi_*、bwd_cpu_merge） | 同左 | **18 键：t4_dh_*、bwd_cpu_compute、bwd_cpu_merge、bwd_cpu_multi_* 全消失；新键 bwd_gpu_multi 出现** |

**漂移归因（只读实读锚点）**：
1. **键集合塌缩 = R4 多输出接线 + R7 detect_head GPU 反向生效**：`bwd_gpu_multi`
   （`dag_trainer.cpp:1521`，R4 独占键）替代 `bwd_cpu_multi_*`/`bwd_cpu_merge`/`t4_dh_*`
   的位置；`!gpu_multi_done` 分支（`:1663`）零执行 ⇒ `bwd_cpu_compute` 从 5415（P5 原版
   病灶）→ 7（10-17 残余）→ **0（HEAD）**。**P5 §1.3 所谓「bwd_cpu_compute 49% 占比」在
   HEAD 已不成立，不得再引用**。
2. **bwd_old_channel 仍是 ON 轨 CPU 侧第一大键**：835→1179（P5 原版 +41%）→ A 871 / B 1312
   （HEAD；B 比 A 慢 50.6% 受 B rep1 干扰与 native prologue 贵影响，中位口径下 A/B 差值
   置信度低，如实标注）。
3. **Σ 全面下移**：10994（P5 原版 ON）→ 5326（10-17 ON）→ 5155（HEAD A）——主因即上述
   CPU multi/t4 桶消灭 + fwd_overhead 变化；OFF 7600 高于 10-17 的 5452，主要含**本次跑机
   干扰抬升**（OFF rep2 全窗 6.4→7.75、28.3s 尖峰），不作跨 exe 归因（C8：只报本进程内差值）。
4. **步耗时主指标**：5.25 s（A）与 10-17 盘上版 ON 5.25 一致；B 5.15 略优（窗中位口径）。
5. 方案书 §1.2 表引的是 **P5 原版（10-15）** 数字——本 rebaseline 发布后，§1.3「改前必须
   先重测」的强制要求已满足，**Phase 1–3 一律以本文件 §2/§3 为准**。

## 5. 回退台账摘要

| 台账面 | 读数 | 说明 |
|---|---|---|
| `gpu_fallback_total` 增量（fbΔ，6 跑） | **0 / 0 / 0 / 0 / 0 / 0** | `gpu_path_telemetry.h:82`；全 0 ⇒ `note_gpu_fallback`（`:72`）整场零调用，**按算子聚合台账为空** |
| 日志回退行 | 0 行 | `%TEMP%\p0_rebaseline_ab.log` grep `fallback/回退` 零命中 |
| `bwd_cpu_multi_<op>` 动态桶 | 键未出现 | `dag_trainer.cpp:1674` 分桶零执行（与 fbΔ=0 互证） |
| `t4_dh_*`（branch_bwd/sum/split） | 键未出现 | detect_head CPU 反向（T4 归因面）整场未走 ⇒ R7 GPU 反向全命中 |
| `bwd_gpu_multi`（R4 独占键） | 193.9 / 113.3 / 166.0 ms/步 | GPU 多输出反向实际执行面（OFF/A/B） |
| batch_io 批内违规事件 | 0 / 0 / 0 | 与回退台账无关，顺记 |

**结论：GPU 常驻单输入/多输出失败率 = 0；sync_cpu_backward_cache 失败 = 0（无回退行）。
「为什么 GPU 路径没接住」类问题（方案 §3.3 第 2 行）在 HEAD 不触发。**

## 6. CPUID 矩阵（`tests/ai/neural_network/cpu_fp16_probe.cpp`）

- 构建/运行：2026-10-20 15:34:38 构建，15:36 跑绿（1/1 PASS，EXIT=0）。
- CMake 登记：`tests/ai/neural_network/CMakeLists.txt` 尾部（`DEPENDS debug_test`，纯 CPU 零 GPU 链接）。

```
[CPUID] max_leaf=13 max_ext_leaf=2147483687 leaf7_ok=1
[CPUID] brand="AMD Ryzen 9 9955HX 16-Core Processor"
[CPUID] hw_threads=32
[CPUID] leaf1: avx=1 osxsave=1 fma=1 f16c=1
[CPUID] leaf7: avx2=1 avx512f=1 avx512_fp16=1
[CPUID] xcr0_os: ymm=1 zmm=1
[CPUID] effective: avx=1 avx2=1 f16c=1 avx512f=1 avx512_fp16=1
[CPUID] VERDICT: AVX512-FP16 可用 => P2-E 走 _mm512_madd_ph 原生 half 乘加路线
```

| 扩展 | CPUID 位 | OS(xcr0) | 生效 |
|---|---|---|---|
| AVX2 | 1 | ymm=1 | **1** |
| FMA | 1 | ymm=1 | **1** |
| F16C | 1 | ymm=1 | **1** |
| AVX512F | 1 | zmm=1 | **1** |
| **AVX512-FP16** | **1** | zmm=1 | **1** |

⇒ 方案 §5.5 P2-E 判据走「支持」分支：Zen5 暴露 AVX512-FP16，GEMM 可加
`_mm512_madd_ph`（half 乘 + fp32 累加）路线，不必停在 F16C 转换版。

> **【更正注 · 2026-10-21（T2 P2-E 修复轮）】本节 `avx512_fp16=1` 与「走支持分支」结论
> 为假，系探针位误读**：`cpu_fp16_probe.cpp` 原读 `bit(r7.ebx, 23)`，而 leaf7 EBX.23 是
> **OSPKE**（本机=1）；AVX512_FP16 实际在 leaf7 **EDX.23**。独立 CPUID 复核
> `CPUID.7.0 EDX=0x00000110 ⇒ AVX512_FP16(EDX.23)=0`；且 `_mm512_fmadd_ph`
> （VFMADD231PH）编译通过后**执行实测 0xC000001D 非法指令** ⇒ 本机硬件**无**
> AVX512-FP16，正确判据应走「不支持 ⇒ F16C/vcvtph2ps 流式转换 + fp32 FMA」分支
> （P2-E 实现正是该形态，为本机唯一合法分支）。探针源已修（改读 EDX.23）并重跑验证
> `avx512_fp16=0`。上方原表/原输出按历史报告**保留存档**，读数以本更正注为准。

## 7. Phase 1 主攻建议（按方案 §3.3 分支判据逐条）

| §3.3 判据 | 本次观测 | 触发？ | 结论 |
|---|---|---|---|
| `bwd_old_channel` >15% Σ | OFF 12.6% / **A 16.9% / B 20.5%** | **是（ON 轨）** | **Phase 1 优先（P1-A 旧通道收口）成立**——A 轨 baseline 870.96 ms/步，P1-A 门「≥−50%」以本数为锚 |
| `bwd_cpu_compute` 残差大且回退率高 | 键 0 执行、fbΔ=0 | 否 | 「GPU 路径没接住」补接线项**不做**；P1-C（multi dtype 对齐）**无台账支撑，降级不启动** |
| 四键均衡且 Σ 仍 ~8s | 四键合计仅 14.3/18.9/23.4%；Σ=7.6/5.2/6.4s | 否 | 形态不符；CPU 四键已非主导 |
| `cpu_taa_loss` >20% Σ | 1.5% / 1.8% / 2.7% | 否 | **P2-C 样本级并行不提前**（P5 时代假设不成立） |

**附加观测（方案 §3.3 未列，如实登记供裁决）**：
1. **§9.3 收缩闸**：`close_drain+compute_batch` = OFF 47.3% / A **48.4%** / B 40.8% Σ——
   未过 50% 不收缩，但 **A 轨逼近警戒线**；Phase 1 把 CPU 段砍薄后该占比会自然上升，
   Phase 2 中途需按 §9.3 复测，若 >50% 按方案收缩回 GPU 侧。
2. **fwd_overhead 升为 ON 轨第二大键**：A 854.12（16.6% Σ）/ B 1116.74（17.4%）/ OFF
   1807.90（23.8%）——前向编排/拆批（`dag_trainer.cpp:509`）在 P5 原版是 736（~7% Σ），
   现随 Σ 变薄占比翻倍。方案未设对应分支；建议 Phase 1 收口 old_channel 时**顺带评估**
   fwd_overhead 构成（是否含可并行/可预取段，接 P3-A/流水叙事），不改数学。
3. **`opt_step` 已可忽略**（≤0.2% Σ）⇒ 方案 P2-B 与 P3-C（Opt/Fwd 权重双缓冲）**按 §6.3
   「若 opt_step <5% Σ 则降级不做」直接降级**。
4. **B−A 差值置信度低**：B rep1 后半尖峰污染（Σ 口径 B 比 A 慢 24.3%，窗中位口径 B 却比 A
   快 1.9%）——两口径相反 ⇒ **本报告不对路线 B 吞吐下结论**（P6-B 判据另案，不属 Phase 0）。
5. `close_drain` 仍为单键最大（A 33.2% Σ）——T5 已收窄结论继续有效，属真实 GPU 等待，
   不属本方案改造面（P3-D 仅「减少不必要拆批」）。

**Phase 1 排序建议**：P1-A（旧通道收口，主攻）→ P1-B（merge 去深拷贝，**注意：**
`bwd_cpu_merge` 键已随 GPU multi 全命中而零执行，其价值点转为 `bwd_old_channel` 内的
`get_as_cpu().add()` 与 grad 合并——需在 P1-A 台账细化时重定位）→ P1-C **不做**（无回退台账支撑）。

## 8. 如实声明（未跑成/受限项）

1. **P5 原版（10-15）原始 md 不在盘**（被 10-17 重跑覆盖）——其数字只能经 P5 交接 §2.3
   转引，本对照表已标注来源；10-17 盘上版为可直读原始数。
2. **跑机干扰**：OFF rep2 / B rep1 / A rep1 各有尖峰批（见 §1），跨 rep 中位已按主指标口径
   消峰，但 Σ/均值含污染——已在 §3/§4/§7.4 逐处标注，未做第三次重跑（协议 reps≥2 已满足）。
3. **GL 臂未跑**（任务只要求真机 DX12）；`nvidia-smi` 不可得 ⇒ GPU 利用率 N/A。
4. **`TrainResult.timing` 字段未读**：T4-1（`dag_trainer.h/.cpp`）属用户并行路径零触碰——
   质量门复审时点两文件工作树已干净、改动在 `stash@{0}`（不在工作树）；步耗时以逐批行 +
   segment_ms 为准。
5. **note_gpu_fallback 按算子聚合面**：因整场零回退，`gpu_fallback_snapshot()` 必为空——
   台账以 fbΔ=0 + 零日志行两重证据登记，未单独再跑负例注入。
6. 生产 `src/`、`include/` 零改动；未 git add/commit；测试侧仅新增 `cpu_fp16_probe.cpp`
   与 CMake 登记块。

## 9. 关联文件速查

| 用途 | 路径 |
|---|---|
| 三臂 A/B 原始报告 | `build/tests/Release/neural_network/p6_perf_ab_dx12.md` |
| P5 盘上对照 | `build/tests/Release/neural_network/p5_perf_ab_dx12.md`（10-17 重跑版） |
| A/B 载体 | `tests/ai/neural_network/test_fp16_perf_ab.cpp` |
| CPUID 探针 | `tests/ai/neural_network/cpu_fp16_probe.cpp`（CMake 尾部登记） |
| 四键埋点 | `src/AI/neural_network/training/dag_trainer.cpp:1432`（old_channel）/ `:1666`（cpu_compute，`!gpu_multi_done` 护）/ `:1905,:2085`（taa）/ `:2146`（opt） |
| 方案 §3 分支判据 | `docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md` §3.3 |
