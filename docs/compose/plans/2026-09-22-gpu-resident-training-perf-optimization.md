# GPU 常驻训练性能优化方案

> 状态：已授权实施（每个任务一个子代理 + 质量门）  
> 基线硬件：CPU AMD R9 9955HX；OpenGL 设备 AMD Radeon 610M；DX12 设备 RTX 5090  
> 已知基线（用户实测）：bs=1 → CPU 0.6s / GL 1.9s / DX12 3.1s；bs=16 → DX12 6.6s / CPU 9.3s / GL 16.8s  
> 测试入口：`tests/ai/neural_network/`（`test_gpu_cpu_benchmark` / `test_gpu_cpu_benchmark_dx12` 等）；交互式参考 `examples/yolov8_demo`

---

## 0. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 设备一致性** | 算子假设「前驱 / 自身 / 后继」设备一致；GPU 算子的 CPU 回退按**纯 CPU 算子**跑，不假装自己仍是 GPU 链一环 | 回退后 `store` 只写 CPU 侧；后继按 C2 自上传 |
| **C2 最小上下载** | 默认读写本侧（GPU 默认 `from_gpu`）；**仅当本侧缺默认数据**才自行上传/下载，再向后传本侧数据 | 禁止「为保险先 download」「链中无条件 get_as_cpu」 |

对应现行契约：`src/AI/neural_network/training/dag_trainer.cpp` 设备一致性注释（约 L340–343）、`include/AI/neural_network/gpu/gpu_operator.h`。

**明确不做：**

- 不把 TAA loss 整段搬上 GPU（不改损失语义）。
- 不做无条件 CPU+GPU 双份镜像（违 C2）。
- 不在 CPU 回退算子里继续走 GPU 路由（违 C1）。
- 不把核显 610M 与 5090 的算力差当成软件 bug。

---

## 1. 目标与验收基线

| 指标 | 现状 | 目标（软件侧） |
|------|------|----------------|
| DX12 bs=1 | 3.1s | ≤ 1.5s（批内禁 IO + 权重/梯度合并传输） |
| DX12 bs=16 | 6.6s | ≤ 4.5s |
| GL bs=1 | 1.9s | ≤ 1.2s |
| GL bs=16 | 16.8s | 不劣化（核显上限） |
| CPU | 0.6 / 9.3s | 逐位不回归 |
| 正确性 | 现有对拍 | dispatch 不归零；loss 相对容差不变；`test_gpu_c2f` / benchmark 全绿 |

**固定测量：** 仓库根 CWD 下运行  
`test_gpu_cpu_benchmark`、`test_gpu_cpu_benchmark_dx12`；可选 yolov8_demo bs=1/16。

---

## 2. 每步瓶颈结构

```text
每训练步
├─ forward 批录制
│    ├─ [B1] 途中外来 upload（输入/权重）可能 flush  ← P1 前置预热
│    └─ [B2] 批内 download 风险                    ← P1 禁止批内 IO
├─ end_batch 一次同步                                 ← 保持
├─ [B3] get_as_cpu(预测) 整段下载 + flush             ← 仅此一条 CPU 终端边界
├─ [B4] CPU TAA loss/grad                            ← P2/P3 收窄拷贝，不搬 GPU
├─ backward 批录制
│    ├─ [B5] 参数梯度核内逐层 download → 反复 flush   ← P1 批尾延迟 readback
│    └─ [B6] 中间 dX 已 GPU 驻留                     ← 已有，不破坏
└─ optimizer CPU step → version++
     └─ [B7] 下步全网权重再上传                      ← P1 合并 prologue 上传
```

---

## 3. 分阶段任务（每任务 = 一子代理 + 质量门）

### T-P0 · 观测与门禁（先做）

**改动意图：** 后续每项有数，不靠感觉。

- 在 GPU 路径 telemetry / benchmark 打印增加：
  - `flush_count`（每步 `flush_batch_if_active` 次数）
  - `bytes_up` / `bytes_down`（每步平均）
  - `weight_reupload_count`（`ensure_params_on_gpu` 因 version 真上传次数）
  - 训练步内 `batch_io`（Compute 段违规传输次数，目标 0）
- benchmark 固定输出：`bs、时间、dispatch、flush、weight_reupload、pred_download_bytes`。

**质量门：**

- [ ] GL + DX12 benchmark 各跑通一次，字段齐全
- [ ] 不改变现有断言语义；CPU 路径无行为变化
- [ ] `test_gpu_cpu_benchmark` / `_dx12` 通过（或与改前同状态）

---

### T-P1A · 训练步「三段式」生命周期

**改动意图：** 批录制期间禁止 PCIe IO。

| 段 | 名称 | 允许传输 | 同步 |
|----|------|----------|------|
| Prologue | `begin_batch` **之前** | ① 输入仅 CPU 且将走 GPU → 上传一次；② `ensure_params_on_gpu`（version 变则传，未变 0 字节） | 不进批 |
| Compute | `begin_batch` … `end_batch_submit` | **仅 GPU↔GPU**；缺省按 C2 本侧自传；**禁止** download / 权重 upload | 批尾一次同步 |
| Epilogue | `end_batch` **之后** | ① 仅终端预测下载；② 延迟参数梯度 readback；③ CPU `optimizer.step` | 梯度合并一次读回 |

**落点：** `dag_trainer.cpp` `forward_once` / `backward_once`（已有 begin/end 批，前移预热、后置下载）。

**质量门：**

- [ ] 训练步 Compute 段 `batch_io == 0`（telemetry 断言或测试）
- [ ] Prologue 权重上传：version 未变时 `weight_reupload == 0`
- [ ] `test_dag_trainer`、`test_gpu_training_e2e`、两 benchmark 通过
- [ ] CPU `device=CPU` 行为与改前一致

---

### T-P1B · 参数梯度：核内算、批尾收

**改动意图：** 消除反向批内逐层 download 导致的反复 flush（B5）。

- GPU 反向时 `dW/db` 先写 GPU scratch（或既有 grad buffer），**不在**每层核后立即 download 到 `Parameter`。
- `end_batch_submit` **之后** Epilogue：按拓扑一次循环读回并累加 `Parameter`，再 `optimizer.step`。
- 某层 GPU 反向失败 → 该层按 C1 纯 CPU `backward`，仅该层 CPU 累加，不拖垮其它驻留层。

**落点：** `gpu_operator.h` 契约注释、`conv2d_operator` / `batch_norm_operator` / `dense_operator` / `c2f_operator` 等参数梯度路径、`dag_trainer.cpp` backward Epilogue。

**质量门：**

- [ ] `flush_count/步` 相对 P0 明显下降（预期与参数算子数解耦 → 0 或 1）
- [ ] `test_gpu_c2f` 22/22、`test_optimizer`、`test_dag_trainer`、两 benchmark 全绿
- [ ] loss 轨迹相对 CPU 容差不恶化（与现网口径一致）
- [ ] 反例：人为恢复「核内立即 download」→ flush 计数回升（证明门有区分力）

---

### T-P1C · 终端预测唯一下载守卫

**改动意图：** 固定 B3 为唯一终端 CPU 边界。

- `get_as_cpu(last_name)` 仅允许在 `end_batch_submit` **之后**。
- 中间层禁止为「安全」`get_as_cpu`（Compute 段）。
- 加 assert / telemetry（`batch_io` 或 `mid_forward_download`）。

**质量门：**

- [ ] 训练路径中间层无违规下载（计数 0）
- [ ] YOLOv8 整批 loss 路径仍正确（`is_detect` 分支）
- [ ] benchmark 通过

---

### T-P2 · 同步与批录制减负

**改动意图：** P1 之上砍固定成本。

| ID | 项 | 做法 |
|----|----|------|
| P2-1 | 描述符缓存 | `end_batch` 不无条件 `descriptor_set_cache_.clear()`；资源未退役则保留 |
| P2-2 | UAV barrier | 仅「本 dispatch 写、下一读」的 buffer；缩 snapshot |
| P2-3 | flush 审计 | Prologue/Epilogue 外 `flush_batch_if_active` → telemetry；确认训练 Compute 段无调用 |
| P2-4 | DX12 权重合并上传 | Prologue 同批权重尽量同 Copy/同 fence 批次 |
| P2-5 | 批录默认 | 训练保持 `begin_batch`；避免误走 per-dispatch `submit_and_wait` |

**质量门：**

- [ ] `test_gl_command_batch`、相关 RHI/GPU 测试通过
- [ ] `flush_count` 不高于 P1 后基线
- [ ] 两 benchmark 时间 ≤ P1 后（或持平且数值门全绿）
- [ ] 无新增静默回退（telemetry `batch_io` 仍 0）

---

### T-P3 · 计算路径增效（可并行开发，合入靠后）

| ID | 项 | 说明 |
|----|----|------|
| P3-1 | 训练打开 CBS 融合 | 补齐 `ConvBnSiLU` 训练态 forward 委托 + `backward_gpu_tensor` 后，允许 `operator_fusion=true`；参数梯度走 P1B |
| P3-2 | Detect/多输入 | 继续 `forward_multi_device`，缺省才 `from_cpu`；补零回退 telemetry |
| P3-3 | TAA 拷贝收窄 | `slice_pred` 减少多余深拷贝；**不改** loss 公式 |
| P3-4 | GPU optimizer（非必达） | 权重常驻 GPU、step 写回 GPU；Prologue 可零上传 |

**质量门（P3-1）：**

- [ ] `operator_fusion=true` 训练端到端可跑，dispatch > 0
- [ ] 与 fusion=false 数值对拍在既有容差内
- [ ] 开关可回滚；`test_conv_bn_silu_fusion` + benchmark 通过

**质量门（P3-3）：**

- [ ] loss 公式零 diff（同 seed 对拍）
- [ ] `test_yolov8_loss` 通过

---

### T-P4 ·（可选）loss 边界流水线

仅当 P1–P3 后 bs=1 仍被预测下载卡住时启动：

- 确认只下载 detect 终端输出；或  
- 异步 readback，下步 Prologue 再取（未就绪不得当 CPU 数据用，守 C1）。

---

## 4. 实施顺序

```text
T-P0 观测 ──► T-P1A 三段式 ──► T-P1B 梯度批尾 ──► T-P1C 下载守卫
                      │
                      ▼
              T-P2 同步/描述符/barrier ──► 重测 bs=1/16
                      │
                      ▼
              T-P3（可并行开发，合入靠后）
```

每合入一档质量门：  
`test_gpu_cpu_benchmark` + `test_gpu_cpu_benchmark_dx12` + `test_gpu_c2f` + `test_dag_trainer` + `test_optimizer`（及该任务指定项）。

---

## 5. 风险与回滚

| 风险 | 缓解 |
|------|------|
| 梯度批尾漏层/顺序错 | 拓扑累加；`test_optimizer` + fan-out loss 对拍 |
| Prologue 多传（违 C2） | 仅 `!has_gpu && will_use_gpu` 或 version 变；`weight_reupload` ≤ 1/步 |
| 批内仍 download | `batch_io` 计数门必须 0 |
| 打开融合改数值 | 独立 commit + `operator_fusion` 开关回滚 |
| DX12 合并 Copy 同步 bug | 隔离测；失败回退逐层上传开关 |

---

## 6. 预期收益

| 场景 | 主收益 | 量级 |
|------|--------|------|
| DX12 bs=1 | 去批内 flush + 合并传输 + 减 fence | 最大（→ ~1.5s 量级） |
| DX12 bs=16 | 批更完整、barrier/描述符更省 | 中等（→ ~4.5s） |
| GL bs=1 | 同 P1 同步/IO | 明显 |
| GL bs=16 | 610M 上限 | 不劣化为主 |
| CPU | 不碰 | 不动 |

---

## 7. 一句话策略

> **Compute 段纯 GPU 常驻（C1/C2）；PCIe 收到 Prologue（输入+权重）与 Epilogue（预测+梯度）；同步一前一后各一次；融合与 GPU optimizer 仅在正确性闭环后打开。**

---

## 8. 关联代码锚点

| 主题 | 位置 |
|------|------|
| 设备一致性 + 最少传输 | `src/AI/neural_network/training/dag_trainer.cpp` L340+ |
| 批录制 begin/end | 同文件 `forward_once` / `backward_once` |
| 终端预测下载 | 同文件 `get_as_cpu(last_name)`（YOLOv8 分支） |
| 参数梯度 CPU 边界 | `include/AI/neural_network/gpu/gpu_operator.h` |
| 权重 version 缓存 | `conv2d_operator.cpp` `ensure_params_on_gpu` |
| 批/flush | `include/rhi/compute_shader.h` |
| 回退 telemetry | `include/AI/neural_network/compute/gpu_path_telemetry.h` |
| 训练关融合 | `tests/ai/neural_network/test_gpu_cpu_benchmark*.cpp` `operator_fusion = false` |

---

## 9. 任务登记（实施时）

| 任务 ID | 摘要 | 质量门 |
|---------|------|--------|
| T-P0 | 观测字段（flush/bytes/reupload/batch_io） | 见 §3 T-P0 |
| T-P1A | 训练步三段式 | 见 §3 T-P1A |
| T-P1B | 参数梯度批尾 readback | 见 §3 T-P1B |
| T-P1C | 终端下载唯一守卫 | 见 §3 T-P1C |
| T-P2 | 同步/描述符/barrier/合并上传 | 见 §3 T-P2 |
| T-P3-1 | 训练 CBS 融合闭环 | 见 §3 T-P3 |
| T-P3-3 | TAA 拷贝收窄 | 见 §3 T-P3 |
