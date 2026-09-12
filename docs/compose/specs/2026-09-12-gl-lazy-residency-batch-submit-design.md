# GL 惰性驻留 + 批量提交设计方案

日期：2026-09-12
范围：AI 模块神经网络分支（ai_network / ai_network_gpu），重点 OpenGL 计算路径
核心原则：**设备一致性 + 最小传输**

---

## 1. 背景

当前 GL（及 DX12 共用的）gpu_backend 计算路径采用"全量上传 + 全量下载"的逐算子同步模型：

- `run_matmul` / `run_elementwise_add` / `run_elementwise_mul` / `run_activation` / `run_conv2d`
  在每次 dispatch 前无条件 `upload_to_gpu` 全部输入，dispatch 后无条件 `download_from_gpu` 输出
  （`src/ai_network_gpu/gpu_backend.cpp`）。
- `gpu_buffer` 只有 `host_data` + `buffer`，无驻留状态，无法判断"数据当前在哪侧、哪侧更新"。
- dense 层 `forward_gpu` 逐样本循环：每个样本独立 create/upload/matmul/add/act/download
  （`src/ai_network/layers/dense_layer.cpp#L122-L168`），batch=32 时同一层做 32 次同步往返。
- GL 后端 dense `forward` 始终走 CPU（`dense_layer.cpp#L26`），仅部分 backward 走 GPU。

### 开销构成（dense 链：matmul→bias→activation，batch=32）

| 开销项 | 现状 | 惰性驻留后 | 批量提交后 |
|---|---|---|---|
| 中间数据上下行 | ~192 次 | 仅权重 1 次 + 边界各 1 次 | 同左 |
| 每算子 `submit_and_wait` 全同步 | ~96 次 | ~96 次（不变） | 1 次 |
| buffer 创建 / 描述符集重建 | 每算子每次 | 不变 | 录制期一次 |

小算子场景同步往返是主导项（着色器执行微秒级，`submit_and_wait` 为 CPU 等 GPU 全流水排空，
几十微秒起步）；大算子（conv2d 大 feature map）场景搬运量主导。结论：**惰性驻留消除搬运，
批量提交消除同步，二者叠加才是完整收益，且惰性驻留是批量提交的前置条件。**

## 2. 设计

### 2.1 驻留状态模型（第一阶段）

`gpu_buffer`（`include/AI/network/gpu/gpu_backend.h`）新增：

```cpp
enum class residency {
    host_only,    // 仅 host_data 有效（初始状态）
    device_only,  // 仅 GPU 侧有效（算子刚写出，未回读）
    synced        // 两侧一致
};
residency state = residency::host_only;
uint64_t version = 0;  // host 侧内容版本号，权重重传检测用
```

语义规则：

- 写 host_data（赋值/assign）→ `state = host_only`，`version++`。
- `upload_to_gpu` → `state = synced`。
- 算子输出写出 → `state = device_only`（**不再自动 download**）。
- `download_from_gpu` → `state = synced`。

### 2.2 ensure_resident（设备一致性入口）

`gpu_backend` 新增私有方法：

```cpp
// 设备一致性：算子假定输入已在 GPU 侧；仅当检查到 GPU 数据不存在
// 或 host 侧更新过时，才触发一次上传
result<void> ensure_resident(gpu_buffer& buf);
// buf.buffer 为空 或 buf.state == host_only 时执行上传；
// state == synced / device_only 时直接返回成功。
```

### 2.3 run_* 行为变更（第二阶段）

所有 `run_matmul / run_elementwise_add / run_elementwise_mul / run_activation / run_conv2d`：

1. 输入侧：`upload_to_gpu(A/B)` 全部替换为 `ensure_resident(A/B)`。
2. 输出侧：**移除强制 `download_from_gpu(C)`**，改为置 `C.state = device_only`。
3. 权重/偏置缓冲：沿用 dense 现有缓存模式，叠加 `version` 校验——权重被优化器更新后
   （host 侧 `version++`），下次 `ensure_resident` 自动重传，避免脏权重。

### 2.4 下载时机收敛到边界

只有两类终点触发真正的 `download_from_gpu`：

1. **loss 计算**：需要 host 数值时对最终输出 `sync_to_host()`。
2. **推理输出**：网络末端输出回读。

新增公开方法：

```cpp
result<void> sync_to_host(gpu_buffer& buf);
// state == device_only 时执行 download_from_gpu 并置 synced；
// 否则空操作。
```

### 2.5 批量录制 / 批量提交（第三阶段）

`compute_shader_dispatcher` 新增批模式：

```cpp
void begin_batch();   // 进入录制：dispatch_global 仅记录参数，不提交不等待
result<void> end_batch();  // 一次性提交整批命令，链尾单次同步
```

- 录制期 `submit_and_wait` 退化为只记录，消除每算子全同步。
- 缓冲池复用沿用 Task 10 已有规则：录制期（seq>0）仅可退役 `seq-1` 及更早批次确认完成的
  缓冲，批内释放的缓冲不得退役复用；`end_batch_submit` 内统一 `retire_until(seq-1)`。
- 注意：`compute_shader.h` dispatcher 已标记为可重构（旧结论"GPU 计算后端不可修改"为历史
  误记），本阶段允许扩展 dispatcher 接口，但不改动 RHI 各后端（DX12/GL）内部实现。

### 2.6 dense 整 batch 矩阵化（第四阶段，独立可先行）

`dense_layer::forward_gpu` 移除逐样本循环：整 batch 一次 `run_matmul(M=batch, N=out, K=in)`，
bias/activation 各一次调用。这是纯算法修正，不依赖前三个阶段，收益立即可得。

## 3. 实施顺序

| 阶段 | 内容 | 依赖 | 风险 |
|---|---|---|---|
| 1 | residency 状态 + ensure_resident + sync_to_host | 无 | 低 |
| 2 | run_* 去强制上传/下载，权重 version 校验 | 阶段1 | 中（见 §4） |
| 3 | dispatcher 批量录制/提交 | 阶段1、2 | 中 |
| 4 | dense 整 batch matmul | 无 | 低 |

阶段 4 可与阶段 1 并行。每阶段完成后编译 + 跑现有训练/推理回归，确认数值一致。

## 4. 风险与兼容

- **host_data 镜像失效**：`device_only` 时 host 侧是旧值。现有直接读 `xxx.host_data` 的调用点
  （如 dense forward 的 `std::copy` 回 CPU output 向量）须改为显式 `sync_to_host()`。
  改造点以 grep `host_data` 全量排查。
- **缓冲池提前退役**：`DEVICE_ONLY` 缓冲被池复用会覆盖数据。复用 Task 10 retire 规则即可，
  已有机制覆盖。
- **调试可见性**：中间值不再自动回读。新增编译开关 `MYLIB_GPU_DEBUG_SYNC`（默认关闭），
  开启时 `run_*` 恢复每算子强制下载，便于断点调试与数值比对。
- **GL 稳定性**：所有变更仅发生在 ai_network/gpu 与 dispatcher 层，RHI GL 后端实现不动，
  符合 RHI"就繁原则"与 GL 行为不变约束。

## 5. 验证方案

1. 编译：MSVC（D:\Visual Studio ...\cl.exe），确认 MYLIB_GPU_BACKEND_AVAILABLE 路径。
2. 单元：dense/conv2d 前向 GPU vs CPU 数值一致（容差 1e-4）。
3. 回归：yolov8 小数据集训练若干 epoch，loss 曲线与改动前一致。
4. 基准：`benchmark_matmul` + 端到端 epoch 计时，对比阶段 2、3、4 完成后的提升幅度。
