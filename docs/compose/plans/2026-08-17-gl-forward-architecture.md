# GL Forward 路径架构重构计划

日期: 2026-08-17

## 背景

当前 `forward_gpu_sequential` 存在多个架构问题：
1. 非CONV层（C2F/SPPF）回退到 `forward_batch_slice`，但该函数内部写入未预分配的空 vector 导致 crash
2. `forward_batch_slice` 依赖 DAG/内存池/`cv_->output` 成员变量状态，与 GPU 路径的状态不统一
3. GL 天然单线程，不需要 DAG 调度器/位图/内存池令牌——这些是给 CPU 多线程和 DX12/Vulkan 用的

## 架构决策

### 1. GL Forward 路径：单线程串行 + GPU Dispatch

```
forward_gpu_sequential:
  上传 batch_input → GPU
  for each layer:
    CONV  → dispatch_conv2d_forward_gpu (已有 shader)
    SPPF  → 拆解: conv1 GPU → maxpool×3 GPU → concat GPU → conv2 GPU
    C2F   → 拆解: conv1 GPU → split → bottleneck×N(conv1 GPU + conv2 GPU + residual add) → concat GPU → conv2 GPU
    UPSAMPLE → dispatch_upsample_forward_gpu (已有 shader)
    CONCAT → dispatch_concat_forward_gpu (已有 shader)
    DETECT → dispatch_conv2d_forward_gpu ×2 (cv2/cv3) + DFL softmax (CPU)
  下载最终输出
```

### 2. 内存管理：内存池作为容器

- **不走 DAG/位图/内存池令牌**：GL 单线程不需要这些
- **使用内存池作为容器**：每层独立预分配函数（从现有 DAG prepare_fn 抽离）
- **令牌动态策略**：比单独预分配更好管理生命周期
- **GPU 路径**：通过 `gpu_forward_dispatcher` 的 buffer 管理（upload/download/persistent cache）

### 3. SPPF/C2F 内部 conv 走 GPU

当前问题：SPPF/C2F 的 `forward_batch_slice` 内部调用 `cv1_->forward()` → `conv_layer::forward()` → 始终走 CPU（GPU 分支被注释）。

方案：在 `forward_gpu_sequential` 中，不调用 `forward_batch_slice`，而是**手动拆解复合层的计算步骤**，每步直接调 GPU dispatcher：

```
SPPF forward:
  fwd_disp.dispatch_conv2d_forward_gpu(cv1_weights, input) → pool1_in
  fwd_disp.dispatch_maxpool_forward_gpu(pool1_in) → pool1
  fwd_disp.dispatch_maxpool_forward_gpu(pool1) → pool2
  fwd_disp.dispatch_maxpool_forward_gpu(pool2) → pool3
  fwd_disp.dispatch_concat_forward_gpu({cv1_out, pool1, pool2, pool3}) → concat_out
  fwd_disp.dispatch_conv2d_forward_gpu(cv2_weights, concat_out) → output
```

C2F 类似，需要拆解 split → bottleneck → concat 流程。

### 4. 与 backward_sequential 对齐

backward_sequential 已经是单线程串行 + GPU dispatch。forward_gpu_sequential 架构与之对称：

| | forward | backward |
|---|---------|----------|
| CONV | `dispatch_conv2d_forward_gpu` | `dispatch_conv2d_backward_gpu` |
| MaxPool | `dispatch_maxpool_forward_gpu` | `dispatch_maxpool_backward_gpu` |
| Concat | `dispatch_concat_forward_gpu` | N/A（梯度自动路由） |
| Upsample | `dispatch_upsample_forward_gpu` | N/A（梯度自动路由） |
| Activation | `dispatch_activation_forward_gpu` | `dispatch_activation_backward_gpu` |

## 实施步骤

### Phase 1: 修复 crash + 架构对齐
- [ ] 修复 `forward_gpu_sequential` 中 output buffer 未分配 crash
- [ ] 确保 `forward_gpu_sequential` 与 `forward_batch` 完全隔离（不共享 DAG/内存池状态）
- [ ] 确保 `saved_layer_outputs_` 正确填充供 backward 使用

### Phase 2: SPPF/C2F GPU 拆解
- [ ] SPPF forward 拆解为 GPU dispatch 序列（conv1 + 3×maxpool + concat + conv2）
- [ ] C2F forward 拆解为 GPU dispatch 序列（conv1 + split + N×bottleneck + concat + conv2）
- [ ] 验证数值正确性（与纯 CPU forward_batch 对比 max_diff）

### Phase 3: 内存池容器化
- [ ] 从现有 DAG prepare_fn 抽离每层预分配逻辑
- [ ] GL 路径使用内存池作为容器（不走令牌动态分配）
- [ ] GPU buffer 复用：persistent weights cache + 临时 feature cache

### Phase 4: 测试验证
- [ ] test_gpu_sppf_conflict → 扩展为完整 GL forward pipeline 测试
- [ ] test_yolov8 three_backend_compare 验证 GL forward 正确性
- [ ] 性能对比：GL forward vs 纯 CPU forward
