# My_lib 变更日志

本文档记录 My_lib 项目的重要变更和里程碑。

**最新版本**: 1.14.34
**更新日期**: 2026-09-26

---

## [Unreleased] - 2026-09-28

### ✨ Added

- **R5 · 阶段A soft 线性下限（方案甲）+ 附带（提交 `e491ed4b`，2026-09-28）**：
  - **本体**：阶段A soft 改 `max(pow(iou/iou_best, soft_gamma) × iou_best, soft_floor × iou)`，新键 `soft_floor` 默认 0.5（[0,1] 合法、`0`=关闭逐位退化 R4、<0/>1 拒收）——修 R4「conf 最佳锚 t 被分层压死 → 100 轮好框消失」；主导权交叉点 `r = floor^(1/(γ-1)) ≈ 0.8706`
  - **附带**：顶升观察日志补 `cx/cy/iou`；阶段A 心跳补 `ema/neg/thr` 诊断字段
  - **测试**：`test_assigner` **29→34**、hex 基线 `0x41B8CA1C` 不动（后续 R6 再 34→37）
  - **手算勘误记录**：`(0.9/0.95)^6×0.95 = 0.686811`（非 0.686377）；`(0.8/0.95)^6×0.95 = 0.338783`

- **归因实验（B1/B2b，配置驱动，预设键切换）**：
  - **B1**（`top_boost_negmax=-1` 纯阶段A）：废框 170 轮压到 0.1，但好框 conf 阴跌止不住 ⇒ 阶段B 为废框平台（260 轮卡 0.29）主因、顶升为好框保框必需
  - **B2b**（`beta` 6→2）：negMax 从停滞变持续下降（279 轮 0.29、趋势 400 轮内 <0.25）、好框 0.95 稳 ⇒ **换人托底假说成立**（阶段B align 选样 β 锐化频繁换人 → 高 conf 前正样本转负托底 negMax）
  - **中途证伪记录**：「正样本总质量 Σt → 负样本平衡点」模型被 B1 证伪（阶段A Σt 更高反而压得动）

- **R6 · align EMA 滑窗 + q_ema 加权负样本（质量门 PASS + 训练验收 2026-09-28）**：
  - **A · `align_ema`**（λ 默认 0.9，[0,1) 合法、`0`=关闭）：per-anchor `q_align_` 对齐记忆（align 算完后/选样前更新，候选 `λ·old+(1−λ)·代表 align`、非候选衰减，两阶段都积累、空 GT 路径同款），阶段B **选样键由本轮 align 改为 `q_align`**；w/soft 仍用本轮 align 不变
  - **C-soft · `falloff_boost`**（k 默认 5.0，≥1 合法、`1`=关闭）：非正样本 `target_weights = 1+(k−1)×q_ema`（q_ema 更新前取值、空 GT 不填）；loss 两路径（`compute_loss_impl`/`with_grad`）负样本值 ×w 且 **with_grad 梯度 ×w**；**`÷na` 全局分母与正样本链不动**（局部权重，区别于历史「全局改 na 灭框」实验）
  - **白名单 11→13 键**；`test_assigner` **34→37**、`test_yolov8_loss` **25→27**、`test_dag_trainer` **8**；hex 不动；零 warning
  - **beta=2 预设定稿（B2b 转正）**：模块默认 β 仍 6（配置驱动），预设 `loss.params` 覆盖为 2
  - **训练验收（2026-09-28）**：280 轮废框全部抑制（B2b 同轮次 0.29）、好框 0.91 稳不崩；门开瞬时回升为 soft/w 公式切换的一次性瞬态
  - **旧用例适配**：`test_yolov8_loss` 用例 2d 显式传 `soft_floor=0.0`——其主题即 R4 纯幂律，`0`=关闭为规格语义

### ⚠️ 已知问题

- **日志系统两缺陷（新登记，未修）**：
  - ① `print.cpp add_log` 队列满 `pop()` 丢最旧行——万行/秒吞吐下一次性日志（如「阶段切换首次」「顶升观察」）会丢；R4 修了「写失败不丢」但未修**溢出丢弃**
  - ② `LogFileManager::clean_old_archives` 把分段 `log_*.log` 当归档按 `max_archive_count` 删除（与归档名形态撞车）

## [Unreleased] - 2026-09-26

### ✨ Added

- **TAA 还原 + CQGLW_TAA 两阶段分配器（新默认，2026-09-26）**：
  - **R1 · TAA 还原**：`task_aligned_assigner` 删除「预测框中心∈GT」硬门控、`min_iou`、`center_weight` 三键，回退为纯官方 TAA（anchor 中心∈GT ∧ IoU>0 → align 选择 → soft 归一化）；`yolov8_loss` 删除 top_boost 状态机与 `num_pos==0` 贪心兜底，但**保留通用 w 消费钩子**（`t = soft×w`、box/DFL×w、分母 `num_pos → Σw`；task_aligned 恒不填 `target_weights` ⇒ w≡1 逐位官方）；质量门修复：best_align/best_iou 仅统计 in_gt 候选
  - **R2 · CQGLW_TAA 新默认分配器**（`cqglw_taa_assigner.{h,cpp}`，注册于 builtin_registry）：两阶段状态机——阶段A 按 GT 类置信度选 Top-K（废框进得来）+ CIoU 中心距几何门控 `w_geo = clamp(1 − ρ²/gt_diag², 0, 1)`（分母 = GT 自身对角线；stop-gradient；ρ 走 `core::ciou_center_dist2`（`include/AI/neural_network/core/ciou_geometry.h`）与 ciou_forward/ciou_grad 单一事实源）；negMax EMA（一步滞后、初值 1.0 = 门关）< 0.5 后进阶段B：按 `align = score^α·IoU^β` 选样 + 对齐度损失加权 + per-anchor **q_ema 持续质量记忆**顶升 `soft_B = min(1, q_ema/gtmin)`（先算 soft 后更新记忆、非正样本 β 衰减——防顶废框/顶框飘逸）；`num_pos==0` 贪心兜底 soft=w=1；诊断插桩（首次切换/顶升/阶段A 废框普查整百心跳/阶段B 心跳，全 `_log` 落盘）
  - **配置驱动穿透**：`assigner_type` 与白名单键跨 setup **累积**（`setup_assigner_type_` / `setup_assigner_params_`，缺键保留旧值）；`TrainConfig` 四字段 optional（`assigner` / `top_boost_negmax` / `ema` / `gtmin`）+ 后加 `boost_ema` / `soft_gamma`——**空 = 不注入**；优先级 `cfg.assigner_params` > TrainConfig 显式 > 网络 JSON `loss.params` > 模块内建默认；白名单 **10 键**：`topk, alpha, beta, eps, top_boost_negmax, top_boost_ema, top_boost_gtmin, greedy_fallback, boost_ema, soft_gamma`；死字段 `bool top_boost` 已删；默认分配器三处切 `cqglw_taa`（TrainConfig.assigner / loss setup / YOLOV8N_JSON 预设）
  - **R3 · 拆泵与观测落盘**：阶段A soft 曾用 `score/best`（置信度泵，实测正样本均 t=0.879、negMax 300+ 轮才 <0.5）→ 改 `soft=iou` 拆泵；阶段B 顶升改 q_ema 记忆；观测落盘
  - **R4 · 质量分层**：阶段A soft 再改 **质量分层** `soft = pow(iou/iou_best, soft_gamma) × iou_best`（`soft_gamma` 默认 6.0，正样本均 t 降到 0.328，塌陷提速、EMA 门历史首次打开 ema=0.4885）
  - **共享几何源**：`include/AI/neural_network/core/ciou_geometry.h` 提供 `ciou_center_dist2`，与 ciou_forward/ciou_grad 同源，消除 ρ² 计算重复
  - **测试**：`test_assigner` **29**、`test_yolov8_loss` **25**、`test_dag_trainer` **8**；task_aligned hex 基线 `total=0x41B8CA1C box=0x3F551B71 dfl=0x41300FC2`（[CIoU-BITWISE] 打印）

- **R4 · `print.cpp` 日志 size 分割死锁修复（2026-09-26）**：
  - **问题**：持 `file_mutex_` 重入归档，49 次全失败从不分段
  - **修法**：检查不持写锁、先 flush 后分割、写失败不丢条；小阈值实测 3000/3000 行不丢
  - **R4 训练验收发现的新问题（进行中 R5，方案甲已批）**：分层把「conf 最佳锚」（val 可见框来源，iou 低于 per-GT best）的 t 压到 `(0.8/0.95)^6×0.95×0.9 ≈ 0.304`（实测 90 轮 conf=0.31 逐位吻合）→ 100 轮跌破检测线 0.25 好框消失、坏框上位。R5 方案甲：`soft = max(幂律项, soft_floor×iou)`，新键 `soft_floor` 默认 0.5；**R5 尚未实施**（→ ✅ 已于 2026-09-28 段实施）

### ⚠️ Removed

- **TAA 还原移除项（2026-09-26，由 cqglw_taa 承接或随还原移除）**：
  - `center_weight` 三键（`center_weight` / `center_sigma` / `center_weight_min`）与 `AssignerResult.target_weights` 的 task_aligned 填充——权重钩子保留，task_aligned 恒 w≡1
  - `min_iou` 键与「预测框中心∈GT」硬门控
  - `top_boost` 三键中 loss 侧的 `bool top_boost` 状态机与 `TrainConfig` 同名 bool 字段——门控语义并入 cqglw_taa（negMax EMA 降阈），键名 `top_boost_negmax` / `top_boost_ema` / `top_boost_gtmin` 沿用为白名单键
  - `yolov8_loss` 内 `num_pos==0` 贪心兜底——由 cqglw_taa 的 `greedy_fallback` 承接

## [Unreleased] - 2026-09-22

> ⚠️ 本段所述 center_weight / top_boost / min_iou / 预测框中心门控已于 2026-09-26 还原移除或由 cqglw_taa 取代，仅作历史记录（见上段）。

### ✨ Added

- **YOLOv8 训练 TAA 中心距离权重（可选，默认关闭，2026-09-24）**：
  - **语义**：对 Task-Aligned 分配器选出的 topk 正样本做制衡——距 GT 中心越近权重越高，`w = clamp(exp(-d²/2σ²), w_min, 1)`（`d` 为 anchor 网格中心到所分配 GT 中心的像素距离，`σ_px = center_sigma × max(gt_w, gt_h)`）；**分配结果不变**，权重只调制损失；`w` 为几何常量与预测无关，反向无需求导
  - **配置**：`center_weight`（bool，默认 `false` 关闭）、`center_sigma`（float，默认 `0.5`）、`center_weight_min`（float，默认 `0.5`），经 `yolov8_loss` 的 `assigner_keys` 透传给分配器
  - **接口**：`AssignerResult` 新增 `target_weights` 字段（空向量 = 未启用，消费端按全 1.0）；`yolov8_loss` 前向（`compute_loss_impl`）与反向（`compute_loss_impl_with_grad`）同步消费——box/DFL 损失与梯度 ×w、正类 soft 标签 `t = soft×w`、box/DFL 归一化分母 `num_pos → Σw`（关闭时 `Σw==num_pos` 行为不变；cls 分母不变）
  - **CPU 内核**：`cpu_dispatch` 新增向量化 `core::exp_neg_clamp(x, w, n, w_min)`（`w = clamp(exp(-x), w_min, 1)`）——AVX-512F（16 宽，`_mm512_scalef_ps` 实现，MSVC `/arch:AVX2` 下可编译）→ AVX2（8 宽，位技巧 2^k）→ 标量 `std::exp` 三级运行时路由；exp 用 2^r 泰勒多项式近似（误差 ~1e-8）；assigner 标量收集 `x = d²/2σ²` 后批量调内核
  - **GPU 着色器**：新增 `gpu/shaders/center_weight_shader.h`（GLSL 430 + HLSL，与 `exp_neg_clamp` 语义一致），供 GPU 常驻训练路径（分配阶段 GPU 常驻时避免回传）后续接入；当前仅着色器源码、尚无调度方（TODO）
  - **测试**：`test_yolov8_loss` 新增 4 用例——关闭时权重全 1.0、开启后权重单调且 clamp、`exp_neg_clamp` 与标量对齐（1e-5）、缺省 vs 显式 false 损失/梯度逐位一致回归；**20/20 通过**
  - **配置文本链路补全（后续修复）**：`config_parser` 的 `loss.params` 原先只解析 `string`/`number`，**JSON 布尔被丢弃**、number 存为 `double` 而 loss/assigner 只 `any_cast<float>/<int>/<bool>`——导致 preset JSON 里的数字/布尔参数到不了分配器。修复：parser 接受 `is_boolean()`；`Yolov8Loss::setup` 与 `TaskAlignedAssigner::configure` 的 `read_float`/`read_int`/`read_bool` 增加 `double` 回退；默认 preset `YOLOV8N_JSON` 的 loss 段显式写入三键（`center_weight: false` 等，行为不变）。`test_yolov8_loss` 20/20 复验通过

- **YOLOv8 损失 top_boost 最佳锚点开顶（中心距离权重的修复式增强，2026-09-24）**：
  - **背景**：训练实测发现负样本废框全部抑制后（`negMax≈0`），完美预测框的置信度仍持续下降——根因是 soft×w 天花板使最佳正样本 `target = max_iou×w < 1`，而 `÷na` 的 BCE 梯度 `(p−t)/na` 在负样本梯度归零后是唯一剩余梯度，把 `p` 持续拉向 `t<1`；经讨论确认边缘正样本的低 target（偏离越多越接近废框）与 `÷na`（防早期梯度爆炸毁掉预选框）均为有意设计，唯一缺口是「最佳样本没有 1.0 可收敛」
  - **语义**：negMax 的 EMA 惯性量低于阈值时，对每 GT 对齐度最高（target_scores 最大）的正样本 anchor，其正类分类 target 提为 1.0——其余正样本的 soft×w 衰减曲线**一字不改**；门控用 EMA 惯性量而非单点/硬闩锁：防多图批次 negMax 反弹导致 target 振荡、防偶发「诈0」批次误开门，真实回归也能自然回关
  - **配置**：`yolov8_loss` setup 新增三键 `top_boost`（bool，默认 `true` 开启）/`top_boost_negmax`（float，默认 `0.5` 门控阈值）/`top_boost_ema`（float，默认 `0.9` EMA 惯性系数）；`TrainConfig` 同名三字段经 `DAGTrainer::run` 注入 loss setup
  - **实现**：前向 `compute_loss_impl` 与反向 `compute_loss_impl_with_grad` 同步实现门控（EMA 更新在 `last_neg_max_p_` 重置之前）与开顶（gt_best_anchor 表）
  - **测试**：`test_yolov8_loss` 新增 2 用例——门关时开/关逐位一致；持续收敛 40 次后 EMA 门开、梯度与关闭版不同。**22/22 通过**

- **R1–R6 空闲机墙钟验收（用户实测，2026-09-22）**：
  - **硬件**：CPU AMD R9 9955HX；OpenGL AMD Radeon 610M；DX12 NVIDIA RTX 5090
  - **对照**（「原」= 用户给定基线；「现」= R1–R6 合入后）：

    | 场景 | 原 | 现 | Δ | 方案目标 | 验收 |
    |------|----|----|---|----------|------|
    | DX12 bs=1 | 3.1s | **0.5s** | −83.9% | ≤1.5s | ✅ 超额 |
    | DX12 bs=16 | 5.1s | **3.8s** | −25.5% | ≤4.5s | ✅ 达标 |
    | GL bs=1 | 0.7s | **0.7s** | 持平 | ≤1.2s | ✅ |
    | GL bs=16 | 9.3s | **10s** | +7.5% | 不劣化 | ⚠️ 约 +0.7s，接近噪声/核显上限，待复测 |
    | CPU bs=1 / 16 | 0.6 / 9.3s | （未改） | — | 逐位不回归 | — |

  - **路径摘要**：P0–N3 后 DX12 曾停在 2.1/5.1；R1 传输 fence 衔接 + R2 描述符池联动 + R3 窗外 upload 并窗 + R4 常驻命令池 + R5 fence 分项 + R8 分段墙钟后，空闲机 **0.5s / 3.8s**，**双目标均已满足**
  - **观测门（合入时自测）**：`flush/dl/wu/up/term_mid=0`、`multi_dl=0`、`dispatch=22380`、fence `batch_tail+transfer+other≡总`（DX12 1246=368+878）、`desc_cache clear=277 keep=1`
  - **相关提交**：`257fb47a`（R1）、`d0a78277`（R2/R3/R5/R8）、`e5f0c258`（R4/R6）；R7（Detect `backward_gpu_tensor`）未做

- **R1 · RHI P0 · DX12 传输同步：三段 CPU wait → 队列侧 fence 衔接（2026-09-22）**：
  - **问题**：单路径 `upload_buffer_to_gpu` / `download_buffer_from_gpu` / `flush_pending_uploads` / `download_buffers_from_gpu` 每段各一次 `wait_for_gpu`/`wait_for_copy_gpu`（DIRECT 过渡 → COPY 拷贝 → DIRECT 回迁），训练 30 轮 `fence_wait≈3092`，大头为传输路径中间 wait
  - **修法**：`dx12_context` 新增专用 `m_transfer_fence`；`dx12_device::submit_transfer_three_phase` 统一三段——① DIRECT Execute → `Signal(F1)` → COPY `Wait(F1)`（GPU 侧）② COPY Execute → `Signal(F2)` → DIRECT `Wait(F2)`（GPU 侧）③ DIRECT 回迁 → **CPU 仅终点一次** `wait_for_gpu`。四入口全部改走助手
  - **守卫**：COPY 列表仍禁 TRANSITION；阶段2未提交时不 `Wait(F2)`（避免 GPU 永久等待）；阶段2失败/未提交时批量路径仍执行阶段3回迁；暂存无条件归还；开关 `k_use_transfer_queue_wait` 可回退旧三段阻塞
  - **观测**：`fence_wait` **3092→1276**（↓58.7%）；反例开关 `false` 回升 **3092**（区分力）；`flush/dl/wu/up/term_mid=0`、`multi_dl=0`、`dispatch=34989≠0`
  - **回归**：`test_gpu_cpu_benchmark_dx12` 3/3、`test_gpu_cpu_benchmark` 2/2、`test_dag_trainer` 7/7（退出 0xC0000409 为既有）、`test_optimizer` 9/9、`test_gpu_training_e2e` 1/1、`test_gpu_c2f` 22/22（`max_diff=1.49012e-08` 逐位）、`test_gpu_upsample` 14/14、`test_gpu_detect_head` 10/10、`test_command_queue_triple` 3/3、`test_all_gpu --dx12` 16/16
  - **文件**：`include/rhi/directx12/dx12_context.h`、`include/rhi/directx12/dx12_device.h`

- **GPU 常驻训练性能优化 P0–N3（批内禁 IO + 观测门 + 同步减负 + 算子 GPU 化）**（方案 `docs/compose/plans/2026-09-22-gpu-resident-training-perf-optimization.md`，还原点 `411d2410`；实现 `4fa2113b` + `c1cfe499` + N1–N3）：
  - **硬约束 C1/C2**：设备一致性（算子假设前后与自身设备一致，CPU 回退认为自己是 CPU）+ 最小上下载（本侧缺默认数据才自行上下传）
  - **P0–P2**：`gpu_path_telemetry` 观测（flush/bytes/weight_reupload/batch_io/term/站点分桶）；训练三段式 Prologue/Compute/Epilogue；参数梯度批尾 `flush_param_grads_to_parameters`；中间层关批再取；终端预测唯一批外下载守卫；Prologue 批量上传窗口（DX12 三段各 1 次 fence）；描述符条件 clear
  - **N1–N3**：upsample GL/DX12 nearest 前向+反向（`test_gpu_upsample` 14/14）；Detect 阶段 1 半 GPU（头卷积+组装 shader 驻留前向，`multi_dl` 30→0，`test_gpu_detect_head` 10/10）；关批窗口 drain 预传 + Epilogue 全网一次 multi 下载（`batch_split` 300→150，`fence_wait` 23732→3092）
  - **观测门（训练 30 轮）**：`flush/dl/wu/up/term_mid` 全 0；`multi_dl=0`；`dispatch` 不归零；`uav_barrier` 72240→23152（−68%）
  - **墙钟基线（用户空闲机确认非噪声）**：优化前 DX12 bs=1 **3.1s** / bs=16 **6.6s**；P0–P3 后 **2.2s / 5.8s**；DX1–3 后 **2.1s / 5.1s**（方案目标 1.5/4.5 **未达**）；GL 已追平 CPU（bs=1 差 0.1s、bs=16 持平 ~9s）
  - **诚实结论**：软件侧批内 IO/fence/拆批门已兑现，但 DX12 绝对秒数在 N1–N3 后**未再进一步**；剩余嫌疑转向 **RHI 基层同步/命令提交模型**（只读排查，本轮未改 RHI 语义）
  - **回归**：`test_gpu_cpu_benchmark`/`_dx12` 各 2/2（或含反例 3/3）、`test_dag_trainer`、`test_optimizer`、`test_gpu_training_e2e`、`test_gpu_c2f` 22/22、`test_yolov8_loss` 16/16、`test_gpu_upsample` 14/14、`test_gpu_detect_head` 10/10 全绿

- **TAA 预测框中心门控 + 可选 `min_iou` + 损失诊断字段**（单图 87% 废框排查）：
  - **中心门控**（`task_aligned_assigner.cpp`，`948a3e7d`）：在 anchor 网格中心 ∈ GT 之上，再要求 **DFL 解出的预测框中心** 也 ∈ GT 才可成为正样本；曾因工具并发展开插入约 15 份重复段，已清成单份
  - **`min_iou`**（`c9ac8072`，默认 `0`=关闭）：`center-in-GT && IoU≥min_iou` 才进 topk；经 `assigner_params["min_iou"]` / loss `assigner_keys` 透传
  - **`format_loss` 诊断**（`48c9fddc`，只读不反传）：新增 `pos` / `negHi`（负样本 `sigmoid(p)≥0.5` 个数）/ `negMax`（负样本最高分）
  - **排查结论**：训练/推理在 640 方图下 decode 等价（候选 B 排除）；`min_iou` 对「中心已在 GT 外」的框无效；87% 框对应 **`negMax≈0.87` 的高置信负样本**（曾为正样本、中心漂出后历史 soft 分压不掉），**不是 TAA 正样本**
  - **长跑实证**：单图 500 epoch 计划，**epoch 300 已 `negHi=0`、`negMax=0.255637`** —— 在 **不改** `÷na` / `cls_loss_on_negatives` / soft 公式的前提下，足够轮次可压掉高置信负样本
  - **冻结项（勿再动）**：cls 单独 `÷tss`、关闭 `cls_loss_on_negatives`、box/DFL×soft、去掉 DFL clamp 线性旁路
  - 回归：`test_assigner` 10/10、`test_yolov8_loss` 16/16

### 🐛 Fixed

- **D5 已修：DX12 池化反向 gather 化 + 后端门禁开闸（1.14.34 续，2026-09-22）**：
  - **修法（方向 A）**：`pooling_shader.h` 四个反向着色器（GLSL/HLSL × Max/Avg）由「散射 + CAS 原子加」改写为 **gather 式（每输入一线程、无任何原子）** —— MaxPool 对每个覆盖窗口重扫 first-max（与 CPU `val > max_val` 严格大于、首个命中语义逐位一致，含 ties）后累加 `dy`；AvgPool 累加 `dy/out count`。累加顺序 = 窗口 `(oh, ow)` 字典序，与 CPU `backward()` 双层循环一致。D5 根因（CAS 重试环 `out original` 误判 ⇒ 精确 2×）随原子路径一并移除；已排除项（double-dispatch / raw 视图 / 零初始化）存史于 shader 头注释。
  - **宿主配套**：`dispatch_global` 由 `bc*oh*ow` 改 **`bc*in_h*in_w`**（按输入元素映射）；`dx` 绑定由 `raw=true` 改**结构化 float 视图**（不再建 raw UAV）；`pooling_gpu_backward_trusted_on_active_backend()` 改**恒真**（保留函数与四处调用点，便于日后若再发现后端缺陷只改一处）。
  - **测试**：`pooling_backward_refused_on_dx12_hlsl` 改写为 `pooling_backward_numeric_match_on_dx12_hlsl`（门禁拒绝 → 数值对拍）。实测 DX12 SPPF 同型重叠几何 MaxPool `(5,1,2)` **max_diff=0**、AvgPool `(3,3,0)` `max_diff=5.96e-08`；GL 同批无回归。
  - **回归**：`test_gpu_pooling_backward` **24/24**、`test_gpu_pooling_general` **20/20**、`test_gpu_backward_tensor` **18/18**、`test_gpu_sppf` **4/4**、`test_gpu_c2f` **22/22**、`test_gpu_cpu_benchmark_dx12` **2/2**（benchmark 全程**无**「MaxPool backward 失败…拒绝走 GPU」；GPU 真实 dispatch 21810）。
  - **文档**：`docs/开发手册/ai/neural_network/06_operators.md` D5 段、`README.md` / `CONTEXT.md` 同步开闸口径。

- **SPPF GPU 反向子链顺序颠倒 + 编排算子漏下发设备 + DX12 TEMP-PROBE 清理（1.14.34 续，2026-09-22）**：
  - **根因①（真实缺陷）**：`SPPFOperator::backward_gpu_tensor` 的 `cv1_chain`/`cv2_chain` 数组写 `{silu,bn,conv}` 却 `for (k=2;k>=0)` 倒走 ⇒ 实际执行 **conv→bn→silu**（前向序）。CPU `backward()` 为 silu→bn→conv。错误序先对 conv 反向吐出 `[B,4*oc,H,W]`，再进 BN 时 `ds[1]=4*oc ≠ num_features_=oc` ⇒ 报「梯度形状与算子输出形状不匹配」；随后 `run_gpu_backward` 因 SPPF 未 override `gpu_kernel_supported()` 再报「GPU backward 路径不可用」级联回退。修法：两处改为正序 `for (auto& sub : chain)`，与 CPU/C2f（`rbegin/rend`）同语义。
  - **根因②（设备一致性）**：`forward_device` 只对 `subs_` 做 `push_device`，漏了不在 `subs_` 的 `slice_op_`/`add_op_`（刻意不入 `subs_` 以免污染 `parameters`/`sync`）⇒ 反向累加时 `add_op_->forward_multi_device` 因 `compute_device()!=RHI` 走 CPU 分支返回 CPU 结果（「梯度累加返回 CPU 结果」）。与 C2f 同款补 `push_device(slice_op_); push_device(add_op_)`。
  - **GPU 常驻约束对齐**：① 设备一致性——算子假设前后与自身设备一致（GPU 的 CPU 回退路径认为自己是 CPU）；② 最小上下载——仅当前算子缺默认所需数据时自行上传/下载，缺 GPU 则自传后向后传 GPU。
  - **DX12 TEMP-PROBE 清理**：删除 `dx12_descriptor_set.h` InfoQueue 全量转储（把 INFO/WARNING 打成 `|ERR|<TEMP-PROBE-INFOQ>` 的误导源）、`write()` 后设备移除探针、`dx12_context.h` 无条件开调试层（恢复仅 `_DEBUG`）、`dx12_command.h` 探针标签归位；`dx12_staging_buffer.h` buffer `InitialState` 由 `UNORDERED_ACCESS` 改 `COMMON`（D3D12 对 buffer 本就忽略 InitialState、恒 COMMON，改传参消除调试层「Ignoring InitialState」提示；屏障 StateBefore 语义未改）。
  - **D5 隔离 → ✅ 同日已修（见本文件上方「D5 已修」条）**：非重叠 AvgPool DX12 探针三态——CAS 重试环 **精确 2×**（162/162）、**单次 CAS 正确**、**Load/Store 正确** ⇒ 缺陷定位为 `RWByteAddressBuffer.InterlockedCompareExchange` 的 `out original` 在 fxc/`cs_5_1`+raw UAV 上首次成功误判导致多重试一加；**不是** double-dispatch、**不是** raw 视图、**不是** 零初始化。修法 = 反向核 gather 化去原子 + 门禁恒真。
  - **回归（tests/ai/neural_network GPU 相关 22 项全绿）**：`test_gpu_sppf` 4/4、`test_gpu_c2f` 22/22、`test_gpu_pooling_backward` 24/24、`test_gpu_backward_tensor` 18/18、`test_gpu_batch_norm` 5/5、`test_gpu_pooling` 4/4、`test_gpu_pooling_general` 20/20、两 benchmark 各 2/2、`test_dag_trainer` 6/6、`test_optimizer` 9/9、`test_gpu_training_e2e` 1/1、`test_gpu_concat_layout` 16/16、`test_gpu_channel_slice` 10/10、`test_gpu_elementwise_add` 10/10、`test_gpu_conv2d` 4/4、`test_gpu_dense` 2/2、`test_gpu_activation` 3/3、`test_gpu_batch_recording` 7/7、`test_gpu_batch_norm_inference` 3/3、`test_gpu_conv2d_gemm` 7/7、`test_gpu_dx12_cbs_silu` 1/1。

- **cls 分母 `na` → `target_scores_sum` 试改（已回退，验证零框）**：
  - 仅改分类分母为官方 `max(Σsoft,1)` 后单图 **无任何预测框**（tss≈1 时 cls 梯度相对 `÷na` 放大约 8400×，正负样本同时被强压）
  - **已回退 `÷na`**；box/DFL/TAA/DFL 旁路全程未动
  - 结论：单图场景下 cls 单独 `÷tss` 与出框不兼容，不能作为消废框手段

- **回退 YOLOv8 loss/TAA「官方对齐」改动（回归：验证框全无）**：
  - 曾改 soft-as-target、box/DFL×soft÷tss、cls÷tss、TAA soft 归一/CIoU align、取消 DFL clamp 线性旁路等
  - 单图 100 epoch：loss ~3→~1，但验证图从「存在 100% IoU 框」变为 **一张都没有**（epoch 10 起）
  - **高危三项**：① cls `÷na→÷tss` 与 soft/权重/TAA 捆绑改；② box/DFL×soft 在 soft≪1 时几乎关掉回归梯度；③ 去掉 DFL clamp 线性旁路后中大 GT 的 CIoU 梯度经饱和 softmax 消失
  - **处理**：`yolov8_loss.*` / `task_aligned_assigner.*` / `test_assigner.cpp` **整文件回退到 `1fa16935`**（改前能出完美框的基线）
  - **保留**：`val_conf`/`test_conf` 默认 0.7→0.25（基线下 0.7 也能出框，此项非回归原因）
  - 回归：`test_yolov8_loss` 16/16、`test_dag_trainer` 6/6、`test_assigner` 9/9

- **python/venv 全局单例限制**：原 `set_venv()` / `venv_exist()` 同时只能管理一个环境，工具模块需多环境并存 → 新增多环境 API 解决
- **comm::shell 中文路径崩溃**：PowerShell 引号嵌套 + 窄字符编码导致含中文路径的命令执行失败 → 新增 `shell_w` 宽字符版本

### ✨ Added

- **AI Tool 模块**（`AI/tool/`）：外部 Python 工具的发现、环境准备、执行框架
  - **工具发现**（`tool_list.cpp`）：扫描 `res/tools/` 下各工具目录，执行 `--requirements` / `--help` 获取元信息，自动创建 venv + 安装依赖
  - **工具执行**（`tool_executor.cpp`）：`ToolExecutor::execute()` 解析 LLM JSON → 匹配工具 → 在对应 venv 中执行脚本 → 返回 JSON 结果
  - **虚拟环境管理**（`venv.cpp`）：基于 `python::venv_env` 多环境 API，uv 自动发现，init 防重入
  - **内联测试工具**（`res/tools/test_tool/main.py`）：自描述 Python 脚本，零外部依赖
  - **测试**：`test_ai_tool_init`（3 项）+ `test_ai_tool`（6 项），覆盖初始化、参数校验、工具执行

- **python/venv 库多环境 API**（`communication/python/venv.hpp`）：
  - `venv_env` 结构体（环境句柄：path + python_path + valid()）
  - `venv_check(path)` — 无状态检测虚拟环境有效性
  - `venv_create(path, ver)` — 无状态创建虚拟环境
  - `venv_install_deps(env, deps)` — 在指定环境中安装依赖
  - `venv_run(env, script, args)` — 在指定环境中执行脚本
  - 旧 API（`set_venv` / `venv_exist` / `delete_venv`）保留向后兼容

- **comm::shell_w 宽字符执行**（`communication/shell.hpp`）：
  - `shell_w(wstring)` — Windows 下用 `_wpopen` + `cmd.exe`，正确处理中文路径
  - 输出自动转 UTF-8；Linux 下 fallback 到 `shell()`

- **uv 自动发现**（`communication/python/uv.cpp`）：
  - `auto_discover_uv()` — 通过 `Get-Command uv`（PowerShell）查找系统 uv
  - `uv()` 在 `g_uv_path` 为空时自动调用，无需手动 `set_uv_path`

### 🐛 Fixed

- **YOLOv8 负样本分类损失 + 梯度归一化**（`yolov8_loss.{h,cpp}`）：
  - **撤销 plan1 P1 错误默认**：原按「官方仅正样本算分类损失」错误前提把 `cls_loss_on_negatives_` 默认关成 `false` ⇒ 冗余 anchor 分类分永不被压低 → 推理输出置信度 ~75%、GT 7–8 倍的「雷霆大框」，真框消失。官方 `v8DetectionLoss` 实际在全量 `(bs, num_anchor, nc)` 上算 BCE（负样本 target=0）。默认恢复为 `true`；参与时分母维持 `na`（**已被上条对齐官方改为 tss**）
  - **梯度归一化流式 `num_pos` 修复**：`compute_loss_impl_with_grad` 原在循环内边算边 `num_pos++`，靠前正样本梯度被系统性放大 → 训练偏向拓扑序靠前 anchor。改为循环前预统计，`cls_denom` 与显示同源
  - **验收**：单图 123.ndjson CPU 200 epoch 探针 — `default`（参与+÷na+预统计）GT 四边 R=114/114/113/113 全红（与修复前 `neg_on` 一致）；`explicit_off` 对照以绿为主。回归 `test_yolov8_loss` 16/16、`test_dag_trainer` 6/6、`test_gpu_c2f` 22/22（loss `max_diff=1.49012e-08` 未移动）
  - plan1 **P2（分类头 bias_init=-4.595）保留**；P1 已在计划文档标记撤销

- **python/venv 全局单例限制**：原 `set_venv()` / `venv_exist()` 同时只能管理一个环境，工具模块需多环境并存 → 新增多环境 API 解决
- **comm::shell 中文路径崩溃**：PowerShell 引号嵌套 + 窄字符编码导致含中文路径的命令执行失败 → 新增 `shell_w` 宽字符版本

### ✨ Added

- **灵枢「思考」开关 + 流式输出**（`examples/灵枢`）：
  - **服务接口**（`include/ling_shu/api.h`）：新增 `stream_callbacks` 结构（`on_reasoning`/`on_content` 增量回调）；`chat_service` 接口新增 `send_message_stream` 虚函数（默认返回 `nullopt`）
  - **流式实现**（`src/llm_chat_service.{h,cpp}`）：`send_message_stream` 调用 AI 库 `chat_stream`（SSE），`reasoning_budget > 0` 开启思考链（OpenAI → `reasoning_effort` 等按后端映射），按 `delta.reasoning_content`/`delta.content` 区分思考过程与真实回复；**仅真实回复落盘/进历史**
  - **UI**（`src/views.{h,cpp}`）：对话视图输入框上方工具栏新增「思考」切换按钮（高亮 = 启用；任务/Claw 视图不显示）；流式气泡机制（`begin/update/end/cancel_stream_bubble`，思考行灰色小字 + 正文行正常样式）；对话视图发送路径改为流式 + 约 10fps 限频回投 UI 刷新
  - **验证**：MSVC Release 编译通过，运行 6 秒稳定

- **UI 库增强：控件裁剪矩形 + scene 滚轮兜底**（`include/UI/Window/control/model.h`、`include/UI/Window/scene.h`）：
  - `control::model` 新增可选裁剪矩形 `set_clip_rect(rect)` / `clear_clip_rect()`——渲染时压入/弹出 scissor（`push_scissor`/`pop_scissor`），用于滚动区域内控件避免越界绘制
  - `scene` 新增公共滚轮兜底回调 `on_wheel`（`std::function<bool(ui_event&)>`）——控件层无人消费滚轮事件时调用，返回 `true` 表示已消费；滚轮值位于 `event.mouse()->wheel_y`

- **灵枢消息区滚动 + 思考折叠**（`examples/灵枢`）：
  - **消息区滚动**：气泡布局支持 `msg_scroll_` 偏移滚动，气泡控件经 `control::model` 裁剪矩形限制在消息区内；`app.cpp` 注册 `scene.on_wheel` 路由到当前视图 `chat_area`（对话/任务/Claw）；新消息/流式更新自动钉底
  - **思考折叠**：流式气泡思考区新增可点击折叠头按钮（"思考过程 · 点击折叠" / "已折叠（点击展开）"）；新气泡折叠态跟随上一气泡；折叠时仅显示思考内容最后 4 行（流式期间动态摘取最新 4 条）

### 🐛 Fixed

- **Windows 下 SDL2 窗口中文输入法候选窗不显示**（`src/ui_core/window_manager.cpp`）：`create_window` 创建原生 SDL 窗口前设置 `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`（此前候选窗不显示、仅 composition 输入生效；必须在窗口创建前设置）
- **消息区气泡覆盖输入框**（`examples/灵枢` + 库级裁剪支持）：气泡控件经 `control::model` 裁剪矩形限制在消息区内，不再越界覆盖输入框

- **下拉项点击错位 / 滚轮改用库原生能力**（`examples/灵枢/src/app.cpp`）：移除全局滚轮接管——之前手动 `set_scroll_offset` 与 scroll_list 内部命中计算不一致造成显示与点击错位一个；上一轮"滚轮不响应"实为 8 个模型 = 可视上限 8 无滚动空间（已降为 6），原生滚轮路径（`sdl2_event_converter` 携带鼠标坐标）本身正常
- **发送使用预设模型而非用户所选**（`examples/灵枢/src/views.cpp`）：模型选中回调补充 `svc.chat->set_model(model)` 传回服务层，`send_message` 现按用户所选模型请求
- **中文输入法候选窗不可见**（`examples/灵枢/src/app.{h,cpp}`）：删除初始化时写死的 `SDL_SetTextInputRect({100,100})` 与 relayout 中"输入框下方 40px"（超出窗口底边导致候选窗不可见），统一为 `update_ime_rect()` 跟随输入框 bounds

- **HTTP 复用死连接导致请求失败**（`src/network/api/http_client.{hpp,cpp}` + `src/AI/client/llm_http_client.cpp`）：`POST /v1/chat/completions` 报 "Failed to send body chunk: connection aborted"（4 次重试全走同一条已被服务端关闭的 keep-alive 死连接）。修复：① 库级——`http_client` 新增 `release_conn()`，`keep_alive=false` 时连接用完即弃（close 后不回池复用）；② LLM 客户端关闭 keep_alive（LLM 请求频率低，新建连接开销可忽略）
- **8 个模型时下拉列表滚轮"失效"**（`examples/灵枢/src/model_selector.h`）：可视条数上限 8 与模型数相同 → 列表无滚动空间，滚轮被 clamp 无视觉效果。修复：可视条数降为 6，保证列表始终可滚；滚轮接管区域扩大到整个下拉面板（含按钮与边缘 padding）

- **下拉列表滚轮不响应**（`examples/灵枢/src/app.cpp`）：注册 `window_manager` 全局事件监听，在滚轮事件进入 scene 前直接接管——下拉展开且鼠标位于列表区域时手动滚动 `scroll_list` 并拦截，不再依赖 scene 控件遍历命中
- **后台线程池未初始化告警（post 同步降级）**（`examples/灵枢/src/app.cpp`）：`app::initialize` 显式 `runtime::get_pool().init()` + `network::init()`，异步发送真正落到后台线程池（消除同步降级卡顿与 network 未初始化 WAR）
- **推理失败无具体错误打印**（`examples/灵枢/src/llm_chat_service.cpp`）：`send_message` 错误分支增加 `print(MES::_err, "LLM 请求失败: ...")` 输出具体错误信息
- **每次展开下拉都重新拉取模型列表（卡顿）**（`examples/灵枢/src/model_selector.{h,cpp}`）：新增 `models_cached` 缓存，展开时仅首次/缓存失效后拉取；`refresh_models` 与"连接新 API"成功均写入缓存，`invalidate_models()` 供配置变更后失效
- **助手回复超长被截断**（`examples/灵枢/src/views.{h,cpp}`）：UI 库 label 的 `word_wrap` 仅是样式字段、渲染未实现，灵枢层按 UTF-8 字形宽度预折行为多行 label（ASCII≈7px、CJK≈font_size+2px），气泡高度随行数自动扩大，不再截断
- **模型下拉列表体验缺陷**（`examples/灵枢/src/model_selector.{h,cpp}`）：手写列表项无滚轮支持、超长模型名溢出、"+ 连接新 API" 按钮与列表项重叠被挤掉。修复：替换为 UI 库 `scroll_list` 控件（原生滚轮滚动 + 滚动条 + 点击选择 + scissor 裁剪超长文本），"连接新 API" 按钮固定在面板底部独立区域
- **模型下拉列表不显示**（`examples/灵枢/src/model_selector.{h,cpp}` + `src/views.cpp`）：下拉列表项按钮原为裸 `new` 的 `ui::control::model`，未注册进 scene（不渲染、不响应事件）；改为 `scene_->add_control_model<button>()` 注册，并新增 `on_fetch_models` 回调——展开下拉时实时调用 `chat_service::list_models()` 拉取模型列表
- **配置/持久化文件路径错误**（`examples/灵枢/src/llm_chat_service.cpp`）：`api.config`、`chat_history.json` 与对话记录文件路径由 `std::filesystem::current_path()` 改为 `file::get_executable_path().parent_path()`（`include/file/path.hpp`），以 exe 所在目录为准（双击 exe / 任意工作目录启动均正确定位）

### 🔄 Changed

- **`AssignerResult` 扩展 + Yolov8Loss 归一化分母条件性改变**（2026-09-24）：`AssignerResult` 新增 `target_weights`（空 = 未启用）；box/DFL 归一化分母由 `num_pos` 改为 `Σw`（中心权重关闭时 `Σw==num_pos`，行为逐位不变、回归测试保证）；正类 soft 标签 `t = soft×w`；cls 分母不变

- **LLM 后端惰性构建**（`examples/灵枢/src/llm_chat_service.{h,cpp}` + `src/app.cpp`）：`init()` 不再创建 client；新增 `ensure_client()`——仅当 `send_message` 触发且（client 未构建 或 当前模型与上次构建模型不一致）时才 `create_llm_client` 重建（`built_model_` 记录构建时模型）；`reconfigure` 仅更新配置并置空 `built_model_`，不立即重建；`app.cpp` 移除初始化失败回退 stub 的逻辑，对话服务始终使用真实 `llm_chat_service`（其余视图服务仍为 stub）

### 🐛 修复 GL 绑定镜像隐式路径脱节（P5 实现 `c2fc3ec2`）

> 六笔：实现 + 探针用例 `c2fc3ec2`；规格门修复轮（纯注释）`248d5875`；质量门修复轮（纯注释 + 测试自描述）`1a69b126`；台账 `f10ad3e8`、`3838dd99`、`5159b80d`。
> 计划台账见 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「P5 实施实况」与两轮修复轮实况。**版本节由用户发布时决定**（本节归入 `[Unreleased]`）。

- **问题（潜伏）**：`include/rhi/opengl/gl_bind_state.h` 自述的不变式「所有经由本后端发出的绑定都登记到镜像」被**两条不经 `gl_bind_cached` 的隐式绑定路径**违反 ——
  `gl_texture` 构造函数与 `gl_texture::upload_data` 在**当前活跃纹理单元**上裸绑、又裸解绑为 0，却都不登记镜像 ⇒ 镜像停留在旧句柄
  ⇒ 后继对同一 `(kind, target, 该单元)` 的 `gl_bind_cached` **误判命中而跳过 `glBindTexture`** ⇒ 该绑定点实际为空、全程仍报 success（静默错值）。
  ⚠️ **口径**：本项只证明机制**可达**（4 条探针是**构造场景**），**未找到**该脱节在生产链上实际造成错值的证据 ⇒ 一律按「**潜伏**」陈述，
  **不得**读作「定位到真实生产事故」。
- **修法**（只改 GL 后端内部头；公共接口头 `descriptor_set.h` / `resources.h` / `rhi.h` 零改动）：
  - `gl_bind_state.h`：新增 `gl_bind_key`（拼键唯一入口，`gl_bind_cached` 一并改用该式子）、`gl_bind_state_set`（直接写条目）、
    `gl_bind_state_erase_key`（按键擦除单条目）、`gl_current_texture_unit`（读 `GL_ACTIVE_TEXTURE`）；并补规则③说明。
  - `gl_resources.h`：构造函数与 `upload_data` 在**「绑」端** `gl_bind_state_erase_key`、**「解绑」端** `gl_bind_state_set(…, 0)`。
    **两端都做**的理由：两端之间存在抛异常点（`to_gl_internal_format` / `to_gl_format` / `to_gl_type`）—— 只做解绑端则异常路径下镜像保留旧句柄。
    **绑端取「擦除」而非写本对象句柄**：镜像无「上下文」维度（进程级单例），写入会把一个**上下文本地**的 GLuint 名字发布进共享 key 空间；
    擦除语义 = 「该绑定点状态未知」⇒ 后继 `gl_bind_cached` 必然未命中。
    **不用 `reset_gl_bind_state()`**：该路径处在 UI 建纹理/上传贴图**热路径**（`glyph_atlas::flush_to_gpu`、`rhi_ui_renderer::create_texture`）上，
    全量失效属无必要的性能退化 ⇒ 只修正 `(texture, target, 当前单元)` 单条目（代价 = 每条路径一次 `glGetIntegerv`）。
  - `gl_texture::unbind` / `gl_sampler::unbind` 登记未绑定（handle 0）：**预防性**（两者**全仓零生产调用者**，非缺陷修复）⇒ 不得据此宣称曾发生错值。
  - **方向安全论证**：镜像值取 `0`（或「无条目」）只会让 `gl_bind_cached` **未命中**而多执行一次真 bind；本轮新增的任何写入**都不产生新的「跳过 bind」路径**。
- **定位与范围口径（重测后修正原登记）**：计划台账登记时点（`f69eb13b`）所记的「**8 处**绕过路径」，经本轮重测实为 **1 处活跃**（`gl_texture` 构造函数；
  `upload_data` 为同类活路径），其余为**零生产调用者**（`readback_pixels` / `generate_mipmaps` / `gl_command.h` 的 `copy_buffer_to_texture` /
  `gl_multi_gpu.h` 的两个 `bind_*`，均**未动**）或**结构安全**（4 个 `bind`/`unbind` 活调用点实测均在 `gl_bind_cached` **之后** ⇒ `bind()` 未改）；
  另 `gl_resources.h` 里 `gl_buffer` 的 **7 组 `glBindBuffer`** 经 Khronos refpage 核实属**非索引**绑定点
  （`GL_UNIFORM_BUFFER` / `GL_SHADER_STORAGE_BUFFER` 等「do not directly affect」其 state）⇒ **与镜像无关，未动**。⇒ **不得**写成「修了 8 处」。
- **新增探针测试**：`tests/rhi/test_gl_bind_state.cpp`（真实 GL 上下文 + 真实 `gl_device` 夹具；4 条用例，真值一律取 `glGetIntegerv`），
  目标 `test_gl_bind_state`（注册于 `tests/rhi/CMakeLists.txt`；须自行定义 `USE_GLFW` —— 该定义在 `mylib_rhi_opengl` 是 `PRIVATE`、不传递给消费者，
  否则 `gl_context::initialize()` 编的是「GLFW 未启用」分支，4 条用例恒**真空跑 PASS**）。
  **三态**：未修（先只加用例、实现未改）`PASSED 0 / FAILED 4` → 修后 `PASSED 4` → 反例（`#if 0` 停用两个写入助手）**恰好 4 条探针变红**、其余不动；逐字节还原后复跑回绿。
- **验证（编排者实测；真机 AMD Radeon(TM) 610M / GL 4.6；MSVC x64 Release；判据只看 stdout 计数）**：`test_gl_bind_state` **4/4**、
  `test_all_gpu --opengl` **16/16**、`test_gpu_c2f` **22/22**（`loss 轨迹 max_diff = 1.49012e-08`，**逐位未移动**）、
  `test_gpu_pooling_backward` **24/24**、`test_gpu_backward_tensor` **18/18**、`test_gpu_pooling` **4/4**；
  `tests/rhi/` 其余目标：GL 侧全部用例 PASSED（exit 0）、`test_dx12_buffer_pool` 4/4、`test_command_queue_triple` 3/3。
  同批 `test_gl_command_batch` 为 **6 PASSED / 1 FAILED**（红 = 池复用**地址身份**断言 `batch_release_reacquire`），经
  「反例态与修复态同为 6/7」+「该用例不构造任何纹理 ⇒ 本轮新增逻辑对其不可达」判定为**既有、与本轮无关**。
  `tests/rhi/test_rhi_dx12` 为 **4 PASSED / 2 FAILED**（`vector_add` / `grayscale_conversion`，DX12 侧**既有**问题；本轮对 DX12 零触碰）。
- **未跑（据实登记，不得写成已跑）**：`test_gpu_cpu_benchmark`（及 DX12 孪生 —— C2f/训练基线目标，与本轮纹理路径无交集）、
  `tests/ui/test_window_ui`（首轮批量运行超时未返回）、`tests/ui/test_window_ui_declarative` 与 `tests/ui/test_html_semantic`（均为**既有** Release 链接失败）、
  `tests/ui/test_theme_animation`（台账既有「窗口动画 crash」）。
- **未修（登记）**：`gl_texture::bind(unit)` 自身仍不登记镜像（现状依赖其两个调用点「先 `gl_bind_cached` 后 `bind`」的顺序 —— 将来新增调用点必须复用该顺序，否则同族脱节复发）；
  镜像仍**无 context epoch**（`g_gl_bind_state` 是进程级单例，多上下文并发互相污染）；「**登记而未曾绑**」的反向缺口（`gl_descriptor_set.h`，只登记不修）；
  3 处 GL 上下文创建点补 `reset_gl_bind_state()` 属层次耦合（窗口层将反向依赖 `gl_bind_state.h`）⇒ 待另裁。

---

## [1.14.34] - 2026-09-18

### 🐛 修复 池化反向全链路（P3 实现 `29b00426` + P3 修复轮 `6510b342`）

> 两块合并进同一版本节：`29b00426`（池化反向修复本体）此前只落台账、未进 CHANGELOG；`6510b342` 是其质量门复审后的修复轮。
> 计划台账详见 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「P3 实施实况」与「P3 修复轮实况」。

**A. 池化反向修复本体（`29b00426`）**

- **GLSL 反向核改核心 CAS 原子加法**：`k_maxpool_backward_glsl` / `k_avgpool_backward_glsl` 原用裸
  `atomicAdd(float)` + `#extension GL_EXT_shader_atomic_float`，在本机驱动（AMD Radeon 610M / GL 4.6 Core，
  三个浮点原子扩展实测均不可用）**编译失败**（`no matching overloaded function found`）⇒ 改为核心
  `atomicCompSwap` CAS 循环（零扩展依赖），dx 缓冲以 `uint` 视图声明（std430 下与 float 同宽同布局）。
- **GPU 前向补齐输出几何（D2）**：`MaxPoolOperator::AvgPoolOperator::forward_device` 在 `run_gpu_forward`
  **之前**用新增的 `derive_out_hw()` 写 `out_h_/out_w_` —— 此前只在 CPU 前向写，fresh 实例恒为 0 ⇒
  反向核 dispatch 组数为 0（**合法空操作、返回 success 的全零梯度**）/ AvgPool 整数除零崩溃；
  且非 2x2 的 AvgPool 通用前向核在 `out_elements == 0` 时恒静默回退 CPU（死码）。
- **GPU 前向后 CPU 反向缓存失效（D3）**：两个 `forward_device` 的 GPU 成功分支清空 `cached_input_`
  （MaxPool 另清 `cached_max_indices_`），并把 `backward()` 门禁收紧为「缓存非空 + 几何就绪」⇒
  MaxPool 走「GPU 前向 → 取回 CPU 缓存 → CPU 反向」这条链时**响亮失败**（argmax 索引无法从 GPU 缓冲反推），
  而不是沿用更早 CPU 前向的陈旧索引静默产出梯度；AvgPool 同链**可用且正确**（CPU 反向只需形状，语义不对称已核实）。
- **新增 `MaxPoolOperator::backward_gpu_tensor` / `AvgPoolOperator::backward_gpu_tensor`**（梯度进、dX 出、全程不出 GPU）
  + 尺寸/形状守卫（dy 元素数 vs 前向几何、`grad_output` 必须有 GPU 缓冲）。

**B. P3 修复轮（`6510b342`，质量门复审后）**

- **B（Important-1，guard-only）MaxPool 反向补「驻留输出缓存同源」守卫**：
  `gpu_operator.h` 的 `run_gpu_forward()` 里 `:78` **先**写 `gpu_input_cache_`、`:81` 才调 `forward_gpu_impl`
  （**时点 `6510b342`**；**时点 `86655b41`** 实测该两行现为 `:95`/`:98` —— 本行两处行号一律按「符号式 `run_gpu_forward()` + 带时点」读），而 `gpu_output_cache_`
  **只在成功分支**写、失败既不清也不置空 ⇒「曾成功过一次 + 本次 GPU 前向失败」时缓存对不同源 ⇒
  反向核用**陈旧 y** 定位 argmax ⇒ 一次原子加都不执行 ⇒ 返回 success 而 dX 全零（陈旧 y 更小时还会越界读），
  而 `dag_trainer` 会把 success 的结果当权威值写回并 `continue`。修法：新增
  `gpu_output_cache_.element_count() != bc*oh*ow` ⇒ `failure(unavailable)`（与相邻「缺前向缓存」守卫同码）。
  **可达性为未复现的推断**（本仓未找到生产者）；**AvgPool 的反向核不绑 y**（只 dy/dx）⇒ 守卫只适用 MaxPool。
- **D（M-6）通用池化前向核「窗口内零个有效元素」与 CPU 参考对齐**：Avg 分支原 `sum / count` 是 `0.0/0.0 = NaN`、
  Max 分支原输出 `-FLT_MAX`，而 CPU 参考均为 `0.0f`（`(count > 0) ? … : 0.0f` / `max_idx == SIZE_MAX ⇒ 0.0f`）。
  GLSL 与 HLSL 各改两处；Max 用 `found` 标志（严格 `>`，与 CPU 同语义）。⚠️ 通用核的 **Max 分支不可达**
  （`MaxPoolOperator::forward_gpu_impl` 只走 2x2 快路径）⇒ **对称修正、零覆盖**。
- **C（顺手修 D4）HLSL 池化反向 CAS 三参 → 四参**：`dx_raw.InterlockedCompareExchange(addr, new_bits, old_bits)`
  （该 API **没有**三参返回式重载，且实参序与 GLSL 相反）⇒ 改
  `dx_raw.InterlockedCompareExchange(addr, old_bits, new_bits, orig)`，即
  `(dest, compare=旧值, value=新值, out 原值)`，与 GLSL `atomicCompSwap(mem, compare, data)` 参数序逐位对齐；
  `asint` → `asuint`。真机 DX12（NVIDIA RTX 5060 / `D3DCompile` `cs_5_1`）实测：**不再报
  `X3013: no matching 3 parameter intrinsic method`**（编译阻塞解除，用例可进入数值对拍阶段）。
  ⚠️ 但**数值仍不对** ⇒ 新登记 **D5**（见下）⇒ **不得**读作「DX12 池化反向已可用」。
- **A（诚实性修正，零行为变化）**：① 更正源码注释/台账里「GLSL 与 HLSL 两侧语义现已同构」这一**过宽表述** ——
  线程映射 / dispatch 组数 / push_constants 三点同构，但 **CAS 助手层面原本不等价**（见 C，含旧→新表述对照）；
  并把「本机驱动两个扩展皆无」改为**中性且限定范围**的表述（不得读成 `atomicAdd(float)` 普遍不可用）；
  ② 台账口径「新增 2 条 D3 判据」更正为「**D2 放置点 + 语义不对称判据**」（AvgPool 的 D3 清空数值上不可观测）；
  ③ 删除 `sync_cpu_backward_cache_from_gpu()` 返回值上的**恒真空断言**（该函数三条路径全 `return true`
  且忽略 `download_from_gpu` 返回值）—— 相关两处改为裸调用（⚠️ **该类断言共三处**：第三处
  `tests/ai/neural_network/test_gpu_pooling_backward.cpp:423` 在 `6510b342` 时点**未一并处置**，
  已由 **P3 勘误轮（2026-09-18，提交 `221a0170`）**按同一风格补处置 ⇒ 本节「两处」只描述
  `6510b342` 的落地范围，**不得**读作「该类已清零」），可观测效果交由紧随其后的 `backward()` 承担；
  ④ GL 扩展探针加 `glew_manager::is_initialized()` 前置校验（无上下文时打印「未探测」，不再输出会被误读的 `no/no/no`）。

**C. 验证（五个目标全绿，既有基线未移动）**

```
test_gpu_pooling_backward : 15/15（新增 3 条：B 守卫 1 + D 空窗口 GL/DX12 2）
test_gpu_pooling          : 4/4（max_diff 全 0）
test_gpu_backward_tensor  : 18/18（原 18 例逐条保持；DX12 池化用例**加回验证后再次撤除**，见 D5）
test_gpu_c2f              : 22/22（loss 轨迹 max_diff = 1.49012e-08，逐位不变）
test_gpu_concat_layout    : 16/16（逐位不变）
```

- 新增用例的可观测签名（非 `max_diff` 孤证）：B = `backward_gpu_tensor()` 返回
  `failure(unavailable)`（`"…前向输出缓存与本次几何不同源（驻留 y 元素数 4 ≠ 16）…"`）；
  D = `nonfinite=0` + `first_mismatch(超容差)=200(n=200)` + `has_gpu()==true`
  （修复前为 `nonfinite=72` / `first_mismatch=0`）。
- 三轮反例实验（`#if 0` / `#else` 逐字节还原原式）：**恰好 1 红 / 2 红 / 2 红**（**用例级**计数），均命中目标用例，
  逐字节还原（SHA256 前后相等 —— ⚠️ 复核时**必须带时点**，见下），事后 grep `#if 0` 与实验块标记零命中
  （测试注释里保留的「反例实验」一词属叙述用词、非临时标记）。
  ⚠️ 第三轮的**打印态**是 18 条 `[ OK ]` + **1** 条 `[ FAILED ]` + **无 summary 行** + 进程退出码 `0xC0000409`
  （avgpool 那条未及打印 FAILED 行）⇒ 「2 红」是**用例级**、不是打印态
  （详见计划台账「P3 修复轮实况」②C3 的 Important-4 勘误）。

**D. 已知问题（新登记，未修）**

- **D5 —— DX12 池化反向：编译已通、数值仍错**。真机 `max_diff = 0.993`(MaxPool) / `0.110778`(AvgPool)
  （同用例的 CPU 回退通道仍为 `0` ⇒ 错在 GPU 核）；把寻址从字节 `idx*4` 改成元素 `idx` 更差（`1.98` / `0.796`）。
  ⚠️ **载重证据口径（P3 勘误轮 2026-09-18 更正）**：用 `gpu_maxabs` **恰为 2 倍** —— `1.986 = 2 × 0.993`、
  `0.221556 = 2 × 0.110778`；AvgPool 反向 `324/324` 元素**全非零差异**且 `first_mismatch = 0`。
  **不得**改用「`n_gpu == 2 × n_cpu` 占满 `144/144`」这类**带 epsilon 的非互斥分类桶**计数
  （`0 ≈ 2×0` 会把 108 个**零元素**计入「2×」桶，且 GL **通过态**行也打印同一个 `108` ⇒ 自相矛盾）。
  ⚠️ **根因 = 未定（P3 勘误轮 2026-09-18 更正，取代原文「推断根因」）**：取证轮的受控探针把原推断**削去/打断** ——
  已**排除/削弱**：① **值路径损坏**（**同一 UAV 视图**下 `Load/Store` 往返**正确**）、
  ② **重复派发 / 线程体重复执行**（每线程恰一次 `InterlockedAdd`，回读得 `asfloat(1)`）；
  **未判别**：CAS intrinsic 在本仓 **UAV 描述符**下的行为。
  ⇒ **口径硬约束**：① **不得**再写「raw/字节地址视图 × 结构化描述符不匹配**就是**根因」——
  「`D3DCompile`/`cs_5_1` 下 typed `RWStructuredBuffer<*>` 家族**没有** `InterlockedCompareExchange`，
  离线实测 `X3088`」（同上；本仓 DX12 的 `storage_buffer` UAV 一律按结构化创建：
  `include/rhi/directx12/dx12_descriptor_set.h:379-381`，`StructureByteStride = sizeof(float)`）
  **仍是候选根因之一**，但不是结论；② **不得**保留「缺陷**专属 `InterlockedCompareExchange` 用法**」的措辞 ——
  源码 CAS 循环逐行复核为**教科书式正确**、**指不出任何错误写法** ⇒ 只能降级为「**缺陷定位于 CAS 原子路径**」；
  ③ **`unverifiable` 附注**：「恰好 2×」可能是「**一次 spurious 重试后才收敛**」的固定点 ——
  已有可判别假设但**未做**：回读 CAS 的 `out original` 序列，或给重试循环加迭代计数；
  ④ 探针 B 对「raw 视图是否生效」**零判别力**（字节地址 `idx×4` 与元素下标/4 在数学上给出**同一个** `81`），
  且「把 `StructureByteStride` 改成 0」的隔离实验改的是**全局**描述符创建 ⇒ 让**所有**结构化核同时失效
  （GL/DX12 全线红）、**无法干净归因** ⇒ 两条**均不构成证据**。
  ⚠️ **「修复方向在 RHI 侧、不在 shader 文本内」已被证伪（P3 勘误轮 2026-09-18 更正）**：取证轮做了受控的
  **shader-only** 变更（CAS 循环 → 普通 `Load/Store` 读改写，**RHI 一行未改**）⇒ 同一几何下 DX12 两条池化用例
  `max_diff = 0 / 7.45e-09`、`20 tests ran / 20 PASSED`。⇒ shader 文本内**存在**能给出正确数值的写法；
  **但**该证据取自**零写竞争**几何（`stride == kernel`：`36 线程 × 1 元/线程 = 36` 与 `36 × 9 = 324`
  两个用例都是**每个输入只被写一次**）⇒ **不能**据此认为一般重叠窗口也适用；RHI 侧的 raw 描述符是
  **充分但非必要条件**；一般重叠窗口下是否存在**正确且原子**的 shader 写法**尚未验证**。
  ⇒ **P4（SPPF GPU 化）的 DX12 前置仍未成立**（原因由「编译不过」变为「编译过但数值错」）。
- 其余只登记项：`gl_shader.h:369` / `dx12_shader.h:651` 编译失败**抛异常**而非返回 false（穿透整个前向/反向，
  本轮实测其后果为测试退出期 `0xC0000409`）；`gpu_operator.h` 缓存失效**单向**（B 守卫的根因，本轮未动基类）；
  `derive_out_hw` 早退静默保留旧值；`[DIAG]` 常驻 INFO 日志；通用前向核 Max 分支零覆盖；
  窗口内全部元素恰为 `-FLT_MAX` 时 Max 仍有精确值级差异。
  **（P3 勘误轮 2026-09-18 新登记）**：① **D3 判据① 由两条守卫「合取」满足** ——
  `MaxPoolOperator::backward` 的门禁（`pooling_operator.cpp:497-503`）与索引长度一致性守卫（`:516-520`）**任一条**
  即可让 `maxpool_gpu_forward_cpu_backward_fails_loudly` 转绿 ⇒ 撤任一仍绿，该用例**不能**单独考核任一条守卫；
  ② 两个新增 `backward_gpu_tensor` 的 dx 分配**硬编码 `LayoutKind::image`**（`:719`/`:724`、`:1122`/`:1127`）
  而旧通道用 `grad_output.layout()`（`:233`/`:238`/`:316`/`:321`）⇒ `LayoutKind::sequence` 会被静默改写
  （与「`sequence` 在池化上零覆盖」同源；**未修**，属行为变动）。
  （两类均已在计划台账「P3 修复轮实况」⑦ 登记。）

---

## [1.14.33] - 2026-09-18

### 🚀 灵枢 · AI 桌面助手 — 后端服务 + 模型选择器 + 对话持久化 + Bug 修复

**新增功能：**
- **AI 后端服务接入**：`llm_chat_service` 实现 `chat_service` 接口，接入 `AI::llm` 多后端框架（OpenAI / Anthropic / MiMo / LMStudio），替换 stub 占位
- **模型选择器**：输入框右侧模型按钮 → 向上弹出列表（滚动，最多 8 条）→ 显示已扫描模型 + "连接新 API" 入口
- **API 配置弹窗**：填入 API 地址 + Key → 自动调用 `/v1/models` 接口拉取模型列表
- **API 配置持久化**：保存到 `api.config`，重启后自动加载
- **对话持久化**：`chat_storage` JSON 持久化（`chat_history.json`），启动时加载会话和消息历史
- **对话文件保存**：每条消息追加写入 `res/message/chat/YYYYMMDD_HHMMSS.txt`（按会话分文件，首次消息时创建）
- **消息气泡动画**：思考中指示器（"灵枢正在思考..."）
- **Ctrl+V 粘贴**：所有 text_input 控件支持 Ctrl+V 粘贴剪贴板内容

**Bug 修复：**
- **中文输入**：调用 `SDL_StartTextInput()` + `SDL_SetTextInputRect()` 启用 IME 支持
- **气泡白条**：label 背景色改为 `alpha=1` 骗过 `apply_theme_defaults()` 不覆盖
- **气泡跨视图**：`chat_area::set_all_visible()` 操作底层控件 `state`，切换视图时正确隐藏/显示
- **弹窗启动误显示**：所有弹窗控件创建时 `set_visible(false)`
- **弹窗定位**：`show_add_popup()` 中立即计算并设置弹窗位置，不再等下一帧
- **`stoi` 崩溃**：`llm_http_client::get()` 重试逻辑中 `stoi` 加 try-catch 保护
- **API 认证缺失**：`llm_http_client` 新增 `set_default_header()`；所有后端（OpenAI/MiMo: Bearer, Anthropic: x-api-key）创建时设置认证头
- **对话路由到 stub**：`on_connect` 回调调用 `set_api_config()` → `reconfigure()` 重建 `llm_client`

**库级修复：**
- `llm_http_client` 新增 `set_default_header()` 方法，暴露底层 HTTP 客户端的自定义请求头能力
- `sdl2_event_converter` 补上 `convert_sdl_modifiers()`，修复 Ctrl/Shift/Alt 修饰键在事件转换中丢失
- `chat_service` 接口新增 `set_api_config()` 虚方法（默认空实现），支持运行时切换 API 配置

**文件变更：**
- 新增：`src/llm_chat_service.h/.cpp`、`src/chat_storage.h/.cpp`、`src/model_selector.h/.cpp`
- 修改：`include/ling_shu/api.h`、`src/views.h/.cpp`、`src/app.cpp`、`CMakeLists.txt`
- 新增：`res/llm_config.json`（默认配置模板）
- 库级修改：`include/AI/client/llm_http_client.h`、`src/AI/client/llm_http_client.cpp`、`include/AI/client/openai_backend.cpp`、`src/AI/client/openai_backend.cpp`、`src/AI/client/mimo_backend.cpp`、`src/AI/client/anthropic_backend.cpp`、`include/UI/Window/backend/sdl2/sdl2_event_converter.h`、`include/UI/Window/control/text_input.h`

---

## [1.14.32] - 2026-09-17

### 🐛 修复 Concat GPU 前向的「非拼接维度」与「形状×元素数」一致性缺口（违约形状曾越界读且静默返回 success）

- **根因（两扇门，同属「越界读 + 返回 success」伤害类，都在 `dim_sizes` 收集循环里放行）**：`ConcatOperator::forward_multi_device` 的宿主侧只按各输入的 `shape[dim_]` 收集 `dim_sizes`，而 GPU 核定位源元素用的 `prefix`/`suffix`/输出尺寸**一律取自 `inputs[0]`**，与其余输入的实际元素数无关 ⇒ ① **形状彼此不一致**（例：in0 `[1,4,6,6]`（`suffix=36`）+ in1 `[1,4,5,5]`（仅 100 元素），dim=1 ⇒ 核内对 in1 取到 `src` 最大 `(0*4+3)*36+35 = 143`，而下标只到 `99` ⇒ **越界读 44 个 float**）；② **形状 × 元素数不一致**（例：in1 声明形状 `[1,4,6,6]`（`prod = 144`）而缓冲元素数只有 100 ⇒ 同样取到 `143 > 99`）。两种形态下算子都**返回 success、输出仍在 GPU**，而 CPU 前向在同形下会以 `concat forward_multi: 输入形状在非拼接维度上不一致` 响亮拒绝 ⇒ **GPU 比 CPU 更宽松**，属同族静默错值。
  - **第二扇门为何绕过反推分支**：声明形状自洽于 `first_shape` 的输入在 `has_shape()` 的形状分支处直接 `continue`，而**全库无任何位置强制** `prod(shape_) == element_count_`（`GpuTensor::set_buffer`/`set_shape` 互不校验、`allocate_gpu_tensor` 只按调用方给的 `element_count` 建缓冲）⇒ 于是绕过唯一能发现「`total % (prefix*suffix) != 0`」的元素数反推分支。
  - ⚠️ **口径（不得写成已证缺陷）**：本项属 **guard-only（防护性）** —— 全库 `set_shape()` 的 35 处调用点均按同一组 B/C/H/W 推导、逻辑自洽，**未找到** shape↔count 不一致的生产者（生产链 concat 的输入全部经 `from_gpu` ⇒ 无 cpu 镜像 ⇒ 回退分支在生产不可达）；修的是「同一伤害类的另外两扇门」，**不是**已发生的越界事故。
- **修法（单一出口，与「非全 GPU」同归口）**：在 `dim_sizes` 收集循环内新增守卫 —— 形状**来源统一**为 `gpu.shape()` → 否则 `cpu.shape()`（两边都无形状信息者原样跳过，仍走元素数反推路径，核内上界恒为 `total-1` ⇒ 结构上不越界）；rank 不等 / 任一非拼接维不等 / `prod(有效形状) != element_count()` 三者一律 `return cpu_fallback()`，由 CPU 前向给出响亮的形状错误。**未新增第二套错误处理**：`cpu_fallback` lambda、shader、push constant 打包一行未改，与本项之前的「非全 GPU」「`dim_sizes` 不自洽」完全共用同一出口。
  - **`prod == 0`（含 0 维的形状）时跳过乘积校验**：安全性依据是**读界论证**（非拼接维已逐维等于 `first_shape` ⇒ 核内可读下标上界恒为 `prod(shp) - 1` ⇒ `prod == 0` 时上界为 `-1` ⇒ **该输入零次读**，选中条件 `c < cum + dim_size` 恒不成立）⇒ 不存在可被越界读利用的通道。⚠️ 曾用的「含 0 维 ⇒ `prefix`/`suffix` 亦为 0 ⇒ `total_elems == 0` ⇒ `allocate_gpu_tensor(0)` 响亮失败」是**假命题**（`prefix * suffix` = 除 `dim_` 外各维之积，0 恰落在 `dim_` 维时二者均 > 0；反例 `shp = {1,4,0,6}`、`dim_ = 2`）⇒ 不得再用。相对审查者建议式 `prod == 0 || prod != count`，本实现**少**一次回退 ⇒ 只表述为「**行为变化更小**（不改动既有退化形状行为）」，**不得**写成「更保守」。
- **测试与三态取证**（`tests/ai/neural_network/test_gpu_concat_layout.cpp` 新增 2 条 GL 夹具用例：`concat_all_gpu_non_concat_dim_mismatch_falls_back`、`concat_all_gpu_shape_count_mismatch_falls_back`；均先做「CPU 参考路径在同形下必须响亮拒绝」的元断言）：
  - **修复前红**：`ok=1 took_shader=1 msg=[<success>]`（越界读 + 静默 success 的**直接观测签名**）、`PASSED 14 / FAILED 1`（第二条用例同形态 ⇒ `PASSED 15 / FAILED 1`），红 = 新用例的 3 处断言（`!ok` / `!took_shader` / 消息子串）。
  - **修复后绿**：`ok=0 took_shader=0 msg=[concat forward_multi: 输入形状在非拼接维度上不一致]`（消息来自 CPU 前向的形状校验）。
  - **两次独立反例实验**（各由独立代理执行，均只停用当轮新增的守卫并**真重编** `concat_operator.cpp`）：① 退回 P2b 守卫原状 ⇒ **恰好 1 条红**（`15/15` → `14 PASSED / 1 FAILED`）；② 退回 I-1 的 `prod` 校验 ⇒ **恰好 1 条红**（`16/16` → `15 PASSED / 1 FAILED`）；两次均以 `edit` **逐字节还原**并复核 **SHA256 相等**（未用 `git checkout/restore/clean/stash`）。
- **实测（本机实跑，MSVC / x64 / Release，全程增量构建、未重新 configure）**：`test_gpu_concat_layout` **16/16**（用例 14 → 15 → 16；9 条 `took_shader=1` 用例仍全部 `took_shader=1`、`max_diff=0 nonfinite=0`，`M3b` 仍 `ok=0`，`[C-mismatch]` 仍 `ok=0 took_shader=0`）、`test_gpu_c2f` **22/22**（`[fanout-gate] loss 轨迹 max_diff = 1.49012e-08`，**逐位不变**）、`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12` 各 **2/2**。
- **基线移动：未移动（逐位不变）**。两 benchmark 首轮 `22.8506`；末轮 CPU `14.4215` / GL `14.7069` / DX12 `15.2509`；GPU 真实 dispatch `20910`；推理对拍 `0.000000`。**机理**：生产链 concat 的形状本就彼此一致（⇒ 第一扇门不触发）、形状与元素数也一致（⇒ 第二扇门不触发）⇒ `cpu_fallback` 调用次数零变化。收尾轮的两笔勘误为**纯注释**改动，重编实跑后两目标计数与关键数值仍逐位相同。
- **文档同步**：`CONTEXT.md`（「已知问题」新增 P2b 条目 + 版本号）、`README.md`（版本号成组校正 + 「最近更新」条目）、`docs/ai_module_dev_log.md` 与 `include/AI/neural_network/README.md`（concat 相关段落追加括号补正，**历史叙述保留**）、`docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md`（「P2b 实施实况」/「P2b 质量门修复轮实况」+ 新增「P2b 复审收尾实况」）。
- **残留（未修，已登记）**：
  - **R-1【Important】`cpu_fallback` 本体对 shape↔count 不一致是盲的**：无 cpu 镜像时会把缺的元素**补 0**、返回「形状自洽的零填充 success」（本轮实测对照 `ok=1 took_shader=0`）。**处置建议**：下载分支重建 `Tensor(shape)` 前校验 `host_data().size() == prod(shape)`，或按 `min(element_count*4, buffer->get_size())` 夹紧 —— 与 P1-R 第 4/6 条**同源，宜合并评估**；修它须动 `cpu_fallback` 本体，**超本轮授权**。
  - **M-2** `dim_ < shape().size()` 对「有形状的输入」已成死条件（冗余但无害，刻意保留作防御）。
  - **M-3** 新用例重复 `run_concat_all_gpu` 的构造样板（DRY），宜与下一次触及该测试文件的改动**合并做**。
  - **M-4** 无 GL 机器上该用例是「真空跑 PASS」而非 SKIP（`debug::test` 无 SKIP 状态）⇒ 无 GL 环境下的 16/16 会**高估覆盖**，报计数时须扣掉环境不匹配的用例。
  - **M-5** 未加 DX12 版用例（审查者判定可接受：守卫位于任何按 `backend()` 分岔的代码之前）。
  - **M-6** 计划节标题「实现提交 `<SHA>`」自指 —— 本版收尾轮已补字面 SHA `4e4d0edd`。
  - **M-7** 新用例未断言 `gpu.has_shape()`（未锁死前提：当前 `share_buffer()` 会拷贝 `shape_`）⇒ 判别力不会静默丢失，但分支会变。
  - **M-8** 守卫触发时不产生 `gpu_path_telemetry` 记录（**不构成静默路径**：守卫一触发，CPU 前向必然也拒绝）。
  - **Minor-3 / Minor-4（本版收尾轮新增登记）**：`prod != element_count` 用 `!=` 比必要式 `> count` **更严** —— 若将来某处为复用更大缓冲而把 `element_count` 填成容量，会**静默多走一次 CPU 回退**（性能退化、非错值）；当前全仓 `set_buffer(` 仅 3 个调用点（`compute_context.h` 1 处 + 测试 2 处）⇒ **无生产者**。新用例的消息子串断言耦合了「必须有 cpu 镜像」这一**人为条件**；**载重断言是 `!took_shader`**，撤掉 cpu 镜像时另两条断言同样会变红（但不改变通过/失败方向）。
  - 实施细节与完整证据（含反例实验与三态原始数值）见 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「P2b 实施实况」/「P2b 质量门修复轮实况」/「P2b 复审收尾实况」。

---

## [1.14.31] - 2026-09-17

### 🐛 修复 BatchNorm 训练态 GPU 前向不清自身 CPU 反向缓存（第 2 个 batch 起的静默陈旧梯度）

- **根因**：`BatchNormOperator` 训练态 GPU 前向是**唯一**「不写自身 CPU 反向缓存」的前向形态（有意为之：避免批量录制批次中途被迫 GPU→CPU 同步）；而 `sync_cpu_backward_cache_from_gpu()` 的快速路径与 `backward()` 的惰性取回入口**都以「`cached_xhat_` 非空」为早退判据** ⇒ 一旦某轮经任一路径取回，缓存永不再失效，该判据退化为**一次性闩锁** ⇒ **第 2 个 batch 起沿用第 1 个 batch 输入算出的 x̂/inv_std/统计量，却对本轮 dy 求导** ⇒ **静默陈旧梯度**（正向输出仍然对，缺陷只在「GPU 前向 → 回退 CPU 反向」这条链上）。正例对照：`conv2d` / `silu` / `C2f` 早已是「每轮前向重置」契约，BN 是遗漏项。
- **修法**（`src/AI/neural_network/operators/batch_norm_operator.cpp`，**13 增 / 0 删**）：训练态 `forward_gpu_impl` 在**两次 dispatch 都成功之后**（`gpu_bwd_buffers_valid_ = true;` 紧邻处）无条件清空 `cached_xhat_` / `cached_inv_std_` / `cached_batch_mean_` / `cached_batch_var_`。
  - **失败路径不清**：失败会让 `forward_device` 回退 CPU `forward(in.cpu)`（失败返回位于清空语句之前），此时保留上一轮缓存才是可用的。
  - **只失效 CPU 缓存、不动 `gpu_*` 驻留缓冲**：`backward_gpu_tensor` 的 `resident_ok` 判定只读 `gpu_bwd_buffers_valid_` + `gpu_xhat_`/`gpu_stats_mean_`/`gpu_stats_var_` 三个 GPU 驻留缓冲、**不读任何 CPU 缓存** ⇒ GPU 反向链的零传输复用不受影响（推理态分支一行未改）。
- **测试与三态取证**：① `tests/ai/neural_network/test_gpu_batch_norm.cpp` 新增共享探针 `check_bn_two_rounds_own_stats()` + 两个用例（GL / DX12-HLSL）——同一 `BatchNormOperator` 实例**两轮不同输入**做 `GPU forward → sync_cpu_backward_cache_from_gpu() → CPU backward`，逐轮与**本轮自己的** CPU 参考组（独立实例、全程 CPU）对拍，含「两轮参考组数值必须不同」**元断言**、长度断言、非有限计数为 0、`max_abs > 0`（防全零假绿）；② `tests/ai/neural_network/test_gpu_c2f.cpp` 的两轮用例**第 2 轮输入换 seed**（把输入域纳入门禁），该提交顺带把注释里引用的算子行号改为提交时点标注（`a03634de` 校正）。
  - **修复前红**：`test_gpu_batch_norm` 第 2 轮 `max_diff = 0.799752`（GL 与 DX12 同值）、`test_gpu_c2f` 两轮用例第 2 轮 `max_diff = 0.787148`（阈值均为 `1e-3f`）；两条用例的第 1 轮均 ≤ `1.2e-07`（**缺陷只在第 2 轮**）。
  - **反例实验**（独立代理直接观测）：把四处清空临时注释掉 ⇒ **恰好这 3 条用例红、其余 24 条全绿**，`dag_fanout` 门禁仍 `1.49012e-08`；还原后三文件 **SHA256 逐字节相同**。
- **实测（本机实跑）**：`test_gpu_batch_norm` **5/5**（原 3 例 + 新 2 例）、`test_gpu_batch_norm_inference` 3/3、`test_gpu_backward_tensor` 16/16（含 `resident_ok` 路径）、`test_gpu_c2f` **22/22**（`dag_fanout` loss 轨迹 `max_diff = 1.49012e-08`）、`test_gpu_concat_layout` 14/14、`test_dag_trainer` 6/6、`test_optimizer` 9/9、`test_gpu_training_e2e` **1/1**、`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12` 各 2/2。
- **基线移动：未移动（逐位相同）**。`test_gpu_training_e2e` `0.247555 → 0.00451149`；两 benchmark 首轮 `22.8506`，末轮 CPU `14.4215` / GL `14.7069` / DX12 `15.2509`；GPU 真实 dispatch `20910`。**机理**：生产链（`DAGTrainer` GPU 反向路径）走 BN 的 `backward_gpu_tensor`，其 `resident_ok` 分支只读 `gpu_*` 驻留缓冲 ⇒ 本项只改变此前**算错**的「GPU 前向 → 回退 CPU 反向」链的取值；CPU 前向路径一行未改。
- **文档同步**：`CONTEXT.md`、`README.md`、`docs/ai_module_dev_log.md`、`include/AI/neural_network/README.md` 的 BN「CPU 反向缓存惰性下载一次」旧口径改为「**每轮前向失效 + 回退时惰性取回一次**」（历史小节以括号补正保留原叙述）；残留项与质量门复审 4 条可选 Minor 登记进 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md`。实施细节与完整证据见该计划的「P2 实施实况」/「P2 质量门修复轮实况」。
- **残留（未修，已登记）**：
  - **I-2【Important】`gpu_bwd_buffers_valid_` 只置真、从无复位**（唯一赋值点 `batch_norm_operator.cpp:471`）—— P2 的**镜像**（CPU 前向不失效 GPU 驻留缓冲）。可达性为「**有限核实、未做运行时复现**」的**推断**，**不得**写成已证事实。
  - **M-4**：无 DX12 设备时新用例是「恒真空跑 PASS」而非 SKIP（`debug::test` 无 SKIP 状态；同文件 GL 用例亦有同类空跑分支）⇒ 无 DX12 机器上「`test_gpu_batch_norm` 5/5」会**高估覆盖**（本机已实证 DX12 真跑）。
  - **M-5**：窄场景（GPU 前向成功而两条取回路径都失败）语义由「旧实现拿到非空**陈旧**缓存 ⇒ 形状匹配 ⇒ 返回 success（**错值**）」变为「`cached_xhat_` 为空 ⇒ `backward()` 形状校验失败」；下游 `dag_trainer.cpp:712-719` 是 `_war` + `continue`（**静默丢弃整个反向**）——**方向正确，但属行为迁移**，日志判读须区分「静默丢梯度」与「静默错值」。
  - **质量门复审 4 条可选 Minor**（本轮**仅登记、未改代码**）：见计划文件「P2 质量门修复轮实况」§7。

---

## [1.14.30] - 2026-09-17

### Changed
- **AI Client 全量重构**: 删除 Ollama 后端、LM Studio 改用原生 API、替换 cpp-httplib 为项目 network 库
- **LM Studio**: 不再继承 openai_client，直接使用 LM Studio 原生 API（`/v1/models`、`/v1/load`、`/v1/unload`）
- **模型发现**: 所有后端支持 `list_models()` 动态拉取可用模型列表
- **HTTP 底层**: `llm_http_client` 从 cpp-httplib 切换到 `network::api::http_client`（项目自有 network 库）
- **SSE 流式**: 新增 `llm_sse_parser` 模块，支持 chunked transfer decoding + SSE 事件分发，自动识别 OpenAI/Anthropic/MiMo 格式
- **运行时集成**: `client_pool` 接入 `runtime::thread_pool`，`llm_http_client` 接入 `MemoryToken`，`factory` 接入 `runtime::registry`

### Added
- `llm_model_info` 类型: 统一模型信息结构，含 `from_openai_json` / `from_lmstudio_json` / `from_anthropic_json` 解析器
- `llm_client::list_models()` 虚方法: 各后端可返回可用模型列表（OpenAI / Anthropic / MiMo / LM Studio）
- `lmstudio_backend.h`: LM Studio 原生后端，支持模型加载/卸载/GPU 层数配置
- `llm_http_client.h`: 统一 HTTP 客户端（基于 `network::api::http_client`），支持同步 POST/GET + SSE 流式
- 配置文件新增 `lmstudio` 区块（含 `gpu_layers` 字段）
- 环境变量 `LLM_LMSTUDIO_BASE_URL`

### Removed
- Ollama 后端（`ollama_backend.h` / `ollama_backend.cpp`）
- cpp-httplib 依赖（从 AI client 模块移除，改用项目 network 库）

---

## [1.14.29] - 2026-09-17

### ✨ 大庚剑阵：新增挂载手势识别按钮 + ORB 后规则检索引擎

- **手势规则检索引擎**（`examples/大庚剑阵/sword_formation.cpp` 匿名命名空间 `gesture_rule` / `gesture_result` / `gesture_rule_engine`）：基于 ORB 关键点分布做手势模糊匹配，处理顺序——① 响应值中位数过滤背景噪声（仅保留 ≥ 中位数 0.8 倍的强特征点）；② 粗网格密度聚类圈出手部区域（取最密格子做手掌种子，种子邻域收集手部点集）；③ 特征提取：指簇数量（手部上半区横向 8 桶统计）/ 横向散布 / 紧凑度（掌心内框占比）；④ 规则表模糊打分（指簇 50% + 散布 25% + 紧凑度 25%，阈值 0.55，取最高分）；⑤ 滞回防抖：连续 5 帧同一手势才提交，丢失 20 帧内保持上次结果
- **手势表**：握拳→SHIELD 剑盾护体、摇滚→DAGENG 大庚剑阵、枪/指→DRAGON 游龙随行、剑指→DRAGON 游龙随行、张掌→LOTUS 莲花现世（对齐原 three.js 原型的 MediaPipe 手势表；预览标注用英文手势名，`cv::putText` 不支持中文）
- **挂载手势识别按钮**：「摄像机」按钮右侧新增 `gesture_btn`——挂载时复用现有相机逻辑（`cam` 为单实例，任意时刻只允许一个相机；相机已打开则直接挂载，否则取扫描缓存第一个设备），卸载后相机保留不影响预览；相机打开逻辑提炼为 `open_camera` lambda 供设备按钮与手势挂载共用
- **sword_painter 手势挂载接口**：新增 `set_gesture_active` / `set_gesture_mode` / `on_gesture_target`；手势激活时优先于鼠标控制剑阵模式与目标（手部质心 → 窗口坐标映射为剑阵中心）
- **主循环相机帧处理重构**：帧获取与 ORB 检测只做一次（预览显示与手势引擎共用），手势引擎在 ORB 之后运行；预览窗口可见时才上屏 RGB；相机停止时立即交还鼠标控制权
- ✅ **验证**：MSVC 编译通过（示例 `example_dageng_sword_formation`）
- **文档**：新增示例文档 [examples/大庚剑阵/README.md](examples/大庚剑阵/README.md)（按钮位置 / 手势表 / 引擎原理要点）；主 README、CONTEXT 同步

---

## [1.14.28] - 2026-09-17

### ✨ 新增 examples/灵枢 · AI 桌面助手示例 + 修复 scene 焦点释放缺失

- **灵枢示例**（`examples/灵枢`）：WindowUI 控件层复刻 `code.html` 设计稿（软件名纠正为「灵枢」，设计稿 MiMo Studio 为误写）。五视图（对话/任务/Claw/技能/知识库）+ 顶部导航 + 自绘标题栏；自定义「灵枢 Light」米色主题注册为全局主题；数据全部经 `ling_shu::api.h` 五个服务接口（stub 占位），【AI 接入点】标注推理接入位置；CMake 输出 `build/bin/<配置>/灵枢/` 并复制示例 res 与 MSVC 运行时
- **库修复**（`include/UI/Window/scene.h`）：`handle_event` 在 `mouse_button_down` 时对未命中的聚焦控件调用 `set_focused(false)` —— 此前仅 TAB 导航会失焦，导致 text_input 点击其它控件后焦点高亮永不退出
- **踩坑记录**：① `scene::on_enter()` 忘记调用 → 场景 inactive → 窗口空白（window_ui 手册已有记载，本次实战再次验证）；② `color::transparent()` 作按钮 normal_bg 会被回退为主题强调色，表现为控件空闲"黄色高亮"，应使用具体颜色
- **补充修复**：① 窗口 resize 重排改用 `scene::add_declarative_relayout`（同 大庚剑阵；ui_context 的 window_resize 事件监听不保证携带窗口尺寸数据，实测不触发重排）；② 任务工作区"已加载/已引用"标签纳入 relayout 定位（此前 bounds 保持默认值，显示在左上角与标题栏重叠）；③ 新增 `tools/click_shot.ps1` 点击+截屏诊断脚本

---

## [1.14.27] - 2026-09-16

### 🐛 修复 Concat 全 GPU 输入时前向静默算错值（两处根因）+ 宿主 silent-drop 收敛到单一回退出口

- **根因（旧 kernel 两处错，GLSL/HLSL 各一份）**：① **写侧枚举错** —— 旧实现把输出线性下标按「每个输入占一段连续 `gid`」枚举（`chunk = ds_i * suffix`、`local = gid - acc`），等价于输出布局 `[i][p][c_i][s]`（`i` 最外层）；而 CPU 参考（`concat_operator.cpp` 的 `forward`/`backward`）布局是 **`[p][c][s]`**（`p` 最外层、`c` 跨输入连续、`out_offset` 只体现在 `c` 上）⇒ `prefix > 1` 时后 `(1 - 1/prefix)` 段**从未被写入**（`prefix == 1` 时两种布局恰同形，故长期未暴露）；② **读侧索引错** —— `uint src = row * uint(prefix) + col;`（GLSL 原 `:74`、HLSL 原 `:156`）。⚠️ 历史上被记为「代理判定应为 `row * suffix + col`」的修法**只在 `prefix == 1`（`p == 0`）时成立**（此时它等价于 `local`），照该式改会**只修一半**。
- **修法（按 CPU `[p][c][s]` 语义重写两份 kernel）**：`p = gid / (total_dim * suffix)`、`c = (gid / suffix) % total_dim`、`s = gid % suffix`，再按累积和定位输入 `i`（`cum_i <= c < cum_i + ds_i`），最终 `src = (p * ds_i + (c - cum_i)) * suffix + s`；`num_inputs <= 0 || suffix <= 0 || total_dim <= 0` 提前 return。push constant 的 `push_constant_1_N` 命名与槽位数保持不变（**未**触碰 P7 的命名迁移）。
- **修复轮追加（质量门复审 I1–I3 / M1–M7 十条，`fb58228f` + `71ad9837`）**：① 宿主 `dim_sizes` 不自洽时收敛到**单一 CPU 回退出口**（`cpu_fallback` lambda）—— 旧式的 `all_gpu = false; break;` 是门禁判断**之后的死赋值**（此后无读取）⇒ 缺 shape/host 的输入会被**静默丢弃**（返回 success、输出仍在 GPU、只拼了前几个输入）；② push constant `[2]` 由**死槽位** `prefix` 改为宿主在**唯一打包点**算出的 `total_dim`，核内 `O(N)` 求和循环与 `dim_size_at()` 一并删除（8 路 `dim_sizes` 改数组字面量）；③ GL/HLSL 变体**拆名**为 `concat_forward_gl` / `concat_forward_hlsl`（`set_shader` 的缓存键只有 `name`，同名会在「不 shutdown 就地切后端」时静默复用另一后端的管线）；④ 3 个此前**空转**的既有用例补 `else` 分支（恒 `from_cpu` 输入 ⇒ 输出 `has_gpu() == false` ⇒ 原对拍整段从不执行）、6 处 `DEBUG_EXPECT_LT(max_diff, …)` 硬化（框架该宏先比字符串 ⇒ `"105" < "1e-05"` 字典序为真、属盲断言）。
- **可复现证据口径（重要）**：只用 **`first_mismatch`（A/B1/B2/B3 = 36/36/3/1）** 与 **`prefix == 1` 用例的 `max_diff = 105`**（`[36]` 期望 36 实得 1）。`prefix > 1` 用例的 `max_diff`（`1287`/`860`/`1005`）**不可复现、不得再引用**：旧式写入判据 `if (gid < acc + chunk)` 的窗口是**全局 `gid`** ⇒ 后段从不写入 ⇒ 读回的是**未初始化缓冲的残留**（随缓冲池/分配器状态变化）；`prefix == 1` 时窗口恰好覆盖全量，故只有 `105` 是确定值。
- **实测**：`test_gpu_concat_layout` **14/14 PASSED**（用例 11 → 14：新增 3 输入全 GPU 用例 = 生产同形 `[2,2,3,3]+[2,3,3,3]+[2,4,3,3]` dim=1，GL + DX12/HLSL 真跑非 SKIP；`took_shader` 断言保证不空转）、`test_gpu_c2f` **22/22**（`dag_fanout` 门禁 loss 轨迹 `max_diff = 1.49012e-08`，与改前逐位相同）、`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12` 各 **2/2**、`test_gpu_training_e2e` **1/1**（`0.247555 → 0.00451149`）、`test_dag_trainer` **6/6**。反例实验：仅回退 GLSL 主体 ⇒ 恰 4 个新 GL 用例红；仅回退 HLSL 主体 ⇒ 恰 2 个 DX12 用例红（证明 HLSL 分支真被执行）。
- **基线移动（30 轮训练末轮 loss）**：CPU `14.4215`（**不变**，CPU 语义未动）/ GL `13.8194 → 14.7069` / DX12 `15.1286 → 15.2509`；首轮 `22.8506` 三后端仍一致；GPU 真实 dispatch `20910` 不变。⇒ **GL 改前「更低」不是更优，而是 concat 静默错值下的假象**（改后 GL 与 CPU 的差距反而缩小）。⚠️ **不得**把「DX12 与 CPU 的差距从 `0.707` 增到 `0.829`」写成「更正确」的证据 —— 差距变大只说明 DX12 侧数值被修正后与 CPU 分离，与「哪个更可信」无关；本轮**不下性能结论**（计时受并发负载污染，仅取数值）。
- **文档同步**：`CONTEXT.md` / `README.md` / `docs/ai_module_dev_log.md` / `docs/开发手册/ai/neural_network/README.md` 的 concat 缺陷状态由「未修」改为「已修 1.14.27」并同步引用数值；复审新发现（非拼接维度不校验、结构性恒等对拍、shader 缓存键只认 `name` 等 6 条）登记进 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「接续任务」队列。实施细节与完整证据见该计划文件的「P1 实施实况」/「P1 修复轮实况」。

---

## [1.14.26] - 2026-09-16

### 🐛 修复 `Optimizer::add_parameters` 清空语义（此前训练只有拓扑序末位算子在学）

- **根因**：`src/AI/neural_network/training/optimizer.cpp` 的 `add_parameters` 首行即 `params_.clear(); state_.clear();`，而 `DAGTrainer`（`dag_trainer.cpp:301-302`）与旧 `Trainer`（`trainer.cpp:169-175`）都在算子上**循环调用**它 ⇒ 每次调用都把上一次的登记清掉 ⇒ 循环结束后 `params_` 只剩**拓扑序末位算子**的参数（YOLOv8 上即 backbone/neck 全不学习、几乎只有 DETECT 头在拟合）
- **修法**：改为**累加注册**语义（删除 `clear()` 两行、保留逐项 null 检查与 `push_back`），并同步 `optimizer.h` 的**使用约定 + 接口注释**，把「可多次调用、既有登记不清空」写进契约；两个调用点（`dag_trainer.cpp` / `trainer.cpp`）**零改动**即被一并修好；**未**新增 `reset_parameters()` —— 开工前 `grep -rn "add_parameters" src include tests` 复核，无任何调用方依赖「清空」语义（YAGNI）
- **验收（原判据已证伪，改用两条）**：原判据「`test_gpu_training_e2e` 的 loss 必须随轮次变化」**零区分力** —— 该图链实为 `dense1→relu1→dense2`，拓扑末位是**带参**的 `dense2` ⇒ 修复前后 loss 本来就在动（`0.247555 → 0.00450787`）。改用：① **算子级直接断言**（`test_optimizer` 新增用例：同一 `Optimizer` 连续两次 `add_parameters` ⇒ 两个参数都更新）；② **无参末端图的端到端旁证**（`test_dag_trainer` 新增用例：纯 CPU 的 `dense1→relu1`，拓扑末位 `relu` 语义无参 ⇒ 修复前 loss 与权重**双逐位不变**）。两条判据均满足「修复前红 / 修复后绿 / 反例实验红」三态闭环
- **实测**：`test_optimizer` **9/9**、`test_dag_trainer` **6/6**、`test_gpu_c2f` **22/22**（loss 轨迹 `max_diff = 1.49012e-08`，即 1.14.24 记录的 `2.98e-08` 在「全部参数参与更新」后的重测值）、`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12` 各 **2/2**
- **基线移动（重要）**：`test_gpu_training_e2e` 由 `0.247555 → 0.00450787` 变为 `0.247555 → 0.00451149`；三后端 benchmark 末轮 loss 由「三后端 4 位小数同为 `14.2169`」变为 **CPU `14.4215` / GL `13.8194` / DX12 `15.1286`** ⇒ 旧基线数值与「三后端同值」旁证一并失效
- **副作用三件套（作用域由「末位算子」扩到「全部参数」）**：① `max_grad_norm` 现由**全网**梯度范数参与计算裁剪比例（`Optimizer` 本就声明为全局裁剪，此前因注册表只剩末位算子而被架空）；② `weight_decay` 的覆盖面扩大到全部参数；③ Adam/AdamW 的 `st.t` / `m` / `v`（时间步与矩估计）同样作用于全部参数。⚠️ 其中「`max_grad_norm` 此前几乎不触发」属**未验证推断**（旧口径是否触发取决于末位算子自身的梯度范数，未实测）⇒ **不得**当作已证事实引用
- **对下一位排查者的提示**：本项目仍挂着未结的「GPU 多图大 batch 收敛震荡」（见 `CONTEXT.md`「已知问题」）—— 梯度裁剪与权重衰减的**作用域**恰在同一窗口发生变化，勿把该窗口前后的数值/收敛差异全部归因于 GPU 链路
- **文档同步**：`CONTEXT.md` / `README.md` / `docs/ai_module_dev_log.md` 的缺陷状态与引用数值同步为本节口径；实施细节与完整证据（含反例实验）见 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「P0 实施实况」

---

## [1.14.25] - 2026-09-15

### 📋 神经网络分支架构审查 + 下一步路线图

- **架构审查**（仅 `AI/neural_network/` 分支，旧 `AI/network/` 已停止维护）：
  - 当前定位：**单任务 CNN DAG 训练框架**，YOLOv8 目标检测
  - 已完善：DAG 构建 + 算子注册表 + CompositeOperator + GPU/CPU 混合数据流 + GPU 常驻前向/反向 + 训练流水线 + 静默回退可见化
  - MoE（Mixture of Experts）：**0%**，无 Expert/Gating/Router/LoadBalancingLoss
  - 多任务学习：**0%**，`NetworkConfig` 只支持单 loss，无多梯度回传
  - 混合架构（CNN+Transformer）：**~25%**，布局抽象 + 适配器骨架已就位，但缺 LayerNorm/FFN/PE/Dropout/Residual 等 Transformer 标准组件，且 Attention 无 GPU 实现
- **下一步路线图**（优先级：混合 > 多任务 > MoE）：
  - **P1 混合架构完善**：补齐 Transformer 组件（LayerNorm/FFN/PE/Dropout/Residual）→ TransformerBlock 复合算子 → Attention GPU 加速 → 混合管线配置示例与测试
  - **P2 多任务学习**：扩展 `NetworkConfig` 支持多 loss + 多 head + 任务权重 → `DAGTrainer` 多梯度回传 + 辅助监督点
  - **P3 MoE 架构**：Expert/Gating/TopK Router 算子 → MoELayer 复合算子 → Load Balancing Loss
- **文档更新**：`docs/ai_module_dev_log.md` §18、`CONTEXT.md` 新增架构审查节 + 待完成路线图

---

## [1.14.24] - 2026-09-15

### 🚀 C2f 复合算子 GPU 前向+反向 + DAGTrainer 反向设备感知路径 + 静默回退可见化

- **新增两个配置驱动 GPU 原语**：`_channel_slice`（通道区间拷贝，区间外置零）与 `_elementwise_add`（`out = a + b`，非有限值置 0 —— GPU 加法 shader 自带 `isnan/isinf → 0`），经 registry 注册、`create_sub` 构造，**不加入 `subs_`**（避免污染 `parameters()`/`init_params`/`sync` 的遍历语义）
- **`GpuOperator` 新增 `backward_gpu_tensor`**（GPU 张量进出，梯度不出 GPU）：conv2d / batch_norm / silu 已实现；`C2fOperator` 改为 `CompositeOperator + gpu::GpuOperator` 多继承并实现 **GPU 驻留前向与反向**（cv1 → chunk → bottleneck → cat → cv2 全链子算子委托，唯一 CPU 边界是参数梯度）
- **`DAGTrainer::backward_once` 新增「GPU 常驻反向路径」**（设备一致性契约）：GPU 算子读上游梯度优先取 GPU 数据（零传输）→ 缺失则自行从 CPU 侧上传一次 → 两侧皆无则落到既有 CPU 路径（不静默 continue、不报错）；CPU 侧取值改 `get_as_cpu`（CPU 优先、缺失从 GPU 取回）；新增「权威标记」与 `TensorRouter::erase_cpu`（**单一权威**：GPU 权威写回必须让 CPU 侧失效 —— 否则 `get_as_cpu` 优先命中残留旧值 ⇒ 静默少累加/丢梯度）
- **静默回退可见化（S7）**：新增 `include/AI/neural_network/compute/gpu_path_telemetry.h` + 同名 `.cpp`，按 **(算子, 类别)** 去重、**首次 `_war` 打印 + 其后仅在 2 的幂次提示**（对数级日志）；埋点 5 类：conv2d / batch_norm / silu 的 `forward_device` 失败回落、**`C2fOperator` 内部的 `if (!want_gpu)` 回退**（DAG 层观察不到的盲区）、框架层（`dag_trainer.cpp` 4 处 + `inference_engine.cpp` 2 处）。控制流零改动，且计数可被测试断言
- **验证**：`test_gpu_c2f` 由 12 → **22 个用例**（含 fan-out DAG 的 CPU vs RHI 运行时门禁：计数门 `gpu_resident_backward_attempts("conv2d") == 64` + loss 轨迹 `max_diff < 1e-4`，并已用两次反例实验证明其区分力）；GL benchmark `GPU 真实 dispatch 次数` **11190 → 20910（+87%）**，同一次测量中 CPU 30 轮 loss `22.8506 → 14.2169` 与改动前逐位相同（CPU 路径零回归）；回归 `test_dag_trainer` 5/5、`test_yolov8_loss` 15/15、`test_gpu_training_e2e` 通过
- **口径修订**：原记录「1.14.20 训练 CPU/DX12 loss 均 22.8506→14.2169」曾被当作 GPU 链路通过的依据 —— **两端 4 位小数完全相同恰是 GPU 未有效参与的旁证**，不再作为证据；改用「dispatch 计数 / GPU 利用率上升 + 端到端优于 CPU + loss 稳定下降」口径。端到端性能复测由使用者空闲时执行
- **本轮实测发现的两个既有缺陷（① 1.14.26 已修、② 1.14.27 已修；已登记 CONTEXT「已知问题」与计划台账）**：① `Optimizer::add_parameters`（`optimizer.cpp:20-22`）每次调用都 `params_.clear()`，而 `DAGTrainer` 在算子上**循环调用**它（`dag_trainer.cpp:301-302`）⇒ **只有拓扑序末位算子的参数被更新**，且任何 loss 轨迹门禁都无法观测上游参数梯度错误 —— ✅ **已修（1.14.26，实现提交 `3d451ede`，见上方 [1.14.26] 节）**；② Concat 的 GPU 前向（**全部输入在 GPU** 时走 shader）静默算错值（`gpu/shaders/concat_shader.h:74` 的 `row * prefix + col`，实测 `max_diff=105`；⚠️ 当时记的「正确式应为 `row * suffix + col`」只在 `prefix == 1` 时成立）—— ✅ **已修（1.14.27**，实现 `382782b9` + 修复轮 `fb58228f`/`71ad9837`，见上方 [1.14.27] 节**）**

---

## [1.14.23] - 2026-09-15

### ⚡ CV ORB 封装优化重构（OrbDetector 复用实例 + 均匀网格 + CLAHE/LSD + FLANN 匹配）

- **新增 `OrbDetector` 类**（`include/CV/algo/orb.h` / `src/CV/algo/orb.cpp`）：内部复用 `cv::ORB` 实例与灰度 Mat 缓冲（`gray_buf_`），适合逐帧调用（避免每帧重建检测器）；构造函数接收 `OrbConfig`；类名驼峰、函数/变量蛇形
- **`OrbConfig` 参数最大化穿透并面向低纹理 + 均匀遍布调优**：`fast_threshold` 默认 20→10；新增 `score_type`（`cv::ORB::ScoreType`，默认 HARRIS）；新增 `uniform_grid=true` / `uniform_grid_cell=32` 网格分桶均匀筛选（桶内 response 降序 + 贪心 NMS，替代原 O(K·M) 全局 NMS，特征点不扎堆）
- **配置驱动可选功能（默认关闭零开销）**：`clahe_clip > 0` 启用 CLAHE 预处理（低纹理检出增益，`clahe_tile` 默认 8）；`enable_lsd=true` 启用 LSD 线特征检测（OpenCV 4.5.4+ 主库，仅输出线段不含描述子，`OrbResult` 新增 `line_segments` 字段 `std::vector<cv::Vec4f>`）
- **遮罩穿透**：`detect_and_compute` / `detect` 新增 `mask` 参数（默认空 = `noArray`）
- **新增 `orb_match_flann(desc1, desc2, ratio_thresh=0.75f)`**：FLANN + LSH 索引近似最近邻匹配（LshIndexParams 12/20/1，要求 CV_8U 描述子，KNN k=2 + Lowe ratio test），大规模特征时优于 BFMatcher
- **日志去重**：`OrbDetector` 记录 `last_logged_count_`，仅检出数量变化时打印 `MES::_log`，避免逐帧刷盘
- **向后兼容**：便捷自由函数（`orb_detect_and_compute` / `orb_detect` / `orb_match` / `orb_match_good`）保留原签名（cfg/mask 带默认值），内部转发 `OrbDetector`；`examples/大庚剑阵` 单参调用无需改动
- **测试扩充**（`tests/cv/test_cv_orb.cpp`）：新增合成低纹理图基准（检出数、耗时、4x4 网格覆盖均匀性统计）、CLAHE+LSD 配置验证、三种匹配（BF/good/FLANN）一致性验证、复用实例 10 次调用稳定性验证；摄像头演示改用 `OrbDetector` 复用实例
- ✅ **验证**：MSVC Release 编译通过；`test_cv_orb` 运行通过（默认配置稳定检出、BF=good=16、FLANN=15、复用实例 10 次结果稳定）；`examples/大庚剑阵` 编译通过无改动

---

## [1.14.22] - 2026-09-13

### ✨ CV 模块全量重构（CV_frame → CV）

**重构目标**：将 `CV_frame` 模块从 header-only + 命名混乱 + 裸指针状态重构为统一命名规范、头源分离、`result<T,E>` 错误处理、RAII 内存安全的规范化子库。

#### 模块结构（13 个 Task）

| 子模块 | 目录 | 说明 |
|--------|------|------|
| 入口 | `CV/cv.h` | 聚合所有子模块公共头文件 |
| 错误码 | `CV/error.h` | `cv_error` 枚举（success=0 起始） |
| Concepts | `CV/concepts/` | ReadableImage/ContiguousImage/GpuImage/CvMatAdapter |
| Scaling | `CV/scaling/` | Lanczos 插值 + CAS 锐化 + 图像缩放（Mat 层 + Concept 泛型层） |
| Interpolation | `CV/interpolation/` | 光流法帧插值 + 场景切换检测 |
| Hash | `CV/hash/` | aHash/dHash/pHash/颜色直方图 + 数据库 CRUD + 素材库 |
| GPU | `CV/gpu/` | RHI OpenGL/DX12 compute shader 后端 |
| Camera | `CV/camera/` | CameraBase + RgbCamera（OpenCV VideoCapture） |
| Capture | `CV/capture/` | ScreenCapture（DXGI Desktop Duplication）+ ComPtr RAII |
| Algo | `CV/algo/` | Felzenszwalb 图像分割 + ORB 特征检测 |
| IO | `CV/io/` | stb_image load/save |

#### 关键变更

- **命名规范**：类名 CamelCase（`GpuBackend`/`RgbCamera`/`ScreenCapture`）、函数 snake_case、成员 `m_` 前缀、命名空间 `CV::子模块`
- **错误处理**：所有公共 API 返回 `mylib::result<T, cv_error>`，不抛异常
- **双层 API**：Mat 层（.h 声明 + .cpp 实现）+ Concept 泛型层（template inline）
- **头源分离**：所有非 trivial 函数从 header-only 拆为 .h + .cpp（含 659 行 screen_capture）
- **内存安全**：裸 `new/delete` → `unique_ptr`（RgbCamera）；D3D11/COM 裸指针 → `ComPtr<T>` RAII（ScreenCapture）
- **删除**：`include/CV_frame/` 整目录、`src/CV_frame/`、`src/cv_frame_gpu/`、`yolo/`、`stb_image_frame/`
- **ORB 新增**：`CV::algo::orb_detect_and_compute`（含 NMS 后处理）、`orb_match`、`orb_match_good`（Lowe ratio test）
- **大庚剑阵集成**：摄像头预览插入 ORB 特征检测标注（`drawKeypoints` 绿色关键点）

#### 测试

| 测试 | 用例数 | 结果 |
|------|--------|------|
| test_cv_scaling | 5 | ✅ PASSED |
| test_cv_hash | 4 | ✅ PASSED |
| test_cv_interpolation | 3 | ✅ PASSED |
| test_cv_algo | 2 | ✅ PASSED |
| test_cv_orb | 1（交互演示） | ✅ PASSED |
| test_cv_io | 1 | ✅ PASSED |
| **合计** | **16** | **100% PASS** |

#### 文件变更统计

- 新建：28 个文件（19 头文件 + 9 源文件 + 6 测试）
- 删除：52 个文件（旧 CV_frame 整目录 + yolo + stb_image_frame + 旧测试）
- 净减少：~7000 行（删除冗余 header-only + yolo 冗余代码）

---

## [1.14.21] - 2026-09-13

### ✨ WindowUI 原生控件扩充（color_picker / image_popup）+ 事件链路修复 + 大庚剑阵原生 UI 重做

- **新增 `control::color_picker`**（`include/UI/Window/control/model/color_picker.h`）：HSV 选色控件（色相环 + SV 方块 + 预览条），纯图元绘制后端无关；`on_change(h,s,v)` 实时回调，`hsv_to_rgb` 公开静态工具；源自大庚剑阵手绘调色盘下沉
- **新增 `control::image_popup`**（`include/UI/Window/control/model/image_popup.h`）：弹出式图片窗口（标题栏 + 关闭按钮，图片等比缩放 fit 居中）；`set_image_rgb/rgba` 喂图，内部 rgba8 纹理尺寸变化才重建、否则整块 `update_data`（相机实时帧每帧一次上传）；`on_close` 回调，仅隐藏可复用；两者均已注册进 `scene.h` 工厂与 `control_type` 枚举
- **修复 标题栏吞左键抬起事件**（`src/ui_core/window_titlebar.cpp`）：原实现对全窗口 `mouse_button_up` 无条件返回 true，导致内容区所有按钮 `on_click` 永远无法触发（滑块等 down/move 驱动控件不受影响）；现仅在标题栏实际参与交互（拖拽/自身按钮按下）时消费
- **修复 label 默认不透明背景**（`include/UI/Window/control/model/label.h`）：`apply_theme_defaults` 把 `a==0` 透明哨兵回填为不透明主题背景色；现渲染前判定是否显式设置过背景，默认完全透明（`bg_color` 半透明文本 alpha 混合本就支持）
- **canvas 默认不消费鼠标事件**（`include/UI/Window/control/canvas.h`）：canvas 是被动绘制面，避免整块画布吞掉点击遮挡同 scene 其他控件；交互需求仍走 `set_on_event` 自行消费
- **标题栏按钮符号加宽**（—/□/× 线宽 2→3、尺寸加大）：GL 后端下 1~2px 图元因半像素对齐丢失（见反模式 23）
- **examples/大庚剑阵 原生控件重做**：HUD 全部改用原生 label/button/slider/color_picker（手绘 overlay 层删除）；动画本体保留 canvas 模式 B（`sw_framebuffer`）；新增「摄像机」按钮——扫描设备（VideoCapture 0~5 探测）→ 设备列表 → `CV::RGB_Camera` 采集（线程池驱动）→ `image_popup` 实时预览（BGR→RGB）；CMake 新增 `mylib_CV` 依赖
- **examples/大庚剑阵 摄像机扫描异步化**：设备扫描投递线程池后台执行，点击「摄像机」立即展开列表区域不阻塞 UI，主循环轮询完成标志并驱动「扫描中...」转圈动画；扫描结果缓存（`cam_devices` + 互斥保护），设备列表新增「刷新」按钮触发重新扫描
- ✅ **验证**：示例编译通过、运行 5 秒无崩溃；控件点击/拖动/悬浮链路经合成事件诊断程序与真机验证

---

## [1.14.20] - 2026-09-13

### 🐛 神经网络 DX12 批处理悬垂缓冲崩溃修复（Access violation - no RTTI data!）

- **现象**：`test_gpu_cpu_benchmark_dx12` 训练与推理两端均在首个 forward 的批尾提交处崩溃，测试框架捕获为 `Unexpected exception: Access violation - no RTTI data!`——实为 MSVC `std::__non_rtti_object`，由 `dynamic_cast` 作用在**已析构对象**上抛出，并非空指针解引用
- **根因（实证定位）**：批处理录制模式下 `compute_shader_dispatcher::record_batch_dispatch()` 把 `bound_storage_buffers_`（**裸 `buffer*`**）快照进**延迟执行**的 lambda；而神经网络分支的 GPU 缓冲经 `compute_context::create_gpu_buffer` → `dx12_device::create_staging_buffer` **直接创建、不经任何缓冲池**，由算子局部 `GpuTensor` 的 `shared_ptr` 独占。算子返回后缓冲对象即被 `delete`，批尾（`end_batch_submit()` 或批内 `flush_batch_if_active()`）执行 lambda 时 `dx12_command_buffer::uav_barrier(buffer&)` 内部的 `dynamic_cast<dx12_buffer*>` 打到悬垂内存 → 抛异常。异常随后逃逸整个前向（`ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 块之外，见"可考量"①）
- **定位证据**（临时打开 `_log` 级日志 + 析构插桩，单次运行内地址对齐）：`uav_barrier enter buf=…E2A9550` 之后立即崩溃，而同一运行中更早已有 `DX12_Staging_Buffer DESTROY this=…E2A9550`——该对象在批尾执行前就已被销毁
- **修复**（`include/rhi/compute_shader.h`，+15/-1）：新增 `bound_storage_buffer_owners_`（`std::vector<std::shared_ptr<buffer>>`），`bind_buffer()` 的 `shared_ptr` 重载在登记屏障目标的同时登记强引用；`record_batch_dispatch()` 快照该强引用集合并捕获进批 lambda，使被引用的 storage buffer **存活至本批执行结束**（同时保证描述符堆中引用的 GPU 资源仍然有效）；`create_and_bind_descriptor_set()` 中随 `bound_storage_buffers_` 一并清空
- **约束**：仅 `shared_ptr` 绑定具备共享所有权可保活；经 `unique_ptr` 绑定者无共享所有权，其批内生命周期仍须调用方自行保证（当前 AI 各路径均走 `shared_ptr` 重载：`gpu_forward_dispatcher` / `gpu_backward_dispatcher` / `Compatible/gpu_dispatch`）
- ✅ **验证**：`test_gpu_cpu_benchmark_dx12` **2/2 PASSED**（修复前两端必崩，exit 0）——训练 CPU/DX12 loss 均 22.8506→14.2169（两后端末轮完全一致），推理融合开/关 GPU/CPU 输出 `max_diff=0.000000`，DX12 真实 dispatch 2250/3450/4650 全部成功；GL 侧回归 `test_gpu_cpu_benchmark` **2/2 PASSED**（`max_diff=0.000000`，覆盖共用的 `compute_shader.h` 批处理路径）；`examples/yolov8_demo` 编译链接通过
- **可考量（本次未改动）**：① `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，任何构造期异常都会中断整个前向而非降级为 `result.error_message`；② 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`），与 GL 侧"池化 + 延迟退役"模型不对称——这是本次悬垂问题得以出现的结构性背景，也是后续对齐方向

---

## [1.14.19] - 2026-09-12

### 📊 神经网络显存监控 + RHI GL 错误捕获链路 + batch=16 大图回归

- **compute_context 接入显存监控**（实现位于 `compute/compute_context_vram.cpp`，GPU 专属编译单元——仅该 TU 引入重量级 GL 头，避免 CPU 侧包含者被拖入 GL 依赖）：新增 `query_vram(vram_info&)` 经 `gl_vram_monitor` 查询；GL 后端 `GL_NVX_gpu_memory_info` 扩展 → DXGI 回退 → 均不可用返回 false；DX12 真实查询挂起，当前返回不可用。`shutdown()` 转发 `release_vram_monitor()` 释放监控器
- **大缓冲分配可观测**：`create_gpu_buffer` 分配 ≥64MB 大缓冲时以 `_log` 级别写盘记录缓冲大小与当前显存水位（used/total MB）；分配失败（显存不足）时以 `_war` 级别输出请求大小 + 显存水位
- **RHI GL 错误捕获与传递链路**：`gl_command` dispatch 前后 `glGetError` 错误转译记录（仅错误路径附带查询各维 `GL_MAX_COMPUTE_WORK_GROUP_COUNT` 上限，辅助定位 0x0501 组数越界类错误）；`gl_descriptor_set` 绑定前置校验；错误文本写入线程局部状态，经 `take_last_error()` 传播至 `compute_shader_dispatcher` 的 `result.error_message`
- **新增回归测试 `yolo_first_layer_batch16_tile`**（`tests/ai/neural_network/test_gpu_conv2d_gemm.cpp`）：B=16、640×640、S=2 首层 conv GEMM（col 单块约 64MB，修复前全量分配约 1.7GB 必炸），核显上 GPU 前向成功、与 B=1 CPU 前向抽样对拍一致——确认 batch=16 大图崩溃已由 1.14.18 切分保护修复

---

## [1.14.18] - 2026-09-12

### 🛡️ 神经网络 GPU 大图切分保护（设备限制感知）

- **RHI device_info 扩展**：新增 `max_compute_work_group_count[3]` 与 `max_storage_buffer_size` 字段；GL 后端真实查询（`GL_MAX_COMPUTE_WORK_GROUP_COUNT` / `GL_MAX_SHADER_STORAGE_BLOCK_SIZE`），DX12 暂填保守默认（真实查询挂起待办）
- **compute_context 设备限制缓存**：新增 `device_limits()` / `max_tile_elements()`（按 SSBO 上限换算单 tile 元素预算，查询失败时 16M 元素兜底），供调度层统一取用
- **conv2d GEMM 路径大图保护**（`src/AI/neural_network`）：col 缓冲从全量 `R * S_total` 一次性分配改为单 tile 复用分配；切分预算按设备限制推导（不再硬编码）；dispatch 组数按 `max_compute_work_group_count` 夹紧。目标：修复 YOLOv8 batch=16 大图 GL 下 `0x1281`（GL_INVALID_VALUE）嫌疑
- **im2col/GEMM shader 适配**：col 索引改为块内局部 stride（配合单 tile col 缓冲布局）；`CompositeOperator::subs_` 访问权限由 private 放宽为 protected（供复合算子子链 GPU 委托访问）

---

## [1.14.17] - 2026-09-12

### ⚡ 神经网络 GPU 权重驻留缓存（DAG 路径零重传）

- **Parameter 版本号**（`basic/parameter.h`）：新增 `version()` / `touch()`，优化器 `dec_inplace` 每次更新递增版本号，作为 GPU 权重缓存的置脏信号
- **Conv2d GPU 权重驻留**（`operators/conv2d_operator.cpp`）：新增 `ensure_params_on_gpu()`，权重/偏置常驻 GPU；版本号、尺寸、布局均未变时零重传，仅优化器更新后重传一次。direct 路径与 GEMM 路径均接入
- **Dense GPU 权重驻留**（`operators/dense_operator.cpp`）：同上，`forward_gpu_impl` 不再每次前向重新上传权重
- **对外接口**：两算子新增 `invalidate_gpu_param_cache()`，供绕过 `dec_inplace` 直接改写权重（如外部加载）的场景显式置脏
- **收益**：推理时每层卷积权重（MB 级）每帧重传 → 仅上传一次；训练时每个优化器步长重传一次（此前每样本每层均重传）
- **BatchNorm 训练态零下载**（`operators/batch_norm_operator.cpp`）：GPU 训练前向不再强制下载 mean/var/x̂（消除批量录制批内同步点）；统计驻留 GPU 成员缓冲，GPU backward 直接绑定复用（x̂/mean/var 零重传）；CPU 反向缓存改为回退 CPU backward 时惰性下载一次（`ensure_cpu_backward_cache_from_gpu_stats()`）
- **修复 Dense GPU backward 既有缺陷**（`operators/dense_operator.cpp`）：GPU 前向 from_gpu 链路未填充 `cached_input_` 导致 backward 必然失败回退 CPU 且读空缓存报"梯度形状不匹配"。修复：① backward 优先复用前向 GPU 输入缓存（零重传，batch 从驻留缓冲推算）；② 新增 `sync_cpu_backward_cache_from_gpu()` 惰性重建 CPU 缓存；③ 前向有 host 镜像时填充 `cached_input_`（与 conv2d 模式一致）
- **SPPF 整链 GPU 驻留前向**（`operators/sppf_operator.cpp`）：继承 `GpuOperator`，`forward_device` 逐子算子委托（conv/bn/silu/maxpool/concat 各自 GPU 核），分支驻留（x0 GPU 缓冲同供 mp1 与 concat，零传输），整链无 GPU→CPU 断流；`sync_cpu_backward_cache_from_gpu()` 下载 x0..x3 并遍历子算子重建 CPU 反向缓存（GPU backward 仍走 CPU 回退路径，行为不变）。C2f 待 GPU 通道切分 shader 后再做
- ✅ **验证**：编译通过；test_gpu_batch_norm 3/3、test_gpu_dense 2/2、test_gpu_training_e2e 通过（loss 0.2476→0.0045，450 dispatch）、test_yolov8 5/5（gl_train 含 SPPF GPU 链）、test_gpu_data_flow 5/5、test_yolov8_variant 4/4；test_gpu_cpu_benchmark 对拍验收

---

## [1.14.16] - 2026-08-25

### 🖼️ 训练集 Batch 预览优化（动态网格布局）

- **移除旧预览**：删除 `full_trainer::run()` 中训练前只执行一次的静态预览块（仅显示前 4 张横向拼接）
- **新增 `core::image_save_router::draw_batch_preview()`**：在 `core/image_save_router.h` 中新增静态方法，接收当前 batch 的图像和标注，动态计算 `ceil(sqrt(N)) × ceil(sqrt(N))` 网格，将所有图片紧凑排列到 640×640 窗口内
- **位置转移**：预览刷新从训练前一次性执行 → 每个 batch 数据加载后、训练前刷新，实现每轮 batch 都能实时看到当前加载的训练集内容
- **网格布局**：根据 batch 实际图片数量动态计算 rows×cols，每张图 CHW float → BGR uint8 后缩放到单元格大小，标注框跟随绘制，边界裁剪防溢出
- ✅ **验证**：编译通过；OpenCV 不可用时静默跳过

---

## [1.14.15] - 2026-08-24

### 🐛 YOLOv8 GPU 多图 batch>1 训练诊断与修复（DX12/OpenGL）

- **根因**：Task 10 批量命令处理下 activation/bn 反向 shader 录制未同步执行（梯度断链）；DETECT head 前向输出布局"scale 外层"与 per_sample 连续均分"sample 外层"假设冲突（样本错位）——两层 bug 叠加，batch>1 时 loss 恒挂 22-26 / dfl 爆高 50-66
- **修复 1：反向批处理同步**（`gpu_backward_dispatcher.h`）：`dispatch_activation_backward_gpu`（L1841）与 `dispatch_bn_backward_gpu`（L2000）返回前补 `flush_batch_if_active()`
- **修复 2：ReLU6→官方普通 ReLU**（全部 7 处，无 6 上界）：CPU `activate.h` + 全部 GPU shader（`activation_forward/backward_dx/gl.h`、`conv2d_forward_dx/gl.h`）统一 `max(x,0)` / `(x>0)?g:0`
- **修复 3：conv2d backward batch>1 分块鲁棒性**（`gpu_backward_dispatcher.h`）：buffer 有效则强制 `download_from_gpu` 刷新 host；删除重复 `/= batch`
- **修复 4：NaN 防御**（`yolov8_network.h`）：`sanitize_nan_inplace` + `clip_gradient_inplace` 先 sanitize 再裁剪 + 各 GPU 链路梯度下载后 clip
- **修复 5：诊断插桩**（`yolov8_network.h` `forward_gpu_sequential`）：DET-FWD/SPLIT-DIAG 打印（`is_gpu_cpu_debug_enabled` 下）
- **修复 6：学习率缩放修正**（`api/network.h` `train_loop`）：基准由硬编码 `BASE_LR=0.01` 改为用户配置 `cfg.learning_rate`
- **修复 7：DETECT head batch>1 前向输出布局冲突**（`yolov8_network.h`，约 L3323-3393）：组装循环"scale 外层"与 per_sample 连续均分"sample 外层"假设冲突，batch>1 时样本错位。修复：引入 `per_sample_detect(batch_size)` 容器按样本收集，si 结束后拼接为 sample 外层 gpu_output；DET-FWD 诊断移至拼接后。修复前 batch=4 样本 SWAP，修复后全部对齐（test_yolov8_batch_nan 跨样本块 MSE 对拍全部"期望对齐"）
- **新增测试** `test_yolov8_batch_nan`（跨样本块匹配检测，加入 CMake 目标与 `test_ai` 聚合）
- ✅ **验证**：batch=1 多后端正常；batch=4 dx12 单步前后向与 batch=1×4 等价；跨样本块对拍全部期望对齐；固定 lr 4 图 30 轮 loss 22-26→约 19.6 趋势向下
- ⚠️ **已知局限**：多图大 batch 仍震荡（4 图样本方差大）；与 CPU 收敛差距待全量验证；`conv2d_forward_dx.h:124/238` 与 `gl.h:248` 遗留 3 处过时 "ReLU6" 注释

---

## [1.14.14] - 2026-08-24

### 🎨 ai_cli 训练参数页原生控件重写 + 多项修正（示例）

- **训练参数页原生控件重写**（main.cpp `frontend_send_train`）：自绘参数列表改为 `terminal_panel` + `terminal_label` 行 + `terminal_button` + `terminal_popup_menu` 原生控件（shared_ptr 统一持有实例）；**完整鼠标支持**：悬停高亮（MOUSE_MOVED→move）、**点击参数行直接编辑**（不再先选后回车）、点击底部按钮直接触发、滚轮滚动
- **修复参数页布局（按钮不可见 + 画面撕裂）**：操作按钮不再紧贴终端底部（原 `term_h-3` 被 conhost 末行裁剪遮挡），改为仿主页面风格用 `content_rect()` 定位、固定于 3/5 高度处，始终可见；循环内补 `panel.update(delta_ms)` 驱动按钮补间动画，消除渲染撕裂
- **修复操作按钮文字**：「开始训练」按钮不可见的直接原因——按钮文字 `▶`(U+25B6) 为双宽/Emoji 字符，控制台字体下 `draw_button` 按字符宽度裁剪整行异常消失（同位置的 `←` 单宽正常，故只显示返回按钮）；改用纯文本 `[ 开始训练 ]`/`[ 返回主菜单 ]`，两按钮均可见
- **参数页改用库原生 `interactive_menu`**：彻底替换手写 `terminal_panel`+`label` 行+`terminal_button`+手写鼠标定位。`interactive_menu.run()` 自含全屏循环，原生处理方向键 ↑↓/回车/Esc 及鼠标悬停高亮、左键选中、右键取消、滚轮滚动——消除手写鼠标定位与控件自身键盘焦点偏移的冲突；「开始训练」「返回主菜单」与所有参数同为菜单文本项渲染，操作项天然可见；device 改用二级菜单，其余参数用模态输入框，每轮重建菜单即时反映参数新值
- **移除 `num_classes` 参数**：由模型 yaml / 数据集内涵决定，无需用户配置（同步清理提交 body 的数值字段分支）
- **`dataset_path` 默认值**：空 → `res/datasets/puss-anime.ndjson`（对齐 `tools/res/datasets/` 下示例数据集，train_models 工作目录为 tools/）
- **修复持久化配置覆盖默认值**：历史 `train_models.config` 中的空字符串（如旧版 `dataset_path`）不再顶掉新版本默认值——加载持久化配置时跳过空字符串，保证新默认数据集真正生效
- **CMake 连带编译 tools**（examples/ai_cli/CMakeLists.txt）：`add_dependencies(ai_cli tools_train_models)`，单独构建 ai_cli 时连带全量编译配套 `train_models.exe`
- ✅ **验证**：`ai_cli` 编译通过（MSVC Release），`train_models.exe` 随主程序一并产出

---

## [1.14.13] - 2026-08-24

### 🐛 ai_cli / 终端 UI 修复

- **`text_input` 右键粘贴加固**（`include/UI/Terminal/control/text_input.h` `paste_clipboard`）：由"全量读剪贴板 UTF-16→UTF-8→UTF-32"改为**流式解码 + 容量截断**——按剩余容量 `max_length - text_.size()` 边解码边插入，正确处理 UTF-16 代理对，避免超长剪贴板阻塞输入线程导致 ESC/回车失灵
- **⚠ 中文输入法(IME)卡死警示**（`text_input` `input_text` / `input_password`）：输入框下方以红色(dim)小字提示「请勿开启中文输入法，会导致程序卡死」——raw 输入模式下 IME 会拦截 `\`/`|` 等标点键致界面无响应（含 Esc/Ctrl+C），暂以 UI 警示规避（未做进程级 IME 禁用，避免非法退出后控制台残留中文输入法失效）
- ✅ **验证**：`ai_cli` 编译通过（MSVC Release）；同时清理并终止了占用 `ai_cli.exe` 的卡死残留进程

---

## [1.14.12] - 2026-08-24

### 🎨 ai_cli 前端终端 UI 交互优化（示例）

- **主界面入口重构**（main.cpp `run_frontend`）：控制中心新增「视觉检测 / LLM 对话 / TTS 合成」三个独立入口，并添加 `frontend_mock_placeholder` 占位（子界面规划中）
- **训练状态与日志页重构为四象限终端 UI**（`frontend_view_logs`）全屏布局：
  - **左上 - 系统资源面板**：CPU / 内存 / 显卡占用 / 显存（独立采集线程，经通信模块调用系统命令解析）
  - **右上 - 网络进度面板**：网络名称 / 大小 + 双进度条（batch + epoch）
  - **底部 - 实时日志面板**：实时监听滚动日志（`terminal_container`）
- **训练参数弹窗编辑**（`frontend_send_train`）：`device` 等枚举参数改用 `terminal_popup_menu` 弹窗选择，其余参数用 `input_text` 弹窗输入，替代原嵌套子界面
- **训练日志库内解析**（`handle_train_output_line`）：服务端新增解析库内 `[PID] |INF|` 输出——网络结构块 / 开始训练块 / epoch 行（Epoch / batch / loss / lr）/ 验证行，并入 `g_training` 状态库，与既有 `[train][事件]` 结构化日志解析共存
- ✅ **验证**：`ai_cli` 编译通过（MSVC Release）

---

## [1.14.11] - 2026-08-24

### 🚀 DX12 计算 buffer 原生化 + 独立有界暂存池 + 反向路径 X3000 修复

- **DX12 计算 buffer 改 DX 原生形态**（`dx12_staging_buffer.h`）：新增 `staging_buffer_type::device`（仅 DEFAULT-heap 显存一份）；`dx12_buffer_pool::obtain_raw` 建计算/存储 buffer 改用该角色——**不再内建 UPLOAD/READBACK**（旧 `bidirectional` 每个 buffer 一次性提交 3 份资源、白搭 2 倍系统内存，训练伊始即触发 `READBACK E_OUTOFMEMORY`）
- **独立有界暂存池**（`dx12_transfer_staging_pool`，新增）：UPLOAD/READBACK 单角色、常驻映射（零 map/unmap）、按尺寸分桶（512 对齐）最小适配复用；**池满策略**：软上限 256MB，超限逐驱最大空闲桶释放内存，空闲全在途则返空（优雅降级）；**并发**：互斥锁保护 acquire/release/驱逐/析构
- **传输改走暂存池**（`dx12_device.h`）：`upload/download_buffer_from_gpu` 惰性取/还池暂存，**保持 RHI v1.4.0 三队列两段式**（DIRECT 转状态 → COPY 搬运 → DIRECT 转回）
- 🔧 **修复生产反向路径 X3000**（`gpu_backward_dispatcher.h`）：batched 反向 3 处 `get_conv2d_backward_{input,weights,bias}_shader()` 漏传 `backend_type_`，默认回落 opengl，DX12 误拿 GLSL 进 `dx12_shader` 翻译器报 X3000；补 `(backend_type_)` 改走 `*_dx.h` 健全 HLSL
- ✅ **验证**：`test_all_gpu --dx12` 臂回归通过；`test_yolov8`（rhi-dx12）训练启动不再 `E_OUTOFMEMORY` 且反向正常，真机（RTX 5060）验证通过；编译通过

---

## [RHI v1.3.0] - 2026-08-24

### 🚀 DX12 基础组件补齐 + 异构交火（rhi/directx12）

- **`dx12_shader_reflection.h`（新增）**：独立着色器反射封装，对齐 `gl_shader_reflector`，用 D3DReflect + ID3D11ShaderReflection 反射 HLSL 字节码，产出统一 `shader_reflection_data`（cbuffer→uniform_buffer、Texture→texture、RW*→storage_buffer、SV_* 签名→vertex/fragment 输入输出、push_constant_size）；`dx12_shader` 接入 `get_reflection()`/`get_compute_reflection()`；新增 `shader_reflection` 测试用例
- **`dx12_vram_monitor.h`（新增）**：DXGI `IDXGIAdapter3::QueryVideoMemoryInfo` 显存监视，对齐 `gl_vram_monitor` 接口
- **`dx12_command_pool` 多分配器改造**：命令池改为 `ID3D12CommandAllocator` 池化复用——每个 command_buffer 独占 allocator（消除多帧并行录制时共享 allocator 的 Reset 冲突），析构归还池内复用；新增 `preallocate()`/`free_allocator_count()`
- **DX12 异构交火增强**（`dx12_explicit_multi_gpu`）：按「厂商+设备ID」分组检测异构设备组、每设备 node mask/command_queue/共享 fence、跨设备共享资源与 fence 创建/打开（CreateSharedHandle/OpenSharedHandle）、跨设备 wait/signal、按显存占比负载分配；`initialize_dx12_for_crossfire` 接入分组统计
- **GL 端维持单显卡占位**：`gl_explicit_multi_gpu`/`gl_gpu_selector` 保持占位模拟，跨 GPU 共享明确告警不支持
- ✅ **验证**：`test_rhi_dx12` 反射用例通过（4/6，另 2 例为既有 GLSL→HLSL 翻译器缺陷 X3000）；`test_dx12_buffer_pool` 4/4 通过；`test_rhi_opengl`/`test_rhi` 编译通过

---

## [RHI v1.4.0] - 2026-08-24

### 🚀 command_queue 抽象化 + DX12 三硬件队列重叠（L2-A）

- **`rhi::command_queue` 抽象接口化**（`command_queue.h`）：从纯 CPU 优先级队列升级为「提交一批命令并交由后端执行」抽象接口；新增 `submitter`（提交通道）概念，`command_queue` 链式持有 submitter 并按 active backend 自动路由；纯 CPU 排队逻辑沉入 `gl_submitter` 软实现
