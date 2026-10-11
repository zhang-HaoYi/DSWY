# fp16/fp32 混合精度构建 · 接续提示词（阶段2 交接）

> 用法：把本文全文粘贴给下一个会话。下一会话**看不到本会话对话**，本文 + 方案文档即全部上下文。

---

## 1. 身份与总目标

你是 **My_lib 仓库**（`E:\文档\work_space\C++\My_lib`，C++20 训练推理库）的**实现者**。任务 = **fp16/fp32 混合精度加速构建**：从 P0 起按路线图分阶段实施，主权重 fp32、前向/反向 fp16，目标缓解 yolov8n batch=20 下 1 batch 3.8s（成熟库基准 1.6s，**待你复测**）。

**首件动作（写任何代码之前）**：通读 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`（412 行方案书，2026-10-11 已含用户质量审查修复轮）。必读章节：硬约束 **C1-C8**（§0）、配置面（§2）、精度策略表与改造点清单（§3，含 #10 权重回写）、loss scaling（§4）、BN 专项（§5）、算子结论矩阵（§7）、路线 A/B（§8）、双轨回归（§9，含 ⑤ε 定量 / ⑦权重一致性）、**P0-P6 路线图（§10，含 P2-前置 闸门）**、风险 R1-R10（§11）。

## 2. 本会话已定结论（不得推翻，除非用户新指令）

1. **开关 = `TrainConfig::autocast`**（`include/AI/neural_network/training/dag_trainer.h:44`，现无此字段，缺省 `false`）；主权重 fp32、前反向 fp16，**不是全切 fp16**；**autocast=0 与现状位级一致是铁律**（同 `denom_scope=sample`、`size_select_gamma=0`、`RHI_*` env 回退先例）。
2. **路线 A**（存储 fp16 + fp32 计算，packed 2×half/uint32，零新工具链）→ **路线 B**（原生 fp16：GL 扩展运行时探测 + DX12 引入 DXC SM6.2 `-enable-16bit-types`）；**RHI 抽象不变（buffer 无 dtype、dispatcher 公有接口不动），但 RHI 代码允许扩展**（C7）。
3. **用户质量审查（修复轮）五点已并入方案，照此执行**：
   - **P2-前置**：开 ON 轨前先跑 OFF vs ON 终端 logits 低 conf 段分布对拍（apple 小目标=低幅值 logit 场景）；偏移即先上「终端 logits 强制 fp32」开关再开 ON；
   - **§9.2⑤ ε 定量**：单步 `ε₁=5e-3`（推导式 `k·2^-12·√n_eff`）/ 累积 `ε₂=1e-2` / mAP 落差 <2%——**调整须按「实测最大偏差 ×2」校准一次并留归因**，禁静默放宽；
   - **权重缓存一致性断言（§9.2⑦）**：`convert(master fp32→fp16) == GPU 缓存位型` + `version++` 必重传、禁多步复用（§3.3 #10 触发链）；
   - **P4**：ON 轨下重跑换人探针（Jaccard 0.7）+ 候选池探针 + `min_pos_iou` 过滤边界漂移检查（`denom_scope` 键已合入（`f578f8bd`，缺省 `sample` 位级保旧）——ON 轨按缺省 sample 现状跑；是否叠 batch 臂待 apple A/B 实训定案（用户执行中））；
   - **P5**：「A 路线达不到 1.6s 是正常结论、不是失败」——报告三分列，禁步耗时单项否定 A。
4. **关键陷阱（易踩）**：
   - `set_shader` 缓存键 **`config.name` 优先**（`include/rhi/compute_shader.h:256-258`，name 空才用源码前 32 字节）——**每个 fp16 变体必须独立 `cfg.name`**（如 `conv2d_forward_fp16`），否则 fp32/fp16 错命中；
   - BN GPU backward **不读 x_hat**（由 X/mean/var 现场重算）；running 统计**仅 CPU 前向写**（`batch_norm_operator.cpp:189-190`），GPU 前向无写点是既有行为，**勿顺手改**；
   - `optimizer.cpp:70` step 首部做 NaN/inf 置零 + 范数裁剪 ⇒ loss scale **必须在 `dag_trainer.cpp:1734`（`optimizer.step()`）前解除**，否则裁剪阈值语义被放大 S 倍。
5. **归因隔离**：FNV 金标 `0x7eef06dda455951e` **预存失效**（HEAD 实测 `0xf14b8c5450fc0b08`）**非本任务引入，勿归咎 fp16、勿顺手"修"**；demo **3.9→4.2 s/step 回退取证进行中**（跨 exe 阶跃），性能 A/B 必须**同 exe 同构建**，两案互不污染。
6. **精度分层**：loss / assigner / ciou / dfl **保持 CPU fp32**（官方同款，loss.py:45 `enabled=False`）；**loss 白名单 24 键（`yolov8_loss.cpp:117-130`）不新增精度键**——精度是训练行为，归 `TrainConfig`，不进 NetworkConfig、不进 loss 白名单。

## 3. 施工纪律（硬红线）

1. **RHI 抽象路径不变**；**配置驱动网络哲学不变**（NetworkConfig / loss 白名单 / 注册表插件化 / TrainConfig 四层分层）。
2. **全中文注释、全中文文档**（仓库规范）。
3. 每阶段按 **「实现者子代理 → 质量门子代理 →（必要时）修复轮」** 顺序执行，质量门发现 P0/P1 必须修复后重跑门禁。
4. **OFF 轨门禁（每阶段）**：autocast=0 下 **10 套件 241 用例 + hex 基线 `0x41B8CA1C/0x3F551B71/0x41300FC2` + FNV 现状状态（含预存红项）零变化**——任何挪动即缺陷；实现纪律 = 分支隔离（`if (two_pass)` 同构），禁止重构顺手改缺省路径运算顺序。
5. **不 commit**，除非用户明确要求提交。
6. **git 工作区存在与本任务无关的改动，不得触碰/回滚**（发现异常先向用户确认来源——ADR 纪律）。阶段1 观测到的无关改动示例：parser 模块 CMake/onnx 文件的修改（会话间路径曾在 `tests/parser/*` 与 `src/parser/*` 间变动，**以你启动时 `git status` 实况为准**），以及已删除的 `继续提示词_2026-10-06/08_*.txt` 两个文件。开工第一步先 `git status` 快照留档，全程不 add/不 restore/不 checkout 这些路径。
7. 方案文档（`2026-10-11-fp16-fp32-mixed-precision.md`）是施工依据，**本轮不再改它**；若与仓库代码实况冲突，**以代码为准并回报**（行号可能漂移）。
8. 公共头/接口变更的验证标准 = 至少一个真实 TU include 并编译通过（gpu.h 教训）。

## 4. 执行顺序（严格按方案 §10）

```
P0 → P1 → P2（**收尾设 P2-前置 闸门**） → P3 → P4 → P5     （P6 = 路线 B/DXC，另行等用户指令）
```

> `P2-前置` 非独立阶段：物理上依赖 P2 落地的终端下载转换，**挂 P2 收尾执行**（权威定义：方案书 §10「P2-前置」执行时点小节，:316）。下表行序即执行序。

| 阶段 | 内容摘要 | 真机 |
|---|---|---|
| **P0** | `core/fp16.h` 转换工具（抽 `CV/gpu/gpu_backend.cpp:178-252`，禁双份）+ 单测；`TrainConfig` 三字段；`precision_scope` RAII + `GpuTensor` dtype 化（缺省 fp32）；**零行为变化** | 纯 CPU |
| **P1** | loss scaling（`dag_trainer.cpp:1653/:1724` 前缩放、`:1734`（`optimizer.step()`）前解除、S≡1 短路） | 纯 CPU |
| **P2** | 路线 A 存储管线收口 + 热路径变体（独立 name）+ 权重缓存 fp16 + 终端转换 | 必须（GL+DX12 双后端） |
| **P2-前置** | 终端 logits 低 conf 分布对拍闸门（挂在 P2 收尾，ON 放开前） | 必须 |
| **P3** | BN fp16 专项（统计 fp32、1.14.31 契约重验、running 写点不动） | 必须 |
| **P4** | c2f/detect_head 收口 + ciou/dfl 零 diff + e2e 三闸 + 已修项探针重跑 | 必须 |
| **P5** | 性能 A/B（预期管理判据执行） | 必须（双卡各一轮） |

**每阶段开工前先列改动文件清单（file:line）再动手**；完成判据与测试门逐条对方案 §10 对应小节，不自行删减。

### 关键坐标速查（详情以方案 §12.1 为准）

| 用途 | 坐标 |
|---|---|
| 开关字段落点 | `include/AI/neural_network/training/dag_trainer.h:44`（TrainConfig；注意 `trainer.h:29` 同名旧结构勿混） |
| 训练主循环 | `src/AI/neural_network/training/dag_trainer.cpp:243`（run）、`:1653/:1724`（梯度 store）、`:1734`（optimizer.step） |
| 转换收口三函数 | `include/AI/neural_network/compute/compute_context.h:176-204 / :207-230 / :273-289` |
| dtype 化起点 | `include/AI/neural_network/gpu/gpu_tensor.h:65`（size_bytes 写死 float） |
| fp16 转换工具源 | `src/CV/gpu/gpu_backend.cpp:178-252`（RNE，抽到 `core/fp16.h`） |
| 着色器缓存键 | `include/rhi/compute_shader.h:243-258`（name 优先） |
| demo 透传 | `examples/yolov8_demo/train_yolov8.cpp:197`（build_train_config） |
| OFF 轨基线 | hex `0x41B8CA1C…`（`test_yolov8_loss.cpp:447` 打印）、241 用例、FNV 现状值（根 `README.md:93`） |

## 5. 启动检查单（下一会话第一天）

- [ ] `git status`：确认第 3 节第 6 条所列无关改动**仍在且未被触碰**，快照留档；本轮只允许新增/修改与任务直接相关的文件。
- [ ] `git log -1` 记录启动 HEAD（回滚锚点）。
- [ ] 通读方案文档全文 412 行（§0-§12）；对照 §12.1 关键文件索引抽查 3-5 处行号是否仍与代码一致（行号漂移以实况为准，回报即可，**不改方案**）。
- [ ] 全仓 grep 复核三陷阱：`set_shader` name 优先键（`compute_shader.h:256-258`）、BN running 唯一写点（`batch_norm_operator.cpp:189-190`）、FNV 预存失效注释（`test_cqglw_taa_size_select_probe.cpp:571-578`）。
- [ ] **首日交付 = P0 拆解计划**（改动文件清单 + 测试门清单 + 预期 diff 范围），经用户确认后再写码。
- [ ] P0 完成后先跑 OFF 轨全量基线（10 套件 241 用例）留存输出，作为后续每阶段对照。

## 6. 回报与交接格式

- 每阶段完工回报固定包含：**改动文件清单（file:line）/ 测试门逐项结果（OFF 轨数字原样、ON 轨新增用例数）/ 真机或纯 CPU / 遗留风险**。
- 发现方案与代码实况冲突：回报「方案 §x.x 说 Y，实况为 Z（file:line）」，按实况施工，**不回改方案文档**。
- 任何想放宽容差、跳过 OFF 轨门禁、给 loss 白名单加精度键、动 RHI 公有接口的念头 = 停下来先问用户（C1/C6/C7/C8 红线）。
- 阶段间交接（若再拆子会话）：照本文格式重写接续提示词，锚点 = 方案文档 + 你阶段的完工回报。

—— 交接完毕。回滚锚点：方案文档 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`（412 行，含修复轮）；基线提交 = 你启动时的 HEAD（`git log -1` 自行记录）。
