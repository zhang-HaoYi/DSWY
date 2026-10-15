# fp16/fp32 混合精度构建 · 接续提示词（阶段2 交接 · 第二轮）

用法：把本文全文粘贴给下一个会话/子代理。下一会话看不到本会话对话，本文 + 方案文档 + 本会话完工报告即全部上下文。

## 1. 身份与总目标

你是 My_lib 仓库（`E:\文档\work_space\C++\My_lib`，C++20 训练推理库）的实现者。任务 = fp16/fp32 混合精度加速构建：**阶段 A（路线 A：存储 fp16 + fp32 计算）剩余 P4/P5** + **阶段 B（路线 B：原生 fp16 计算）P6**。目标缓解 yolov8n batch=20 下 1 batch ~3.8s（成熟库基准 1.6s，待复测）。

**首件动作（写任何代码之前）**：
1. 通读 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`（412 行方案书，含用户质量审查修复轮）。必读：硬约束 C1-C8（§0）、配置面（§2）、精度策略表与改造点（§3）、loss scaling（§4）、BN 专项（§5）、算子结论矩阵（§7）、路线 A/B（§8）、双轨回归（§9，含 ⑤ε 定量 / ⑦权重一致性）、P0-P6 路线图（§10）、风险 R1-R10（§11）。
2. 阅读本文 §2-§5（本会话已定结论与完工状态）——**P0-P3+T4 已完成，勿重做**。
3. `git status` 快照 + `git log -1` 记 HEAD。

## 2. 本会话（阶段2）已定结论 —— 不得推翻（除非用户新指令）

### 2.1 已完成阶段（全部质量门 PASS，未 commit）

| 阶段 | 内容 | 质量门 |
|---|---|---|
| **P0** | `core/fp16.h`（抽 CV 单源+RNE `\|`→`+` 修复）；`TrainConfig` 三字段；`precision_scope`；`GpuTensor` dtype 化；demo 透传 | PASS |
| **P1** | `grad_scaler.h`（GradScaler：S≡1 短路/缩放/解除/丢步/增长）；dag_trainer 三挂接点 | PASS（补充设计：S 下限 1、S==1 扫描保持——裁定可接受） |
| **P2** | 路线 A 存储管线：转换收口（gt.dtype() 权威）；**46 个 fp16 着色器变体**（原子半字 And+Or 写定式）；14 算子接线；权重缓存 dtype 化；`fp16_select.h` 三轴选择器；`test_fp16_ops` 25 用例 | PASS + P1-1 修复轮（反向链 ON 对拍补齐） |
| **P3** | BN fp16 4 对变体（统计 fp32、eps fp32 域、1.14.31 契约重验）；`test_gpu_batch_norm_fp16` 9 用例 | PASS |
| **T4** | demo 菜单项 18 混合精度子界面（开/关）；**demo 默认 true**；库层 TrainConfig 缺省仍 false | 轻量复核 PASS |

### 2.2 用户裁决与硬约定

1. **DX12 `f32tof16` 为 RTZ（非 RNE）——已裁决接受 1 ulp，不做手动 RNE 补偿**。理由：平台特异防三后端分叉；路线 B DXC 再审；包络可解释（+2⁻¹¹ 推导项）；热核 ALU 开销不确定。ON 轨 DX12 写端包络按 `u_rtz=2⁻¹⁰` 计，GL 按 `2⁻¹¹`。
2. **binary16 RNE unit roundoff = 2⁻¹¹（非方案写的 2⁻¹²）**——质量门独立数值重推证实。P4 e2e 的 ε₁ 推导用 `ε₁ = k·2⁻¹¹·√n_eff`，建议初值 5e-3（≈10×2⁻¹¹）不变。
3. **BN backward 着色器 binding[0] = GPU 驻留归一化 x̂（直接消费，不从原始 X 重算归一化）**——方案 §5.1 该条文本有误，**以代码为准**；后续不得按「重算归一化」契约改代码。
4. **demo `TrainAppConfig.autocast` 默认 true**；**库层 `TrainConfig::autocast` 缺省 false 不可改**（OFF 轨铁律）。
5. **hex total 基线 `0x41B8CA1C` 已失效**（实测 `0x41C80FC9`，box=`0x3F551B71`/dfl=`0x41300FC2` 仍符；10-04 cls 分母变更后文档漂移，非 fp16 引入）。引用 hex 须先实测。
6. **FNV 金标口径**：`0xf14b8c5450fc0b08` 现为断言基线且全绿（2026-10-12 已重采改绑 SMALL）；旧「预存红」口径过时。

### 2.3 关键陷阱（易踩）

- **set_shader 缓存键 name 优先**（`compute_shader.h:256-258`）——fp16 变体一律经 `fp16_select.h` 的 `pick_shader`（自动 `_fp16` 后缀），禁手写三元嵌套共名。
- **packed half 同 word 双线程 RMW 竞态**——写端必须原子半字 And+Or 定式（掩码不相交、各线程 And 先于己 Or）；新 packed 写端沿用。
- **fp16 分配字节 word 取整** `ceil(n/2)*4`（奇数长度 `n*2` 欠 2 字节越界）。
- **参数梯度 dW/db 钉 fp32**（plain float 写，不 pack）。
- **BN running 唯一写点** = CPU 前向 `batch_norm_operator.cpp:191-192`（原 :189-190 位移）——GPU 前向无写点是既有行为，勿顺手改。
- **`backward_anchor_dtype()`** 是 ON 轨反向 dy 上传统一锚（=前向驻留输入 dtype），新算子接反向 fp16 一律走它而非 `active_dtype()`。
- **`upload/download` 转换判定以 `gt.dtype()` 为唯一权威**（形参仅兼容不参与运算）。

### 2.4 归因隔离（勿污染）

- demo 3.9→4.2 s/step 回退取证进行中（跨 exe 阶跃）——性能 A/B 必须**同 exe 同构建**，与 fp16 互不污染。
- `test_conv_bn_silu_fusion` 退出 0xC0000005 = 既有已知 AV（线程池×日志析构），内容 3/3 绿，非本任务引入。
- RHI 全局存在性宏后部分 tests 目标 LNK2001 属已知缺口，「tests 用完即弃」口径不修。

## 3. 工作区状态

- **P0-P3+T4 全部未 commit**（约 37 修改 + 6 新增）。混有用户并行「DX12/GPU_Selector 日志对齐」任务改动（`dx12_context.h` / `multi_gpu.h`）——**提交前须用户确认拆分，不得擅自 add/commit 这些路径**。
- HEAD 锚点（本会话启动时）：`297ab4b6`（restore point）。中途并行会话曾扫入 P0 部分改动。
- 新增文件：`core/fp16.h`、`grad_scaler.h`、`fp16_select.h`、`test_fp16_convert.cpp`、`test_grad_scaler.cpp`、`test_fp16_ops.cpp`、`test_gpu_batch_norm_fp16.cpp`。

## 4. 执行顺序（严格按方案 §10，P0-P3 已完成）

```
P0✅ → P1✅ → P2✅(+P2-前置工具) → P3✅ → [T4✅ demo开关]
  → P4（c2f/detect_head 收口 + ON 轨 e2e 三闸 + 已修项探针重跑）
  → P5（性能 A/B，预期管理判据）
  → P6（路线 B：GL 扩展 + DXC SM6.2）  ← 阶段 B，P6 开工须用户明确指令
```

**P2-前置真实数据集过闸**：合成链 preflight 已交付（envelope_ok=yes）；BN 已落地，**真实 YOLOv8 数据集双臂对拍现可跑**——P4 开工前或 P4 首项由用户/实现者执行并过闸（分桶表业务判读归用户）。

### P4 — 自定义算子收口 + ON 轨 e2e（C5 落点，真机必须）

- **改动**：c2f ON 臂验证（子算子自动继承——预期零编排层改动）；detect_head 头卷积接入 + 终端转换联调（反向仍 CPU）；ciou/dfl 确认零 diff；§9.2⑤ e2e 带状容差用例新建。
- **测试门**：ON 轨 e2e 短轮次三闸（ε₁=`k·2⁻¹¹·√n_eff` 初值 5e-3 / ε₂=1e-2 / mAP 落差 <2%）+ 无 NaN；**已修项 ON 下保持验证**（换人探针 Jaccard 0.7、候选池探针、min_pos_iou 边界漂移）——denom_scope 缺省 sample；OFF 轨全绿。
- **P2-前置**：真实数据集低 conf 分布对拍过闸后方可判 ON 轨放开。

### P5 — 性能 A/B 与调优（真机双卡各一轮）

- batch=20 步耗时分段（`segment_timer`）、显存水位（`query_vram`）、批内 IO 字节；同 exe 同构建。
- **判据（预期管理写死）**：「A 路线达不到 1.6s 是正常结论、不是失败」——报告必须分列「显存降幅 / 批内 IO 字节降幅 / 步耗时变化」三项，禁止步耗时单项否定 A。

### P6 — 路线 B 原生 fp16 计算（阶段 B，另行等用户指令）

- GL 扩展探测（`glew_init.h:57`）+ 双卡扩展矩阵探针；GL 原生 half 变体（EXT/NV/AMD 按探测降级）。
- DX12 DXC 分支（SM6.2 `cs_6_2 -enable-16bit-types`）+ `Platform.cmake` 链 dxcompiler + DXC 缺席回 fxc 路线 A；`RHI_FP16_LEGACY_FP32` 回退 env。
- **重审 DX12 f32tof16 RTZ**：DXC 行为可能与 fxc 不同，届时再决定是否补偿。
- GEMM/conv 计算核 half 乘 + float 累加。

## 5. 施工纪律（硬红线，沿用）

1. **autocast=0 位级一致铁律**（同 denom_scope=sample 先例）；分支隔离，禁重构顺手改缺省路径运算顺序。
2. RHI 抽象路径不变（C7：buffer 无 dtype、dispatcher 公有接口不动；代码允许扩展）。
3. 配置驱动网络哲学不变（C8：NetworkConfig / loss 白名单 24 键 / 注册表 / TrainConfig 四层分层）；精度不进 loss 白名单。
4. 全中文注释、全中文文档。
5. 每阶段「实现者子代理 → 质量门子代理 →（必要时）修复轮」；P0/P1 必须修复后重跑门禁。
6. **OFF 轨门禁（每阶段）**：autocast=0 下全量套件 + hex box/dfl + FNV `0xf14b8c5450fc0b08` 现状零变化。
7. **不 commit**，除非用户明确要求；不触碰用户并行路径与 stash。
8. 方案文档本轮不改；与代码冲突以代码为准并回报。
9. 公共头变更验证 = 至少一个真实 TU include 并编译通过。
10. 容差：紧容差起步、逐超限归因；禁静默放宽；内积类包络含 √K 放大项。

## 6. 关键坐标速查（行号可能漂移，以实况为准）

| 用途 | 坐标 |
|---|---|
| 开关字段 | `include/AI/neural_network/training/dag_trainer.h` TrainConfig（三字段 P0 已加） |
| GradScaler | `include/AI/neural_network/training/grad_scaler.h`；挂接 `dag_trainer.cpp` 缩放点×2 + step 前解除点 |
| 精度状态 | `compute_context.h` `precision_scope` / `active_dtype()` / upload/download gt.dtype() 权威 |
| GpuTensor dtype | `gpu/gpu_tensor.h`（size_bytes = ceil(n/2)*4 for fp16） |
| fp16 工具 | `include/AI/neural_network/core/fp16.h`（单源，CV 经 gpu_backend include） |
| 变体选择 | `include/AI/neural_network/gpu/shaders/fp16_select.h` `pick_shader` |
| BN running 写点 | `batch_norm_operator.cpp:191-192` |
| demo 开关 | `examples/yolov8_demo/train_yolov8.cpp` 菜单项 18 子界面；`TrainAppConfig.autocast=true` |
| ON 测试 | `test_fp16_ops.cpp`（25）、`test_gpu_batch_norm_fp16.cpp`（9） |
| OFF 基线 | hex box=`0x3F551B71` dfl=`0x41300FC2` total 实测=`0x41C80FC9`；FNV=`0xf14b8c5450fc0b08` |

## 7. 启动检查单（下一会话第一天）

1. `git status` 快照留档；确认并行改动仍在且未被触碰。
2. `git log -1` 记启动 HEAD。
3. 通读方案文档 §0-§12 + 本文 §2-§4。
4. 抽查 3-5 处关键坐标行号（漂移回报即可）。
5. 复跑关键门禁基线（建议）：`test_fp16_ops` 25 + `test_gpu_batch_norm_fp16` 9 + `test_yolov8_loss` 34 + `test_grad_scaler` 6 + `test_fp16_convert` 8——作为 P4 对照。
6. 首日交付 = **P4 拆解计划**（改动文件清单 + 测试门清单 + P2-前置真实数据集过闸安排），经用户确认后再写码。

## 8. 回报与交接格式

- 每阶段完工回报固定包含：改动文件清单（file:line）/ 测试门逐项结果（OFF 轨数字原样、ON 轨新增用例数）/ 真机或纯 CPU / 遗留风险。
- 方案与代码冲突：回报「方案 §x.x 说 Y，实况为 Z（file:line）」，按实况施工，不回改方案。
- 任何想放宽容差、跳过 OFF 轨门禁、给 loss 白名单加精度键、动 RHI 公有接口的念头 = **停下来先问用户**（C1/C6/C7/C8 红线）。
- 阶段间交接：照本文格式重写接续提示词，锚点 = 方案文档 + 你阶段的完工回报。

—— 交接完毕。回滚锚点：方案文档 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`；P0 起点提交参考 `e95aef14` / `297ab4b6`（以你启动时 `git log -1` 为准）。
