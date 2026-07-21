# AI 模块线程架构重构方案

> 编写日期：2026-07-21
> 目标：废除"一个样本一个线程"的外层线程分发，建立"单调度器 + 算子内并行"架构
> 作用范围：`include/AI/network/Compatible/yolov8/yolov8_network.h`
> 不变约束：高级 API 接口签名、输入输出、业务逻辑保持完全一致

## 一、背景与问题

### 1.1 现状
`yolov8_network::train()` 在外层为每个样本提交一个 `thread::pool` 任务：

```cpp
// 旧实现：每样本一个 task（位于 yolov8_network.h 旧 train 中）
for (int i = 0; i < batch_size; ++i) {
    fwd_tokens.push_back(pool.submit([this, i, ...]() {
        forward_features_to(inputs[i], (*per_sample_bufs)[i]);
    }));
}
for (auto& t : fwd_tokens) t.get();
```

### 1.2 问题
1. **职责错位**：调度线程在样本维度上切片，与算子内的通道级并行叠加，导致线程数倍数膨胀（M×N 矩阵式线程拓扑）。
2. **资源浪费**：每个样本独立前向时无法共享 `im2col` 缓冲区、`weights`，访存局部性差。
3. **状态污染风险**：因 `conv2d_layer::input/output/col_buffer` 是成员变量，旧代码不得不引入 `forward_features_to()` + `per_sample_bufs` 的复杂外部缓冲区机制以避免线程间共享状态。
4. **批处理未降维**：算子层已支持 `batch_size > 1`，但外层仍按 `batch_size = 1` × N 次循环调用，浪费 GEMM 大矩阵优势。
5. **反向传播串行**：旧实现反向阶段还需串行 `forward_features(inputs[idx])` 重算中间状态，浪费一次完整前向计算。

## 二、目标架构

### 2.1 设计原则
- **单调度器**：主线程（调度线程）按拓扑序逐层调用 `layers_[i]->forward()`，不再为每个样本分发任务。
- **Batch 降维**：将 N 个样本的 `vector<float>` 拼接为连续 `[N, C, H, W]` 内存块，batch_size 作为第 0 维。
- **Intra-op 并行**：算子内部使用库内 `thread::thread_pool` 进行通道级切片 GEMM。
- **最小侵入**：仅修改 `yolov8_network` 实现；算子层 `forward(batch_input, batch_size, num_threads)` 已支持，无需修改。
- **接口不变**：`network_base::train()` / `predict_batch()` 等虚函数签名保持不变。

### 2.2 模块划分

```
┌─────────────────────────────────────────────────────────────────┐
│               单调度器（yolov8_network::train / predict_batch）  │
│   主线程按拓扑序逐层调用，负责 Batch 合并/拆分、loss 累加、回调  │
└───────────────┬─────────────────────────────────────────────────┘
                │ batch_input: [N, C, H, W] 连续内存
                ▼
┌─────────────────────────────────────────────────────────────────┐
│              网络层（conv2d / c2f / sppf / concat / detect）     │
│   各层 forward(batch_input, batch_size, num_threads) 单线程入口 │
└───────────────┬─────────────────────────────────────────────────┘
                │ 内部按输出通道切片提交 GEMM 子任务
                ▼
┌─────────────────────────────────────────────────────────────────┐
│      库内线程池 thread::thread_pool（单例，库内共享）           │
│   核心 + 临时线程模型，通道级切片任务并行执行，结果同步回收      │
└─────────────────────────────────────────────────────────────────┘
```

### 2.3 核心类图

```
┌──────────────────────┐        ┌──────────────────────────┐
│   network_base       │◄───────┤  yolov8_network          │
│ (抽象接口，不变)     │        │  - layers_               │
└──────────────────────┘        │  - forward_batch() 新增 │
                                │  - train() 重构          │
                                │  - predict_batch() 重构  │
                                └──────────┬───────────────┘
                                           │ 拓扑序单线程调用
                                           ▼
                                ┌──────────────────────────┐
                                │  conv2d_layer / c2f...   │
                                │  forward(b, bs, threads) │
                                │  内部 thread::pool 切片  │
                                └──────────┬───────────────┘
                                           │
                                           ▼
                                ┌──────────────────────────┐
                                │  thread::thread_pool     │
                                │  单例（库内共享）         │
                                └──────────────────────────┘
```

### 2.4 关键流程时序图

#### 训练流程（Batch=16 为例）

```
主线程              conv2d_L0         c2f_L1           ...        thread_pool
  │                    │                 │                          │
  │ 拼接 [16,3,640,640]│                 │                          │
  ├───────────────────►│                 │                          │
  │  forward(b,16,t)   │                 │                          │
  │                    ├────────────────►│ forward(b,16,t)          │
  │                    │                 ├─────────────►...         │
  │                    │                 │                          │
  │                    │ 通道切片 ─────────────────────────────────►│
  │                    │                 │                  N 任务 │
  │                    │                 │◄─────────────────────────│
  │                    │  output         │                          │
  │◄───────────────────┤                 │                          │
  │  下一层 ...        │                 │                          │
  │                    │                 │                          │
  │ 计算 Loss（batch 维度聚合）         │                          │
  │                    │                 │                          │
  │ 反向传播：逐层 backward(grad, bs)   │                          │
  │  conv->backward 通道切片 ──────────────────────────────────────►│
  │                    │                 │                          │
  │ 权重更新：逐层 update_weights(lr)   │                          │
  │                    │                 │                          │
  │ 触发 on_batch_end 回调               │                          │
```

### 2.5 线程交互模型

- **主线程数：1**（执行拓扑调度、Batch 拼接、loss、回调）
- **算子内并行线程数**：从 `thread::get_pool()` 获取，硬件并发数级别
- **总活跃线程数**：1 + min(out_channels / 4, hardware_concurrency)
- **同步点**：每层 `forward()`/`backward()` 内部 `task_token.get()` 阻塞等待切片完成
- **数据竞争**：无。每通道切片写入独立内存区域，输入/权重只读

## 三、重构实施清单

### 3.1 修改文件
1. `include/AI/network/Compatible/yolov8/yolov8_network.h`
   - 新增 `forward_batch()` 私有方法
   - 重写 `train()` 两个重载
   - 重写 `predict_batch()`
   - 删除 `forward_features_to()`（旧的线程安全版本，不再需要）
   - 保留 `forward_features()`（用于 `predict()` 单样本推理，无需重构）

### 3.2 不修改
- `network_base.h`：抽象接口保持不变
- `conv2d_layer.h/.cpp`：已支持 batch + num_threads
- `c2f_layer.h` / `sppf_layer.h` / `concat_layer.h` / `detect_head.h`：已支持 batch
- `thread/pool.hpp`：库内线程池保持不变
- `parallel.h`：保留但本重构不依赖（旧 AI 网络自带线程池，建议后续清理）

### 3.3 兼容性策略
- `forward_features()` 保留：`predict()` 单样本推理使用，无需 batch
- `forward_features_to()`：删除，被 `forward_batch()` 替代
- `train()` 两个重载签名保持不变，仅内部实现重写
- `predict_batch()` 签名保持不变

## 四、风险与缓解

| 风险 | 缓解 |
|------|------|
| Batch=16 单次前向内存峰值上升 | 算子层已有 `col_buffer` 预分配机制，峰值 = 16×Im2Col 体积，远小于 16×独立前向 |
| GEMM 输入张量 [16, C, H, W] 连续性要求 | 算子层 `forward_cpu` 已按 `b * in_channels * H * W` 偏移访问，连续 |
| 反向传播中间状态污染 | 一次前向保存 batch 维度状态，一次反向使用，无并发污染 |
| 训练结果数值偏差 | 算子层 batch 处理逻辑等价于 N 次单样本处理之和，理论上一致 |

## 五、验收标准

1. `test_yolov8.cpp` 编译无错误无警告
2. 所有现有单元测试 100% 通过
3. Batch=16 场景下线程数严格控制在 `[1, hardware_concurrency]` 范围
4. 功能输出与重构前一致（loss 下降趋势、推理结果数值）
5. 性能不低于重构前（优先保证逻辑正确性 + 线程安全性）
