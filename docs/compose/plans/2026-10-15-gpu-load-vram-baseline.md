# GPU 负载与显存优化 · T1 基线记录

日期：2026-10-15。基线提交：`e5aae40a`（checkpoint，含用户并行 fp16/文档重组改动）。
目的：为「GPU 负载不均衡」与「显存占用」两份审查报告的优化项（任务 T2–T12）建立可对比的优化前基线。

## 环境与工况

- 机器：AMD Ryzen 9 9955HX（16C/32T），GL 后端显存总 8151MB，DX12 后端 7130MB。
- 工况 A（墙钟/fence/拆批）：`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12`，真实单图检测数据集（123.ndjson，1 图），YOLOV8N 预设，bs=1，img 640，lr 0.01 + warmup3 + cosine，seed 42，30 轮 GPU 训练 + 30 轮推理。
- 工况 B（显存/池）：新增 `test_vram_pool_baseline`（同工况参数，GPU 单端，无 CPU 对照臂），经 `TrainConfig::on_epoch_end` 钩子逐 epoch 采样。
- 原始日志（本地，未入库）：`build/_baseline_bench_gl.txt`、`build/_baseline_bench_dx12.txt`、`build/_baseline_vram_gl.txt`、`build/_baseline_vram_dx12.txt`。

## 墙钟与分段（工况 A，30 轮 GPU 训练）

| 指标 | OpenGL | DX12 |
|---|---|---|
| GPU 总墙钟 | 59,527 ms | 68,226 ms |
| prologue_upload | 897 ms | 537 ms |
| compute_batch | 8,782 ms | 10,853 ms |
| close_drain | **9,557 ms** | **9,668 ms** |
| terminal_dl | 188 ms | 41 ms |
| grad_epilogue | 2,598 ms | 222 ms |
| cpu_taa_loss | 409 ms | 440 ms |
| opt_step | 260 ms | 238 ms |
| 分段合计 | 22,699 ms（38.1%） | 21,999 ms（32.2%） |
| 未计时段（总−分段） | **36,828 ms（61.9%）** | **46,227 ms（67.8%）** |
| fence_wait 总 / batch_tail / transfer | 368 / 368 / 0 | 3,046 / 368 / 2,678 |
| batch_split（site） | 150（全部 bwd_grad_in） | 150（全部 bwd_grad_in） |
| weight_reupload | 3,600 次 / 361,947,240 B | 同左 |
| bytes_up / bytes_down | 1,102,299,240 / 1,904,100,480 | 同左 |
| dispatch / uav_barrier | 19,920 / 21,352 | 19,920 / 21,352 |
| loss 首→末 | 28.88→**245.87（发散，见异常）** | 28.88→5.37 ✓ |

逐 epoch GPU 耗时：GL 均值 ≈1.98 s（1.5–3.1）；DX12 均值 ≈2.27 s（1.6–4.3）。
分段占比（占分段合计）：两端 close_drain 均为最大单项（GL 42.1% / DX12 44.0%），compute_batch 次之（38.7% / 49.3%）。

## 显存与池（工况 B，31 点采样 epoch=0..30）

| 指标 | OpenGL | DX12 |
|---|---|---|
| 水位 epoch=0 | 986.7 MB（12%） | 16.1 MB（0%） |
| 水位 epoch=1 | 1,536.3 MB（18%） | 755.0 MB（10%） |
| 水位 epoch=30 | 1,605.5 MB（19%） | 977.4 MB（13%） |
| 池 created | ep2 后平台 1,606 | ep2 后平台 1,606 |
| 池 pending / free（稳态） | 180 / 750 | 180 / 750 |
| 池 bytes | 无该字段（`vram=%` 结尾） | 356 MB（ep1）→ 581 MB 平台 |
| 探针分段合计（ep30 累计） | 18,172 ms（close_drain 9,742 最大） | 15,832 ms（close_drain 7,340 / compute 6,613） |
| loss 首→末 | 28.88→5.23 ✓ | 28.88→5.37 ✓ |

## 基线结论（对照审查报告假设）

1. **close_drain（关批排空）是分段墙钟最大单项**（两端 ≈42–44%），与负载报告第 2 条「批尾全同步」吻合，是 T5（批尾同步收窄）的直接靶点。
2. **未计时段占总墙钟 62–68%**（每 epoch 1.2–1.5 s）。分段计时器未覆盖的候选：epoch 内数据准备/样本 get、反向内未计时杂务、epoch 事件。属 T2/T6 探查项；若数据准备为大头则是独立廉价收益。
3. **bs=1 单图工况下池与水位在 ep2 后即进平台，无单调爬升**——显存报告第 4 条「DX12 池只进不出→占用随训练爬升」在本工况未复现（形状种类少）。高形状多样性工况（多分辨率/batch 变化）仍待 T7 上限机制保护；T7 的验收工况应包含形状多样的训练。
4. **权重每步全量重传坐实**：30 步 × ~120 算子 = 3,600 次、~345 MB/30 步（prologue_upload 为主窗口），与负载报告第 3 条一致（T3 靶点）。
5. **拆批恒定位 bwd_grad_in**（150 = 30 步 × 5），两端一致（T5 靶点明确）。
6. grad_epilogue GL 2,598 ms vs DX12 222 ms，相差 11.7 倍，GL 侧梯度读回路径值得 T3/T6 顺带核对。

## 异常与注意

- **GL benchmark 臂 loss 发散**（epoch1 即 245.8，测试断言红）而同参 DX12 与 GL 单独探针跑（工况 B GL 28.88→5.23）均正常收敛 ⇒ 发散疑似「同进程先跑 CPU 臂再跑 GPU 臂」的交叉污染或 run 间非确定性，非 GL 路径本身必现。计时数据仍可用（发散不改变段结构量级），但 T12 对比时须固定同一工况重跑。
- GL/DX12 的 `stats_summary` 字段不同构（GL 无 bytes），跨端池对比只比趋势不比绝对字段。
- 工况 B 探针日志中 GL compute_batch 累计 5,259 ms 明显低于工况 A 的 8,782 ms——两工况差异（无 CPU 臂交叉/loss 正常收敛路径）待 T12 统一工况后复核。

## T2-D 追加：未计时段归因（2026-10-15）

第 3 轮迭代归因后 remainder 从 61.9%/67.8% 收敛到 **0.1%**（GL 49ms / DX12 48ms，run 级权重初始化与批次加载）。11 个新独占口径键（登记于 `gpu_path_telemetry.h`，旧 7 键位置零移动）：

| 键 | GL ms | DX12 ms | 占原未计时 | 位置 |
|---|---|---|---|---|
| **bwd_cpu_compute** | 18,156 | 18,931 | **59.6% / 38.1%** | dag_trainer.cpp backward_multi+梯度合并 |
| bwd_old_channel | 5,210 | 9,456 | 17.1% / 19.0% | run_gpu_backward 旧通道+sync |
| fwd_overhead | 3,377 | **13,129** | 11.1% / 26.4% | forward_once 整段减嵌套 |
| bwd_gpu_core | 1,494 | 4,792 | 4.9% / 9.6% | GPU 常驻反向路径 |
| bwd_drain | 1,129 | 2,176 | 3.7% / 4.4% | N3/R6 drain 搬运 |
| 其余 6 键合计 | ~1,034 | ~1,126 | ~4% | 见 telemetry.h 头注 |

**结论**：
1. 未计时黑箱主因是 **CPU 反向计算**（`bwd_cpu_compute`，两端均 ≈18-19s/30 轮、与后端无关）——负载优化的下一靶点是 DetectHead/Concat 等 `backward_multi` CPU 核（与 T4 CPU 段并行同域）。
2. DX12 `fwd_overhead` 为 GL 的 3.9×（13.1s vs 3.4s）——DX12 命令录制/描述符构建显著贵，DX12 侧前向开销值得单独查。
3. 「区域墙钟−嵌套增量」独占计时模式可复用；禁止同键嵌套（会双计）。
4. 探针新增 `[vram-attr]` 收口行（total_run、Σ分段、remainder），此后每轮都可看归因完整度。
5. 归因旁证锚（与基线一致）：GL/DX12 last_loss=5.2340/5.3660、fence_wait_batch_tail=368、weight_reupload=3600。

归因原始日志（本地）：`build/_attr_gl.txt`、`build/_attr_dx12.txt`。
质量门：PASS（2 处登记注释 P2 已修）。

## T2-A 追加：RHI 延迟等待基建（2026-10-15）

为 T13 亚批流水与 T5 批尾收窄预留的 RHI 能力（本轮不接线训练）：

- API：`end_batch_submit_deferred()` 提交不等待返回一次性 token；`wait_deferred(token)` 阻塞并补齐池退役/描述符缓存账本。旧 `end_batch_submit` 观察者语义逐位不变。
- 双后端**真延迟**：DX12=`signal_direct_no_wait`+按 fence 值精确等待（复用 m_fence 单调计数）；GL=`glFenceSync`+`glClientWaitSync`（5s 超时；sync 创建失败才 glFinish 兜底）。重试契约两后端一致：成功才消费句柄，超时/失败保留待等项可原 token 重试。
- 测试：`tests/rhi/test_rhi_deferred_submit` 3 用例（逐字节一致/提交耗时粗证/边界表）双后端 3/3；RHI 既有回归与预存基线一致（test_rhi_dx12 4/6 HLSL X3000 预存；test_gl_command_batch 7/8 batch_release_reacquire 预存）。
- 质量门 PASS（1×P1：GL 超时误删 sync 句柄 → 修复轮已修；3×P2 全修：glFinish 补 batch_tail guard、「兑底→兜底」16 处、pending 期间单算子 retire_all 窗口契约注释）。
- 已知环境注意：机器上有并行 GPU 测试占显存（>85% 溢出模式）时 RHI 测试会假红（输出全 0），须等其退出复跑。

## T3-R0 选型探查结论（2026-10-15，只读，未动代码）

三方案裁定（详单见会话记录，代码事实均已核实 file:line）：

| 方案 | 裁定 | 本工况收益上界 |
|---|---|---|
| ① COPY 队列异步权传 | 条件可行（仅 DX12；唯一合法窗口=opt.step 内边更边传） | ≈260ms/30轮 ≈ **0.4%** |
| ② 双缓冲 GPU 权重副本 | **弃**：无重叠窗口（权重在 opt.step 完成前不存在），纯加显存，且与 T8 原地复用冲突 | 0 |
| ③ GPU 优化器整体 | 立项级，当前不值得（bwd_cpu_compute 18-19s 是其上界 5-15 倍） | GL≈5.8% / DX12≈1.2% |

**推荐路线**：
1. **R0.5（先做，廉价）**：查 GL grad_epilogue 11.7× 异常——GL 下载逐缓冲 `glFinish`（`gl_device.h:470-471`），改批量预期 GL 2598→~400ms，省 ≈3.7%。
2. R1（可选，DX12 only）：opt.step 边更边传，≈0.4%，R0.5 后仍追分才做。
3. R2（搁置）：③整体立项，待 bwd_cpu_compute（T4 域）降下来后再评估。

**明确不做**：方案②；GL 辅助线程上传；输入/权重拆窗错峰；用 deferred 提前 prologue（bwd→梯度下载→opt.step→上传是硬串行）。
**bs=20 结构差**：输入上传 ~98MB/步∝batch vs 权重恒 ~12MB/步 ⇒ 权重侧优化在 bs=20 只占 prologue 字节 ~11%，收益比例进一步缩水；输入上传双缓冲属另一议题。
**修正待查**：T2 归因的 bwd_cpu_compute（18-19s/30轮）与 GL grad_epilogue 异常（11.7× 于 DX12）均为比 T3 更大的目标——T4（CPU 反向段）优先级最高。

## T3-R0.5 落地结果（2026-10-15）

GL 多缓冲读回批量化（`include/rhi/opengl/gl_device.h` 新增 `download_buffers_from_gpu` 覆写）：

- 根因核实：GL 未覆写批量接口 ⇒ 静默退化为基类逐条循环（`rhi/device.h:246-251`），每条一次 `glMemoryBarrier+glFinish` 全卡等待；DX12 有覆写（三段式+transfer_fence，终点一次 wait）故快。
- 修法：循环前一次 barrier+glFinish，循环内仅 map/memcpy/unmap；入参校验先于全卡等待；失败语义与旧逐条一致。质量门 PASS（0 P0/P1，2 处 P2 注释/校验顺序已修）。
- 量化（工况 B 30 轮）：GL grad_epilogue **517→267ms（−48%）**；GL/DX12 比 2.15×→1.38×。loss 两后端与基线逐位一致（5.233958/5.366019）。R1（opt.step 边更边传，上界 ~0.4%）按 R0 门槛裁量后暂不实施。
- **工况 A 疑团已解**：`_baseline_bench_gl.txt` 显示 benchmark GL 臂启动前 vram 92% 进溢出模式（同进程前置 CPU 臂占显存）且 loss 发散 245.87 ⇒ 工况 A 的 grad_epilogue 2598ms 等绝对值不可与工况 B 直接比；跨工况比 GL/DX12 比值更可靠。发散根因仍挂 T12。
- **环境坑（重要）**：本机活动显示切换导致 GL ICD 漂移到 AMD iGPU（610M）——一切 GPU 墙钟对比前必须核对日志「渲染器」行；探针 exe 已设 HKCU `UserGpuPreferences` GpuPreference=2 锁定 RTX 5060（环境配置不入库）。

## T4-R0 归因结果（2026-10-16）

`bwd_cpu_compute` 按算子类型分桶（新动态键 `bwd_cpu_multi_<op>` + `bwd_cpu_merge`，独占口径嵌套）：

| 键 | GL ms | DX12 ms | 说明 |
|---|---|---|---|
| **bwd_cpu_multi_detect_head** | **15,854** | **16,503** | 占桶 99%，≈总墙钟 35-37% |
| bwd_cpu_multi_concat | 21 | 21 | 忽略 |
| bwd_cpu_merge（梯度合并循环） | 97 | 98 | 忽略（0.5%） |
| 残差 | 45 | 57 | — |

**结构结论**：只有多输入算子到达 CPU `backward_multi`（单输入全被 GPU 常驻反向/旧通道接走）；GPU 反向门 `deps==1` 使 3 输入 detect head 结构性走 CPU。preset `branch_depth=3` ⇒ detect head 反向每步 18 次 conv backward（3 尺度×2 分支×3 层）≈530ms/步。
**R1 候选（按报告序）**：① detect head 内部二次打点选路；② 6 分支链独立可并行（仅末端 per-scale 求和汇合），预估收益 40-60% 桶 ≈14-23% 总墙钟，改动最小；③ backward GPU 化上界 35-37% 但立项级。
锚点：loss 逐位一致（5.233958/5.366019）、remainder 0.1%、fence/reupload 不变；质量门 PASS（1 P2 缩进已修）。日志：`build/_t4_attr_gl.txt`、`build/_t4_attr_dx12.txt`。

## T4-R1 选路结果（2026-10-16）

detect_head 反向内部 4 阶段打点（`t4_dh_precheck/split/branch_bwd/sum`，纯观测）：

| 阶段 | GL ms | DX12 ms | 占桶 |
|---|---|---|---|
| **branch_bwd（6 链×3 conv）** | **16,642** | **16,493** | **99.5%** |
| split / sum / precheck | 80 / 合计 | 69 / 合计 | <0.5% |

**静态核验（质量门独立抽查确认）**：6 分支链完全独立（每尺度独立 BranchCompositeOperator 实例、参数梯度私有）；`core::gemm` 单线程无内部并行（外层再并行不超订阅）；汇合点仅每尺度 add + trainer merge。**R2 前提成立**。
**R2 选路**：a) 6 链线程并行（`thread::get_pool().submit_lightweight`）——现实预期 50-70% 桶 ≈ **17-24% 总墙钟**；位级等价前提=各链串行序不变、每尺度 sum 仍在双链完成后、trainer `sync_cpu_backward_cache` 预同步保持在并行区前。b) 拷贝消除类（0.5% 桶）不值得；c) 单 conv 优化缓议；d) GPU 化维持立项级。
锚点：loss 逐位一致、remainder 0.1%、fence/reupload 不变；质量门 PASS（1 P2 precheck 注记已补注释）。日志：`build/_t4r1_gl.txt`、`build/_t4r1_dx12.txt`。
**注意**：本机墙钟波动大（同代码 48.5~63s），后续对比须背靠背跑并以行为锚点（fence/reupload/池/loss）判等价；`bwd_cpu_multi_detect_head` 因 t4_dh_* 嵌套扣除已降为残差（2/4ms），勿把该键骤降当回归。

## T4-R2 落地结果（2026-10-16）

detect_head 反向 6 链线程池并行（`detect_head_operator.cpp` 单文件三段式：串行 split → `thread::get_pool().submit()`×6 + `task_token::get()` 顺序收割屏障 → 逐尺度串行 sum 原序装配）：

| 指标 | GL | DX12 |
|---|---|---|
| t4_dh_branch_bwd | 16,642→**6,565ms（−60.5%）** | 16,493→**6,629ms（−59.8%）** |
| 30 轮 avg_loss 序列 | 与 R1 **逐位全等**（→5.233958） | 逐位全等（→5.366019） |
| 总墙钟（参考，机器波动大） | 48,510→30,572ms | 46,400→31,206ms |

- 兜底（用户口径：CPU 是兜底路径必须稳）：链数≤1/池未初始化/TLS 自嵌套重入/提交失败 → 完整串行内联；异常按原序原文案上抛。**位级等价硬门**：链体逐 token 未动、sum 同序、`sync_cpu_backward_cache` 预同步位置不变——质量门以 30 轮逐位比对确认（R1→R2 全等，后续 R 系列等价验收标准手段）。
- 质量门 PASS，1×P2 → **修复轮**：`include/runtime/thread_pool.hpp` `submit`/`submit_lightweight` 扩容段 try/catch 降级（入队后不得向外抛，防 submitted 计数兜底收割漏孤儿任务致悬垂）；池测试 test_thread_pool + light 6/6、dag_trainer 9/9、detect_head 10/10 全绿。
- **原 T4「TAA 逐样本多线程」项裁定**：CQGLW 分配器状态机按样本序推进（ema/last_neg_max/q_ema），并行化破坏语义 ⇒ 维持串行不并行（cpu_taa_loss 实测仅 ~0.7s/30 轮，无可争取量）。
- **detect head 反向 GPU 化**：挂账 T16（全部预设任务完成后评估）。
- 日志：`build/_t4r2_gl.txt`、`build/_t4r2_dx12.txt`（对照 `_t4r1_*.txt`）。

## T5 归因与裁定（2026-10-16）

close_drain 拆解（工况 B 30 轮）：**等待占 95%/83%**（GL 8,690ms=8,254 等待+510 非等待−74 粒度差；DX12 5,214=4,310+978−74），150 次拆批全部 `split_bwd_grad_in` 单站点。fence ms：GL batch_tail 12,878ms（368 次）、DX12 6,822ms + transfer 339ms（0.13ms/次）。

**三项优化裁定（均不做，证据如下）**：
1. **批尾同步收窄：不值得**。`compute_shader.h:1087` 既有「R5 目标2 评估结论」+ 本轮核实：DX12 wait_for_queue 已是「Signal 当前值并只等该值」（三队列独立 fence）；GL glFinish 虽结构上全上下文但无并行无关工作。等待大头 = consume 才发射的 GPU **执行排空本身**，收窄 fence 值不减执行时间。
2. **deferred 接线挪位：收益≈0**。grad_in 读回/终端预测读/grad_epilogue 全部紧随关批、CPU 即刻消费——无「挪晚」窗口；两次等待间隔必需消费不可合一。（T2-A API 保留给 T13/T16 结构改变后重估。）
3. **拆批消除（报告第 5 条）：源不在场**。YOLOV8N/SMALL upsample 全 `nearest`（有真 GPU 核）、SPPF 门禁 P4 后恒真（`pooling_operator.cpp:833`）；非 nearest 配置仓内 0 preset 且 CPU 前向同样响亮拒绝（无静默拆批运行态）。bwd_grad_in 150 次 = 5 个 GPU→CPU 梯度边界（concat×4 + conv_1 门禁有意保持），结构必需，无廉价攒批空间。

**真大头归位**：GPU 执行排空 + GPU 在 CPU 段空闲（数据依赖串行）→ 属 T13 亚批流水 / T16 GPU 化域，非 T5 可达。
**本轮交付（仪器，长期价值）**：`rhi::fence_wait_us/ms(kind)` + `fence_wait_elapsed`（次数口径零改动，reset 一并清零）；`split_<site>` 站点耗时（刻意不入 segment_ms 保 remainder）；`[t5r0-attr]/[t5r0-fence]` 收口行；run 入口清 split 台账（P2 修复）。质量门 PASS（2 P2：跨 run 累计已修、DX12 计时含 Signal 已注释容忍）。日志：`build/_t5r1_gl.txt`、`build/_t5r1_dx12.txt`。

## T6 周期事件与摊薄（2026-10-16，R0 评估 + 四子项裁定）

**周期事件强制全开实测**（`test_epoch_event_cost`，zhizhi 10 图 8train/2val，30 轮，最终 exe 重跑日志 `build/_t6r0_rerun.txt`，P1 证据链含 ckpt_total_bytes）：

| 键 | GL ms/轮 | DX12 ms/轮 | 病灶 |
|---|---|---|---|
| epoch_ckpt_save | 860.2 | 846.1 | **JSON 全量权重 97.62MiB/文件**（ckpt_total 3.07GB/30轮） |
| epoch_val | 612.7 | 854.0 | 2 样本纯推理 |
| epoch_best_export | 324.6 | 340.2 | json 97.6MB + onnx 12MB 双格式 |
| epoch_vis | 502.6 | 748.5 | PNG 落盘 |
| epoch_misc 残差 | 5.8 | 5.4 | 扣除后≈0，归因闭合 |

全开合计 ≈2.3–2.8s/轮（真实工况 best 非每轮触发、val 隔轮 ⇒ 实际远低于此；T2-D 事件全关的 epoch_misc≈12/6ms 是合法残差）。

**batch 摊薄**（同配置 3 轮 10 图，ms/样本）：GL 851.3→726.6(bs=2,−14.7%)→715.9(bs=4)；DX12 841.6→681.8(−19.0%)→596.8(−29.1%)。fence/reupload 严格 ∝ 步数。**推荐：GL 甜点 bs=2；DX12 可试 bs=4**（BN 跨样本语义变化需另验收敛）。

**四子项裁定（全部不做代码改造）**：
1. 导出移后台 **不做**——导出读参数 vs `dec_inplace` 写无互斥（需快照/锁），且真凶是 JSON 97MB：**配置层建议只导 onnx / 降频**即可消 ~60%。
2. 验证移后台 **不做**——GL 单上下文硬约束（val 走 GPU 推理不可挪线程）；配置建议 val_interval≥5、val_samples 收紧。
3. 可视化同 val 门，配置收紧。
4. batch 增大 = 配置层建议（见曲线）。

顺带发现（挂账不修）：HEAD 已含 `test_fp16_perf_ab` 的 CMake 注册但其 cpp untracked ⇒ fresh clone configure 会失败（用户并行轨道欠账）；zhizhi 数据集在 res/（gitignore）依赖它的测试无法在干净克隆运行（既有模式）。
质量门 PASS（1P1 旧 exe 日志已重跑闭环 + 3P2：头注已修/产物已清/并行欠账仅报备）。6.2GB 临时产物已删。

## 现场观测记录（2026-10-16，用户 Task Manager 截图，按描述记档不读图）

- **small 模型 · batch=20 · DX12 训练态 GPU 利用率（读图分析核验）**：3D 曲线中高区间密集振荡（主带 ≈40–80%，窗口内 30~40 峰多次触顶，若默认 60s 窗口则周期 ≈1.5–2s = 步节拍），**谷底只下探 ~30–50% 不触零、无 n 首图的周期性深 V**；两处例外=一次瞬时近零尖谷 + 中后段数秒低平（~10–20%）后回升（非周期，**疑 epoch 级事件窗**，与 T6 事件全开 2.3–2.8s/轮吻合，待用日志时间戳对齐证实）。Copy/Video Encode/Decode 历史全空——传输未形成引擎级负载（**与 T5 实测 transfer 0.13ms/次、339ms/30轮互证**）。专用显存 8.0GB 近满且平直+细锯齿——**与 T1「水位/池 ep2 后平台、无单调爬升」互证**，无泄漏形态，近满=bs20 激活+池驻留稳态（T7 上限是保险非当前病灶）。
- **n 模型（同批 bs=20 DX12）**：仍能看见利用率低的**深谷**（CPU 串行段残留）；**本轮优化（T3 读回批量化、T4 detect_head 六链并行等）在 n 上提速体现明显，small 上体现不多**。
- 解读（读图+结构对照，未在本机复跑定量证实）：**CPU 段按 preset 通道数缩放**——T4 头号靶子 detect_head 反向在 N 是 in [64,128,256]、small 是 [8,16,32] 级（≈1/8~1/16）；n 谷深的主因与本轮优化（−60%）的受益面同源，small 该段本就小 ⇒ 谷浅、收益边际。small 剩余空闲已从步内 CPU 段转向 **epoch 级事件窗**（对应低平段疑点与 T6 配置层建议）。**含义**：后续若以 n 为目标继续压谷，剩余靶子 = 挂账中的 T13（流水填谷）/ T16（detect 反向 GPU 化）与 close_drain/prologue 残余；small 工况收益有限不必投入。

## 配套改动（本轮入库）

- `TrainConfig::on_epoch_end` 观测钩子（缺省 nullptr 零语义变化）。
- `compute_context::buffer_pool()` 公开访问器。
- `tests/ai/neural_network/test_vram_pool_baseline.cpp` + CMake 注册（质量门 PASS，仅 P2 注记）。
