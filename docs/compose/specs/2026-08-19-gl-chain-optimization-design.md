# GL 加速链全量重构优化设计

- 日期：2026-08-19
- 版本：1.0
- 状态：待评审
- 范围：AI 网络模块 YOLOv8 兼容层 GL 训练链 + RHI 资源层

## [S1] 问题与目标

### S1.1 现状数据

| 指标 | 当前值 | 目标值 |
|------|--------|--------|
| 4 图一轮训练耗时 | GL 32s / CPU 40s | GL ≤ 10-13s（CPU 40s 的 1/3，理论 3-4x） |
| 损失收敛 | GL 23.1 vs CPU 23.6（记录值）；同配置单图 10 轮差距待对齐 | GL/CPU 差距 ≤5% 且同趋势收敛 |

### S1.2 验收标准

| 维度 | 验收标准 |
|------|----------|
| 数学对齐 | **逐层测试矩阵全绿**（新建 `test_gl_layer_consistency`：每层 forward/backward 与 CPU 数值误差 <1e-4）；同配置单图 10 轮 GL/CPU loss 差距 ≤5% 且同趋势收敛（辅助指标）。同配置 = `test_yolov8` 当前验收配置：`DEFAULT_NDJSON=E:\下载\123.ndjson`、batch=1、epochs=10、lr=0.01、device 遍历 cpu/rhi-gl |
| 性能 | 4 图一轮 GL ≤ 10-13s |
| 大图保护 | 大输入（640+）不 TDR、不 OOM，统一分块调度生效 |
| 双后端 | RHI 层接口双后端统一设计，落地先 GL，DX12 编译通过 + 16 项 GPU 测试回归 |
| 架构约束 | **所有 RHI 层优化走 RHI 抽象路径，不暴露后端 API**（GL 特有实现细节封在后端内部） |

### S1.3 参考基准

CPU 路径公式已验证完全正确（conv2d / batch_norm / activation / DETECT / SPPF / C2F / optimizer，见 `src/ai_network/` 与 `include/AI/network/Compatible/yolov8/`）。**GL 链一切数学以 CPU 路径为准。**

## [S2] 解决方案总览

全量重构，分三阶段，每阶段独立验收：

```
阶段 0 数学对齐（正确性）── 阶段 1 GL 链深度优化（性能）── 阶段 2 RHI 资源层（性能）
   │                            │                            │
   └─ loss 差距 ≤5%             └─ 4图一轮 ≤13s + 大图保护    └─ 时间再降 + DX12 接口就绪
```

- **阶段 0**：修复 BN 训练语义、激活导数、SPPF/DETECT 数据流、batch 维度 —— 解决损失差距
- **阶段 1**：真 GEMM 化、显存驻留、大图保护统一化、开销清扫 —— 解决性能瓶颈
- **阶段 2**：Buffer 池 + 延迟释放、Descriptor 池、命令批处理 —— RHI 抽象层改造

## [S3] 阶段 0：数学对齐

探索确认 **3 处数学不一致**，全部以 CPU 路径为准。

### S3.1 BN 训练语义（主因）

**现状**：GPU 融合 shader 的 BN 步骤用 `run_mean/run_var`（`shaders/conv2d_forward_gl.h:171-175, 274-278`），且 GL 链从不更新 running stats；CPU 训练 forward 用 **batch stats** 并每 batch 指数滑动更新 running（`src/ai_network/layers/norm_layer.cpp:42-77`，momentum=0.1）。前后向不对称。

**修复**（两阶段，复用已有 shader）：
1. 每 conv 层 forward 前先 dispatch `BATCH_STATS_FORWARD_GL`（已存在，`shaders/batch_stats_forward_gl.h`），输出该层输入的 mean/var/std_dev/normalized
2. 融合 shader 改绑 mean/var/std_dev（替换 running_mean/var 绑定）做归一化 `y = gamma*(x-mean)/std_dev + beta` + 激活
3. running stats 更新：stats 每通道仅 2 个 float，download 回 CPU 做指数滑动（momentum=0.1）后回传，与 CPU 更新时序完全一致
4. backward 用 GPU 前向产出的 normalized/std_dev，对齐 CPU 公式 `norm_layer.cpp:143-164`

**附带差异**：CPU 有 BN 时 conv bias 为"幽灵参数"（`conv_layer.cpp:246-248` 跳过）；GPU 融合 shader `sum = b[oc] + GEMM` 需确认并处理（BN 模式下 conv bias 保持零/不参与）。

### S3.2 激活导数

**现状**：GPU ReLU backward 为 `x>0?g:0`（`shaders/activation_backward_gl.h:22-24`），缺 ReLU6 上界 `x<6`（CPU `activate.h:38` 导数 `(y>0&&y<6)?1:0`）；GPU SiLU backward 用精确公式 `g*(s+x*s*(1-s))`，CPU 用近似导数 `|y|<1e-6→0.5 else 1.0`（`activate.h:43-52`）。

**修复**：
- ReLU6 backward：改为 `(x>0 && x<6) ? g : 0`
- SiLU backward：改为与 CPU 一致的近似导数
- 统一激活 backward 的输入语义：CPU 传激活后输出 y（`conv_layer.cpp:690-692` 用 full_output），GPU shader 输入必须一致

### S3.3 数据流一致

- **SPPF**：CV1/CV2 改走 GPU 融合 conv（当前是 CPU conv，`yolov8_network.h:2523,2565`）；backward 不再重跑 `forward_cpu` 重建 pool 状态（`sppf_layer.h:367-370,444-448`），改用 GPU 前向保存的中间结果
- **DETECT**：forward 1x1 GEMM 改 GPU（可选，算子量小）；backward 输入来自 GPU 前向产物
- **batch 维度**：融合 conv shader 补 batch 维度（input/output 索引加 `b` 偏移），dispatcher 单次 dispatch 覆盖 batch —— 当前 batch>1 只算样本 0（`gpu_forward_dispatcher.h:705-718`），验收配置 batch=1 但正确性必须修

### S3.4 阶段 0 验收

- 逐层测试矩阵：每层 forward/backward 与 CPU 误差 <1e-4（见 [S6]）
- 同配置单图 10 轮：GL/CPU loss 差距 ≤5% 且同趋势收敛（辅助）

## [S4] 阶段 1：GL 链深度优化

### S4.1 真 GEMM 化

**现状**：CONV shader 为"每输出像素三重嵌套循环"直接卷积（`shaders/conv2d_forward_gl.h:152-166`），GPU 利用率低；backward 的 CPU im2col 辅助函数是死代码（`gpu_backward_dispatcher.h:410-448`）。

**修复**：
- forward：改为 **im2col + GEMM tile 化**（权重块与输入块载入共享内存，K 维度分块累加）
- 小特征图（≤64²）自动走直接卷积路径，避免 im2col 显存开销
- 大图保护：im2col 显存放大 K² 倍，统一分块器按元素数切分（见 S4.3）

### S4.2 显存驻留

- **C2F**：`forward_gpu_resident` 每 conv download `full_output` 存 CPU 供 backward（`c2f_layer.h:751-857`）、block 间经 CPU 中转再 upload → 全部改 GPU buffer 驻留，backward 直接从 GPU buffer 读（grad_input 已驻留 GPU 链，`yolov8_network.h:3091-3092`）
- **SPPF**：CV1/CV2 GPU 化（S3.3），pool 中间结果 GPU 驻留
- **DETECT**：forward/backward 输入输出 GPU 化

### S4.3 大图保护统一化

把 `gpu_backward_dispatcher.h:33` 的 `MAX_ELEMENTS_PER_TILE=16M` 分块模式推广为**统一分块调度器**，覆盖所有 forward/backward 算子（当前 forward 链完全无保护）。分块按空间/batch 维度切分，阈值可配置。

### S4.4 开销清扫

- GL push constants：`glGetUniformLocation` 每 dispatch 字符串拼接（`gl_command.h:496-502`）→ uniform location 编译期缓存（GL 后端内部实现，不暴露上层）
- `compute_shader.h` dispatch 每 dispatch 6+ 行 DEBUG 日志（`:354-369, 381-387`）→ 训练路径零日志（配置化开关）

### S4.5 阶段 1 验收

- 4 图一轮 GL ≤ 13s（CPU 40s 的 1/3）
- 640+ 大图不 TDR 不 OOM
- 逐层测试矩阵仍全绿（阶段 0 门槛不回退）

## [S5] 阶段 2：RHI 资源池 + 延迟释放 + 命令批处理

**架构约束**：全部走 RHI 抽象路径，不暴露后端 API。GL 特有实现细节（glGenBuffers/glDeleteBuffers/glGetUniformLocation/glFinish）封在 GL 后端内部；接口按 GL/DX12 双后端统一设计，落地先 GL。

### S5.1 Buffer 池 + 延迟释放

**现状**：每次 dispatch 新建 default+upload+readback 三块显存（`gpu_dispatch.h:92-195` 等）并即时释放，无复用。

**设计**：
- 按 size 分桶（2 幂）的 Buffer 池，池内 buffer 复用
- 退役 buffer 入延迟释放队列，按提交序号延后 N 批回收（GPU 可能仍在读）
- 接口：`rhi::buffer_pool`（抽象层），GL/DX12 各自实现分配/回收

### S5.2 Descriptor 池

**现状**：DX12 描述符"池"每次 new set + 全量重建 view（`dx12_descriptor_set.h:208-453`）；GL 每 dispatch 重复 bind（`gl_descriptor_set.h:91-134`）。

**设计**：
- 绑定状态缓存：相同 buffer 集合跳过重复绑定
- DX12 描述符堆增量分配 + view 缓存，对齐原生模型
- GL 端绑定缓存（后端内部）

### S5.3 命令批处理（对齐 DX/VK 原生）

**现状**：compute dispatcher 每算子 begin→bind→dispatch→uav_barrier→end→`submit_and_wait`（`compute_shader.h:371-427`），每算子一次 `glFinish`/fence 同步；每算子独立命令提交，无累积。

**设计**：
- 升级已有软 GL 命令队列（`include/rhi/command_queue.h`：`command_recorder`→`command_batch`→`command_queue`，现仅 UI 路径使用）接入 compute 路径
- 多个算子的 dispatch 录制成一批，批尾统一同步
- 训练链同步边界：**forward 一批 / backward 一批 / 参数更新**，`glFinish` 频率从每算子降到每批（~40 算子/轮 → 2-3 次/轮）
- 批内算子间依赖用 `uav_barrier`（已存在）解决，无 CPU 介入

### S5.4 上传/下载路径

- GL map/memcpy 用池化 buffer（避免每次 upload 新建）
- DX12 统一走现有 `dx12_staging_buffer_pool`（已存在但 GPU 后端未使用）

### S5.5 阶段 2 验收

- 4 图一轮时间较阶段 1 进一步下降
- DX12 编译通过 + `test_all_gpu` 16 项回归
- 逐层测试矩阵仍全绿

## [S6] 逐层测试矩阵（最终验收测试）

新建 `tests/test_gl_layer_consistency.cpp`，**替代 test_yolov8 作为最终验收**（test_yolov8 降级为辅助冒烟测试）：

| 测试项 | 内容 | 阈值 |
|--------|------|------|
| conv2d forward/backward | 随机输入，GL vs CPU，多组 (batch, C, H, W, K, S, P) | <1e-4 |
| batch_norm forward/backward | 含 batch stats + running 更新时序对比 | <1e-4 |
| activation forward/backward | 全激活类型（ReLU6/SiLU/LeakyReLU/Sigmoid/Tanh） | <1e-4 |
| maxpool/avgpool forward/backward | 含 3 路串联（SPPF 结构） | <1e-4 |
| concat/upsample/split | 数据流算子 | <1e-4 |
| C2F 整层 forward/backward | 对比 CPU C2F 完整链路 | <1e-4 |
| SPPF 整层 forward/backward | 对比 CPU SPPF 完整链路 | <1e-4 |
| DETECT forward/backward | 对比 CPU detect_head | <1e-4 |
| 端到端 loss 对齐（辅助） | 单图 10 轮 GL/CPU loss 曲线 | ≤5% |

## [S7] 验证与风险

### S7.1 测试矩阵

- `test_gl_layer_consistency`（新建，最终验收）
- `test_yolov8`（辅助冒烟：三后端对比 + loss 曲线 BMP/CSV）
- `test_all_gpu`（16 项 GPU 回归）
- `test_gpu_backward`（backward 回归）

### S7.2 风险与对策

| 风险 | 对策 |
|------|------|
| BN 两阶段增加 1 dispatch/层 | 每层仍仅 2 次 dispatch，远低于当前 download/upload 成本 |
| im2col 显存放大 K² 倍 | 16M 元素统一分块 + 小特征图直接卷积路径 |
| 批处理下 buffer 生命周期复杂（GPU 未用完即复用） | 延迟释放队列按提交序号退役，池内 buffer 带代次标记 |
| GL 无 fence，批尾 `glFinish` 仍 CPU 阻塞 | 同步频率从每算子降到每批，瓶颈消失 |
| DX12 回归风险 | 接口双后端统一，DX12 端先编译通过 + 现有 16 项回归；DX12 训练激活待后续 |
| 逐层测试矩阵维护成本 | 参数化测试用例，输入尺寸随机化，多组覆盖 |

### S7.3 实施顺序

1. 阶段 0：BN 训练语义 → 激活导数 → SPPF/DETECT 数据流 → batch 维度
2. 逐层测试矩阵落地（阶段 0 期间逐步搭建，作为对齐门槛）
3. 阶段 1：开销清扫（低成本先行）→ 显存驻留 → 真 GEMM + 大图保护
4. 阶段 2：Buffer 池 + 延迟释放 → Descriptor 池 → 命令批处理 → 上传路径
