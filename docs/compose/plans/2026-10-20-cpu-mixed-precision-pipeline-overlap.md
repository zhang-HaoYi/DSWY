# CPU 混合精度扩展 + CPU 反向段/流水重叠 实施方案

> 目标：在 GPU 侧 fp16/fp32 混合精度（P0–P6）已闭环的前提下，把混合精度链条延伸到 **CPU 残余热路径**，并对 **CPU 反向段** 与 **批间流水** 做重叠优化，压缩距成熟库 ~1.6s 的步耗时缺口。
>
> 决策来源：全链 GPU 化 + 混合加速后加速比仍小；实测瓶颈在 CPU 侧。结论分【已核实】（file:line 实读）与【待验证】两类。
>
> **实施状态**：P0 ✅ → P1-A ✅ → P1-B ✅ → P2-A ✅ → P2-D ✅ → P2-E ✅ → P3-A ✅ → P3-B ✅（均四轮质量闭环）；全部八刀完成，最终全量质量轮验收 **PASS**（ctest 18/18 全绿、全量构建预存失败面 65 目标全为预存/环境/并发·本任务引入=0、OFF 轨四刀位级证据链完整），任务完成**待提交**；接续见 `2026-10-21-cpu-mixed-precision-handoff-r2.md`（取代第一份 handoff）。基线改锚 `2026-10-20-cpu-hotpath-rebaseline.md` + P1-A 后 M2 数字；**AVX512-FP16 本机=0（假阳性已全链更正，见 R2 §2.3）**。

### 用户裁定（2026-10-20，不得推翻）

1. **CPU 侧混合精度开关与库内既有开关一致**：一律跟随 `TrainConfig::autocast`（含 loss_scale_*），**不新增** `cpu_fp16_*` / `cpu_mt_*` 等平行配置面；`autocast=0` 时 CPU 新路径位级保旧（C1）。
2. Phase 0 后顺序执行后续阶段；开发手册更新压进每轮质量门。

### Phase 0 基线结论（唯一改前锚，细节见 rebaseline md）

| 观测 | 值 | 方案影响 |
|---|---|---|
| `bwd_cpu_compute` | **键零执行**（R4/R7 GPU multi 全命中，回退台账 0） | P5「49%Σ」论断失效；P1-C **不做** |
| `bwd_old_channel` A/B | **871 / 1312 ms/步**（16.9% / 20.5%Σ） | **Phase 1-P1-A 主攻锚** |
| `cpu_taa_loss` / `opt_step` | ≤2.7% / ≤0.2%Σ | P2-B / P2-C / P3-C **降级** |
| AVX512-FP16 | ~~本机生效=1（xcr0 zmm）~~ **本机生效=0**（【2026-10-21 更正】CPUID.7.0 EDX.23=0 + VFMADD231PH #UD 实测；原=1 系探针读 EBX.23=OSPKE 位误读） | ~~P2-E 可走 `_mm512_madd_ph`~~ P2-E 走 §5.5「不支持」分支：F16C/vcvtph2ps 流式转换 + fp32 FMA（本机唯一合法分支，P2-E 实际实现形态） |

---

## 0. 硬约束总表

| # | 约束 | 依据 |
|---|---|---|
| C1 | `TrainConfig::autocast=0`（缺省）与现状 **位级一致**；一切 CPU 侧新路径必须分支隔离 | 既有 C1 铁律；`denom_scope=sample` 缺省先例 |
| C1b | **CPU 混合精度开关 = 既有 `autocast`**，不另设平行开关 | 用户裁定 2026-10-20 |
| C2 | loss / assigner / ciou / dfl **保持 CPU fp32**，不进 fp16 | 官方 `loss.py:45` `autocast(enabled=False)`；方案 §7.1 既有裁定 |
| C3 | 主权重 / 优化器状态（Adam m/v、SGD velocity）**保持 fp32** | 梯度裁剪阈值语义、数值稳定；与 GPU 侧同款 |
| C4 | BN 统计 / 归约累加器 fp32（CPU 侧若引入 half 存储同规则） | 既有 C4；`eps=1e-5` 落 half 非规格区 |
| C5 | RHI 公有接口不动；精度语义仍归 AI 层 | 既有 C7 |
| C6 | CQGLW_TAA 状态机（ema / last_neg_max_ / q_ema）**随 assign 顺序推进**——任何并行化不得改变「每样本每步恰 1 次 assign」与样本序 | `2026-10-06` ADR；`assign_invoke_count` 探针在盯 |
| C7 | 分段计时键 `bwd_cpu_compute` / `cpu_taa_loss` / `opt_step` 等口径不挪位；新增键纯增量 | R9/T4 归因纪律 |
| C8 | 性能 A/B **同 exe 同构建**；与 3.9→4.2 跨 exe 取证隔离 | 既有 R5 |
| C9 | 本机 batch=20 DX12 必现 `DXGI_ERROR_DEVICE_REMOVED`；性能实验从 batch=8 起步 | P5 实测 |

---

## 1. 背景与问题定位

### 1.1 已完成资产（不得重做）

| 资产 | 状态 | 关键数字 |
|---|---|---|
| GPU 路线 A（存储 fp16 + fp32 计算） | P0–P4 验收 | 显存 −49.7%、批内 IO −49.3%、步耗时 −1.0% |
| GPU 路线 B（原生 half 乘 + float 累加） | P6 R1–R3 质量门 PASS | 三臂 B vs A 步耗时 **−7.6%**；branch_bwd −21.3% |
| detect_head 反向 GPU 化 | R7 三阶段 + R4 trainer 多输出接线 | 消灭 `bwd_cpu_multi_detect_head` 大头 |
| 分段仪器 | 18 键 + `bwd_cpu_multi_*` 动态桶 | P5 `p5_perf_ab_dx12.md` |
| 线程池 | `runtime::thread_pool` 单例 | detect_head 6 链并行已用 |

### 1.2 缺口与归因（P5 + P6 实测）

- 成熟库同场景基准 **~1.6s**；当前 ON 轨 **~9.0s**（P5 batch=8；P6-B 再 −7.6% 后估 ~8.3s）⇒ 缺口 **~6.7s**。
- P5 分项（ms/步，batch=8，窗 6..25 中位，ON 轨）：

| 键 | ON 值 | 占比（Σ≈11.0s） | 性质 |
|---|---|---|---|
| **bwd_cpu_compute** | **5415** | **~49%** | CPU 反向残余（见 §1.3） |
| close_drain | 1584 | ~14% | GPU 批尾等待（T5 已收窄，残余=真实 GPU 时间） |
| bwd_old_channel | 1179 | ~11% | 旧通道 run_gpu_backward（下载回 CPU 再合并） |
| fwd_overhead | 736 | ~7% | 前向编排/拆批 |
| compute_batch | 889 | ~8% | GPU 前/反向批执行 |
| bwd_gpu_core | 464 | ~4% | GPU 常驻反向录制与提交 |
| 其余（prologue_upload / terminal_dl / opt_step / cpu_taa_loss 等） | ~1.7s | ~15% | 见 §2 分表 |

- **结论**：GPU 常驻链已把「能上 GPU 的」大部分上去了；剩余大头是 **CPU 上仍然真实执行的计算**（反向残余 + loss/TAA + optimizer）与 **串行流水线**（CPU 段与 GPU 段互等）。

### 1.3 `bwd_cpu_compute` 拆解（改前必须先重测）

【已核实】该键 = 反向循环内 `!gpu_multi_done` 分支：`op->backward_multi` + `bwd_cpu_merge`（`dag_trainer.cpp:1663-1716`）。R7 后 detect_head 主路径应走 `bwd_gpu_multi`，但：

1. GPU 多输出失败时仍回退 CPU `backward_multi`（含 6 链并行）；
2. **Concat / ElementwiseAdd 等多输入算子**若 `backward_gpu_multi_tensor` 未全量命中，仍落 CPU；
3. **单输入算子**在 GPU 常驻路径失败后经 `bwd_old_channel`（`run_gpu_backward` 下载 + CPU 合并）——P5 显示该键 **+41%**（835→1179），是 ON 轨**变慢**项；
4. `bwd_cpu_merge` 的 `get_as_cpu().add()` 对大张量是真拷贝+加。

**本方案 Phase 0 强制要求**：在 R7 合入后的 HEAD 上重跑分段 A/B，拿到 **改后** 的 `bwd_cpu_compute` / `bwd_old_channel` / `cpu_taa_loss` / `opt_step` 四键真值，再决定 Phase 2/3 的投入配比。P5 数字是 R7 前快照，**不得直接当改后基线**。

### 1.4 仍纯 CPU 且值得动的计算面

| 段 | 位置 | 现状 | 为何值得动 |
|---|---|---|---|
| YOLOv8 loss + TAA assigner | `dag_trainer.cpp:1905-2033` `cpu_taa_loss` | 逐样本串行 compute→gradient；无 SIMD、无池 | 批内样本 **互相独立**（C2 不动数学）；样本级并行是纯赚 |
| Optimizer step | `optimizer.cpp:70+` `opt_step` | 逐参数标量循环（`:95/:103/:119/:132`） | 元素级独立；可分块 + 线程池 + SIMD |
| CPU 反向 GEMM | `core/gemm.h` | **单线程** SIMD（AVX-512/AVX2/SSE） | 反向 dX/dW/dB 的 K 维大循环；可按行块并行 |
| CPU 反向激活/BN/pool | 各算子 `backward` | 标量或单线程 | 与 GPU 同结构的逐点/窗口；可 half 存储 + fp32 累加 |
| 旧通道 run_gpu_backward | `dag_trainer.cpp:1430-1510` | GPU 算完 **下载** 再 CPU 合并 | 结构性浪费——应消灭或改写回 GPU 常驻 |
| 梯度合并 `Tensor::add` | `bwd_cpu_merge` / old channel | 整张量深拷贝加 | 可 in-place / 并行 |

---

## 2. 总体架构

### 2.1 三层策略（按 ROI 排序，可并行施工但建议序）

```
┌─────────────────────────────────────────────────────────────────┐
│ Phase 0  重测归因（只读）——钉死改后四键真值与回退台账            │
└──────────────────────────────┬──────────────────────────────────┘
                               ▼
┌─────────────────────────────────────────────────────────────────┐
│ Phase 1  消灭结构性浪费（旧通道收口 + merge 去深拷贝）            │
│   · 不改数学、不改精度——纯接线/内存布局                          │
│   · 预期：bwd_old_channel → ~0；bwd_cpu_compute 残差收窄         │
└──────────────────────────────┬──────────────────────────────────┘
                               ▼
┌─────────────────────────────────────────────────────────────────┐
│ Phase 2  CPU 反向段并行化 + 混合精度（存储 half / 累加 fp32）     │
│   · gemm 行块并行；detect_head 链并行保持                        │
│   · 反向激活/梯度缓冲 half 存储 + F16C 转换；GEMM 操作数 half     │
│   · autocast=0 位级保旧（新内核仅 ON 轨路由）                    │
└──────────────────────────────┬──────────────────────────────────┘
                               ▼
┌─────────────────────────────────────────────────────────────────┐
│ Phase 3  批间流水重叠                                            │
│   · 前向 N+1 与 反向 N / loss N+1 的双缓冲窗口                   │
│   · 终端下载与 TAA 样本级流水；opt_step 与下批 Prologue 重叠     │
└─────────────────────────────────────────────────────────────────┘
```

### 2.2 精度策略表（CPU 扩展，autocast=1 时）

| 张量/段 | OFF（缺省） | ON | 备注 |
|---|---|---|---|
| loss 输入（终端 logits 下载） | fp32 | **fp32**（GPU 侧已转换收口②） | C2 |
| loss 输出梯度 grad_all | fp32 | **fp32**（×S 后才上传） | C2；官方同款 |
| TAA 中间（IoU / soft / w_geo） | fp32 | **fp32** | C2；几何量对 half 舍入敏感 |
| CPU 反向激活缓存（cached_input_ / cached_col_ / x_hat…） | fp32 | **fp16 存储**（回退时 F16C 解包→fp32 计算；或 half 乘 fp32 累加） | 新增主收益点 |
| CPU 反向 dy / dX | fp32 | **fp16 存储**（loss scale 抬升后） | 与 GPU 侧 Prologue 语义对齐 |
| CPU 反向 dW/dB 累加 | fp32 | **fp32** | 量小；保 optimizer 语义 |
| GEMM A/B 操作数（ON 轨 CPU 路径） | fp32 | **half**（F16C 载入 / AVX512-FP16 或 F16C+乘加） | 累加器 **必须 float**（C4） |
| Optimizer 权重/状态/梯度 | fp32 | **fp32** | C3 |
| BN CPU 反向统计 | fp32 | **fp32** | C4 |

> 设计要点：CPU 侧 **不是**「全链 half」，而是与 GPU 路线 A/B 同构的「**存储 half + 计算可选 fp32/half 乘**」；loss/optimizer 边界外仍是 fp32 世界。

### 2.3 流水窗口示意（Phase 3 目标形态）

```
批 N:     [Fwd_GPU][term_dl][TAA/loss][Bwd_GPU|Bwd_CPU][Epilogue][Opt]
批 N+1:                  [stack/load]              [Fwd_GPU 与 Opt 重叠·权重双缓冲]
时间 ──────────────────────────────────────────────────────────────►
```

依赖约束：
- Fwd(N+1) 必须读 **Opt(N) 后的权重** ⇒ 需要权重双缓冲或「Opt 早半拍 + Prologue 延后」；
- TAA(N+1) 必须读 Fwd(N+1) 终端输出 ⇒ 不能超前于 Fwd(N+1)；
- CQGLW 状态跨 batch 连续 ⇒ **样本可并行、批间 assign 序不可乱**（C6）。

---

## 3. Phase 0 · 重测归因（强制首件，只读）

### 3.1 目的

P5/P6 数字是 R7 前或早期 HEAD；detect_head GPU 反向、R-Geo、异步推理等并行改动已落地。**不重测就优化 = 盲打**。

### 3.2 动作

1. 同一 exe、同构建、batch=8、DX12、apple 数据、seed=42、epochs=1、窗 6..25、reps≥2，跑 **OFF / ON(B)** 两臂（复用 `test_fp16_perf_ab` 协议或等价探针）。
2. 读 18 键 + `bwd_cpu_multi_*` 动态桶 + `note_gpu_fallback` 台账：
   - 四键真值：`bwd_cpu_compute`、`bwd_old_channel`、`cpu_taa_loss`、`opt_step`；
   - 回退率：GPU 常驻单输入失败次数 / GPU 多输出失败次数 / `sync_cpu_backward_cache` 失败次数。
3. 产出一页 `cpu_hotpath_rebaseline.md`（docs/compose/plans/），作为 Phase 1–3 的唯一改前基线。

### 3.3 分支判据

| 观测 | 后续主攻 |
|---|---|
| `bwd_old_channel` 仍 >15% Σ | Phase 1 优先（旧通道收口） |
| `bwd_cpu_compute` 残差仍大且回退率高 | Phase 1 补「为什么 GPU 路径没接住」 |
| 四键均衡且 Σ 仍 ~8s | Phase 2/3 并重 |
| `cpu_taa_loss` >20% Σ | Phase 2 样本级并行提前 |

---

## 4. Phase 1 · 消灭结构性浪费（不改数学）

### 4.1 P1-A · 旧通道 `run_gpu_backward` 收口

【已核实】`dag_trainer.cpp:1430-1510`：单输入算子 GPU 常驻路径失败后走 `run_gpu_backward`——**GPU 算 dX → 下载 CPU → `get_as_cpu(upstream).add()` → store**。P5 ON 轨该段 +41%。

**方案**：

1. **根因台账**：Phase 0 的 `note_gpu_fallback` 按算子类型聚合，找出旧通道主客。
2. **结构性改法**（二选一，按台账）：
   - **优先**：让失败点回到 GPU 常驻路径修守卫/dtype 对齐，而不是下载；
   - **兜底**：旧通道成功后 **不再 add 到 CPU**，改为 `store_gpu_authoritative`（已有 lambda `:1073-1077`）保持梯度不出 GPU；仅当上游必须在 CPU（多输入已写 CPU）才合并。
3. 删除路径上多余 `get_as_cpu` 拷贝（`:1449` 的 `add` 产生新张量——可改为 in-place `add_inplace` 若 Tensor 已有，否则并行 add）。

**门**：OFF 轨全绿；ON 轨 `bwd_old_channel` 相对 Phase 0 基线 **≥−50%**；`bwd_gpu_core` 不回归（避免把负载挪错桶）。

### 4.2 P1-B · `bwd_cpu_merge` / Tensor::add 去深拷贝

【已核实】`:1696` `get_as_cpu(upstream).add(part)`：若 upstream 已在 CPU map，`get_as_cpu` 返回拷贝（或引用语义下仍可能深拷贝——以 `TensorRouter::get_as_cpu` 实读为准），`add` 再分配。

**方案**：

1. 为 `Tensor` 增加 `add_inplace(const Tensor&)`（形状守卫 + 对齐循环）；merge 点改为：
   - upstream 已存在 → in-place；
   - 不存在 → move store（已是 `:1707` 形态）。
2. 大张量 add 可选线程池按行块并行（与 Phase 2 gemm 并行共用工具）。

**门**：位级与旧 `add` 一致（同序累加）；`bwd_cpu_merge` 峰值内存观测下降。

### 4.3 P1-C · （若台账显示）Concat/ElementwiseAdd GPU 多输出补齐

【已核实】两者已有 `backward_gpu_multi_tensor`（`concat_operator.cpp:249`、`elementwise_add_operator.cpp:102`）。若 Phase 0 台账显示仍大量落 CPU：

- 审 dtype 守卫（ON 轨 half 与 fp32 混挂导致 `unavailable`）——**最常见根因**：drain 预传用 `active_dtype()`，消费方锚用 `backward_anchor_dtype()`，不一致即回退（`dag_trainer.cpp:1116-1118` 注释已写明）。
- 修法：drain 上传前读目标算子 anchor dtype，对齐上传 dtype。

**门**：对应 `bwd_cpu_multi_concat` / `_elementwise_add` 桶接近 0。

---

## 5. Phase 2 · CPU 反向段并行 + 混合精度

### 5.1 P2-A · GEMM 行块并行（ON/OFF 共用加速，ON 优先受益）

【已核实】`core/gemm.h` 头注「单线程」；detect_head 已示范「链间并行、链内 GEMM 仍单线程」。

**方案**：

1. 新增 `gemm_avx512_mt` / `gemm_avx2_mt`：按 **M 行块** 切分（块 ≥ 微核 M 的整数倍），`thread::get_pool().submit` + `task_token::get` 屏障。
2. 路由：`CPUDispatch` 增加 `set_gemm_mt(bool)` 或按矩阵 M×N×K 阈值自动（如 M*N*K > 64³ 才并行，避免小矩阵池开销）。
3. **位级**：并行只改「何时算」，每行点积顺序与单线程版逐 token 相同 ⇒ 与现 AVX 内核位级一致（detect_head T4-R1 同款论证）。
4. 注意与 detect_head 6 链并行的**嵌套**：链任务内再提交 GEMM 任务会过载。采用：
   - 链并行时链内 GEMM **强制单线程**（thread_local「已在池任务中」标志，同 `t_dh_in_chain` 模式）；
   - 或链并行时整网反向用「粗粒度算子并行 + 细粒度 GEMM 串行」二选一，Phase 0 后用实验定。

**门**：`test_gpu_cpu_benchmark` CPU 臂与旧 GEMM 位级 max_diff=0；detect_head branch_bwd 不回归。

### 5.2 P2-B · Optimizer 分块并行 + SIMD

【已核实】`optimizer.cpp` 纯标量循环。

**方案**：

1. `step()` 内对每个 `Parameter` 的 n 元素按 `hw_threads` 分块，池并行更新（Adam/SGD/AdamW 三分支同构）。
2. 热点循环改 AVX2/AVX-512（m/v 更新、weight_decay、裁剪扫描）；`compute_clip_scale_` 的范数归约用分块局部和 + 树归约。
3. **语义**：浮点加法顺序改变 ⇒ 与单线程 **非位级一致**；ON 轨容差吸收（与 GPU 异构同型），OFF 轨若也启用并行则需用户裁决「optimizer 并行是否允许进缺省」——**建议：缺省仍串行，`TrainConfig` 或内部阈值仅大参数量时并行**，小模型测试位级不破。

**门**：收敛曲线与串行臂相对偏差进 e2e 带状闸（复用 §9.2⑤ ε 体系或单列）；`opt_step` 键实测下降。

### 5.3 P2-C · TAA/loss **样本级**并行（严格保持 C2/C6）

【已核实】批内循环 `for s in 0..nb`：compute + gradient 顺序执行；CQGLW 状态在 `Yolov8Loss` 实例内跨样本推进。

**关键设计**（C6）：

- **错误方案**：多线程同时 `loss_fn_->compute` —— 破坏 ema/q_ema 顺序。
- **正确方案**：
  1. **pass 结构 already 支持 batch denom**（two_pass）：pass1 compute 与 pass2 gradient 之间的样本计算量大，但 assign 必须串行。
  2. 可并行的是 **单样本 gradient 内** 的 anchor 级循环（若实现为 O(anchors) 串行），以及 **ciou/dfl 纯函数**（无状态）——需实读 `yolov8_loss.cpp` 热点后再切。
  3. **更稳的并行**：样本级 **数据准备**（pred 切片 `std::copy`、target 取指）与 **isfinite 清洗/×1/nb** 循环（`:1973-1980`）可并行；assign 本身仍串行。
  4. 若实测 assign 非主导：把并行预算投给清洗/切片即可，**不碰** loss 数学。

**门**：`test_assigner_multigt_dose` 15 例、targeted 54 例、FNV/hex OFF 轨零变化；`assign_invoke_count` 差分断言仍成立。

### 5.4 P2-D · CPU 反向 half 存储 + F16C（ON 轨专用）

**动机**：GPU 侧已 half 驻留；CPU 回退/残余路径仍是 fp32 大缓冲，带宽与 cache 压力大。

**方案**：

1. **转换工具已有**：`core/fp16.h` 单源 RNE（`float_to_half_bits` / packed 2×16）。CPU 侧优先用 **F16C**（`_mm_cvtps_ph` / `_mm_cvtph_ps`）加速批量转换，位级与 `fp16.h` RNE 对齐需单测钉死；不一致则回退 `fp16.h`（正确性优先）。
2. **落点**（与 GPU 收口对称）：
   - CPU 反向缓存填充点：`sync_cpu_backward_cache_from_gpu` 下载后 **可选** 转 half 存（ON 轨）；
   - 反向读取点：算子 `backward` 入口 unpack→float 计算（路线 A 同构），或 GEMM 直接 half 操作数（路线 B 同构，需 AVX512-FP16 / F16C+乘）。
3. **范围裁剪（建议首刀）**：
   - **只做** `Conv2dOperator::backward` 的 `cached_input_` / `cached_col_` / `dy` 存储 half（最大内存）；
   - dW 累加、BN、optimizer 不动（C3/C4）。
4. **路由**：`precision_scope` 已有 `fp16_storage_`（GPU 语义）——CPU 消费同一开关；`autocast=0` 短路。

**门**：OFF 轨位级零变化；ON 轨 CPU 反向 vs fp32 参考对拍进 half-eps 包络（紧容差、逐超限归因）；与 GPU 反向路径对拍不回归。

### 5.5 P2-E · （条件）AVX512-FP16 原生 half 乘

【待验证】目标机 Ryzen 9 9955HX（Zen5）是否暴露 AVX512-FP16。Phase 0 加一条 CPUID 探针打印。

- 支持 ⇒ GEMM 内核加 `_mm512_madd_ph` 路线（half 乘 fp32 累加），吞吐再上台阶；
- 不支持 ⇒ 停在 F16C 转换 + fp32 AVX-512 乘加（路线 A CPU 版），如实预期。

> **【2026-10-21 更正 · 验证结果】本机实际走「不支持」分支**：CPUID.7.0
> `EDX=0x00000110 ⇒ AVX512_FP16(EDX.23)=0`，且 `_mm512_fmadd_ph`（VFMADD231PH）
> 执行实测 0xC000001D 非法指令；工具链（MSVC 14.44/14.51）亦无 `_mm512_madd_ph`
> intrinsic（C3861）——硬件+工具链双阻断。故 **P2-E 实际实现 = 第二分支**
> 「F16C/vcvtph2ps 流式转换 + fp32 AVX-512 FMA」，为本机唯一合法分支。
> （注：Phase 0 探针曾打印 avx512_fp16=1，系探针位误读——读了 leaf7 EBX.23=OSPKE，
>  正确位在 EDX.23；详见 rebaseline §6 更正注与 `cpu_fp16_probe.cpp` 修正。）

---

## 6. Phase 3 · 批间流水重叠

### 6.1 P3-A · 数据预取与 stack 重叠（低风险先做）

【已核实】`stack_batch_inputs`（`:1766+`）在批循环内同步拷贝堆叠。

**方案**：双缓冲——工作线程在批 N 计算期间预取/解码/堆叠批 N+1 到影子 `Batch`；主循环 swap。需：

- Dataset 读取线程安全（实读 dataset 实现；NDJSON 顺序读可预读）；
- seed/顺序确定性：预取不得改变样本序（按 index 预取）。

**门**：同 seed 轨迹与串行加载位级一致（输入张量逐元素）；`batch_cpu_misc` / 数据等待段下降。

### 6.2 P3-B · 终端下载与 TAA 前半重叠

【已核实】终端 `get_as_cpu`（`:1879`）后才进 `cpu_taa_loss`；下载是阻塞拷贝。

**方案**：

1. 下载完成后立即把 **样本 0** 的 compute/gradient 发起（不等全部清洗）；
2. 或：终端缓冲 double-buffer——批 N 的 loss 与批 N−1 的… 不适用（权重依赖）；**批内**流水更现实：
   - 主线程：s=0 compute；
   - 池：s=1..nb-1 的 pred 切片 copy + isfinite 预清洗（无状态）；
   - assign 仍主线程串行消费已清洗切片。

**门**：C6 探针；`cpu_taa_loss` 下降；e2e 三闸不破。

### 6.3 P3-C · Opt 与下批 Fwd 重叠（权重双缓冲）

**方案**（较重，建议 Phase 3 末）：

1. `Parameter` 增加可选「更新中」影子缓冲：`step()` 写影子 → 完成后 atomic 发布指针；
2. `ensure_params_on_gpu` / Fwd Prologue 读发布后的指针；
3. Fwd(N+1) 与 Opt(N) 在无锁读发布指针的前提下重叠——**仅当** Opt 已写完该参数且 Fwd 尚未 warm；
4. 简化版：**只重叠「无关参数子集」**（按拓扑前段先更新先上传）——收益有限但风险低。

**风险**：version++ 时机、探针、导出路径。建议先实测 `opt_step` 占比再决定是否值得；若 Phase 2 后 opt_step <5% Σ，本项降级不做。

### 6.4 P3-D · GPU close_drain 与 CPU 段重叠（结构上已部分成立）

【已核实】拆批点已把 GPU 等待隔离进 `close_drain`；CPU 段在关批窗口执行。Phase 3 重点是 **减少不必要拆批**（N3/R6 已做一轮）而非再叠异步——批内禁 IO 约束（C2）不得破坏。

---

## 7. 配置面（用户裁定：CPU 精度开关 = 既有 `autocast`，零新增精度键）

| 字段 | 位置 | 缺省 | 语义 |
|---|---|---|---|
| （复用）`autocast` | `TrainConfig` | false | **唯一精度总开关**；CPU half 存储 / F16C / AVX512-FP16 路径仅 ON 轨激活 |
| （复用）`loss_scale_init` / `loss_scale_growth_interval` | `TrainConfig` | 0 | 不变；CPU 反向上传前 ×S 与 GPU 同链 |

> **明确不做**：`cpu_fp16_backward_cache`、`cpu_mt_gemm`、`cpu_mt_optimizer`、`prefetch_batches` 等平行配置键——精度一律 `autocast` 门控；并行/预取若落地，用内部启发式（矩阵规模阈值）或 `RHI_*` 同款 env 只作故障回退，不进 `TrainConfig` 公共面。
>
> 分层原则不变：**不进** NetworkConfig / loss 白名单；`autocast=0` 位级保旧（C1/C1b）。

---

## 8. 分阶段实施路线图

| 阶段 | 内容 | 主要改动面 | 测试门 | 真机 | P0 后状态 |
|---|---|---|---|---|---|
| **P0** | 重测四键 + 回退台账 + CPUID | 探针 / rebaseline | 基线 md | 必须 | ✅ 完成（PASS-with-fixes） |
| **P1-A** | 旧通道收口 / 梯度不出 GPU | `dag_trainer.cpp` 反向循环 | OFF 全绿；old_channel A 轨 ≥−50%（锚 871ms） | 必须 | **当前主攻** |
| **P1-B** | merge in-place | `tensor` + merge 点 | 位级；内存 | 可 CPU | 顺序执行 |
| **P1-C** | multi 失败根因（dtype 对齐） | drain 上传 dtype | multi 桶→0 | — | **不做**（回退台账 0） |
| **P2-A** | GEMM 行块并行 | `core/gemm.*` + CPUDispatch | 位级对拍 | 可 CPU | 顺序执行 |
| **P2-B** | optimizer 并行+SIMD | `optimizer.*` | 收敛带状 | — | **降级**（opt_step≤0.2%Σ） |
| **P2-C** | TAA 无状态段并行 | `dag_trainer` loss 环 | assigner 全套 | — | **降级**（cpu_taa_loss≤2.7%Σ） |
| **P2-D** | CPU 反向 half 缓存 | conv2d CPU 反向 + sync | ON 容差包络；**门控=autocast** | 必须 | 顺序执行（P1 后） |
| **P2-E** | AVX512-FP16 GEMM | gemm 内核 | 对拍+吞吐；**门控=autocast** | 可 CPU | 顺序执行（~~探针已过~~ **【2026-10-21 更正】探针误报 avx512_fp16=1（EBX.23 位误读）；实测硬件无 AVX512-FP16，实际按 §5.5「不支持」分支实现 F16C/vcvtph2ps+fp32 FMA**） |
| **P3-A** | 批预取双缓冲 | dataset + 批循环 | 输入位级 | 必须 | 顺序执行 |
| **P3-B** | 批内 TAA 前半流水 | loss 环 | C6 + 三闸 | 必须 | 顺序执行（收益待 P1 后复测） |
| **P3-C** | Opt/Fwd 重叠（条件） | parameter 发布 | 收敛+时序 | — | **降级不做**（opt_step≤0.2%Σ） |

**交付切片（顺序执行，用户已授权）**：

1. ~~切片 S0 = P0~~ ✅
2. 切片 S1 = P1-A + P1-B（结构清理；P1-C 除名）
3. 切片 S2 = P2-A（GEMM 并行，精度不动）
4. 切片 S3 = P2-D + P2-E（CPU 混合精度，**仅 autocast=1**）
5. 切片 S4 = P3-A + P3-B（流水）
6. ~~切片 S5 = P3-C~~ 除名（降级）

---

## 9. 回归与验收

### 9.1 OFF 轨（autocast=0）——现有一切原样

- hex / FNV / 10 套件 241+ 用例 / e2e 地板：**零变化**（C1）。
- 新并行开关缺省关时，CPU 反向与 optimizer 位级不变。

### 9.2 ON 轨

| 层 | 内容 |
|---|---|
| ① 转换 | F16C vs `fp16.h` 位级一致（或声明差异并单源化） |
| ② CPU 反向 half | vs fp32 参考 half-eps 包络，逐超限归因 |
| ③ 并行 GEMM | vs 串行位级 max_diff=0 |
| ④ optimizer 并行 | vs 串行进带状容差；或缺省关 |
| ⑤ e2e 三闸 | 复用/扩展 ε₁ ε₂ mAP |
| ⑥ 性能 | 同 exe 同构建；四键 + Σ；对照 Phase 0 基线与 1.6s |

### 9.3 预期管理（写死，不得推翻）

- Phase 1 结构清理：目标 **Σ −15~30%**（视 old_channel 占比）。
- Phase 2 并行+CPU half：在 Phase 1 后基数上再 **Σ −20~40%**（视 `bwd_cpu_compute`+`opt_step`+`cpu_taa_loss` 占比）。
- Phase 3 流水：再 **Σ −10~25%**（取决于重叠窗口是否吃满 GPU/CPU 互等）。
- **不承诺**直接到 1.6s——成熟库差距还含库级 GEMM/融合/数据管线多年打磨；本方案目标是「把 CPU 侧可砍的串行与带宽砍掉，使 GPU 混合精度收益不再被 CPU 掩没」。
- 若 Phase 0 后发现 `close_drain`+`compute_batch` 已 >50% Σ，则瓶颈回到 GPU 算力/提交，本方案应收缩并转回 GPU 侧（如实报告，不硬做）。

---

## 10. 风险与开放问题

| # | 风险/问题 | 处置 |
|---|---|---|
| R1 | P5 四键在 R7 后已漂移 | Phase 0 强制重测 |
| R2 | GEMM 并行与 detect_head 链并行嵌套过载 | thread_local 降级；实验定策略 |
| R3 | optimizer 并行破坏 OFF 位级 | 缺省关；或仅大参数量阈值 |
| R4 | CQGLW 状态被并行破坏 | C6；只并行无状态段；探针 |
| R5 | CPU half 与 GPU half 舍入路径不同 | ON 轨容差；不追求跨设备位级 |
| R6 | 权重双缓冲引入发布时序 bug | P3-C 条件启动；版本号断言 |
| R7 | batch=20 DX12 DEVICE_REMOVED | 性能臂固定 batch=8；崩溃另案 |
| R8 | F16C 与 `fp16.h` RNE 不一致 | 单测钉死；不一致则弃 F16C |
| R9 | 线程池×日志析构 0xC0000005 挂账 | 已知；池并行测试按既有口径判读 |

---

## 11. 关键文件索引（全部实读或 P5/P6 文档锚定）

| 主题 | 位置 |
|---|---|
| 反向循环 / 旧通道 / multi / merge | `src/.../training/dag_trainer.cpp:932-1764` |
| 终端下载 + TAA loss 环 | `dag_trainer.cpp:1867-2104` |
| stack_batch | `dag_trainer.cpp:1766+` |
| TrainConfig 精度字段 | `include/.../training/dag_trainer.h:62-66` |
| Optimizer 标量循环 | `src/.../training/optimizer.cpp:95+` |
| GEMM 单线程声明 + 入口 | `include/.../core/gemm.h:1-16, :707-737` |
| CPU 派发 | `include/.../core/cpu_dispatch.h` |
| fp16 单源 | `include/.../core/fp16.h` |
| 线程池 | `include/runtime/thread_pool.hpp` |
| detect_head 链并行 | `src/.../operators/detect_head_operator.cpp:742-810` |
| GPU 方案书（母方案） | `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md` |
| P5 性能原始数 | `build/tests/Release/neural_network/p5_perf_ab_dx12.md`（以盘为准） |
| P5 交接（协议/红线） | `docs/compose/plans/2026-10-17-fp16-p5-handoff-prompt-round2.md` |

---

## 12. 术语

- **旧通道**：`run_gpu_backward` 路径——GPU 算完 dX 下载回 CPU 再与上游合并（非 GPU 常驻）。
- **GPU 常驻反向**：`backward_gpu_tensor` / `backward_gpu_multi_tensor`，梯度不出 GPU。
- **F16C**：x86 `vcvtps2ph`/`vcvtph2ps` 指令族；CPU 侧 half↔float 快速转换。
- **AVX512-FP16**：Zen4/5 可选扩展，half 乘加原生；以 CPUID 探针为准。
- **样本级并行**：批内 loss/清洗按样本切到线程池；**assign 状态机仍串行**。
- **权重双缓冲**：Opt 写影子、发布后 Fwd 读，使 Opt(N) 与 Fwd(N+1) 重叠。
- **四键**：`bwd_cpu_compute` / `bwd_old_channel` / `cpu_taa_loss` / `opt_step`——CPU 侧改前基线核心观测面。
